//! The gateway: the sign-in, the chat's stream and the one for characters and games.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::io::{self, Read, Write};
use std::net::SocketAddr;
use std::sync::Arc;
use std::thread::{self, JoinHandle};
use std::time::Duration;

use d2_bnet::device_auth::{DeviceRefusal, DeviceReply, DeviceRequest, FORM_CLASS7, FORM_SEAT_TICKETS_V2};
use d2_bnet::frame::{PROTOCOL_BNCS, bncs_frame, mcp_frame};
use d2_bnet::hash::{CLASSIC_VERSION, modern_check_revision, password_hash, password_proof};
use d2_bnet::wire::{Body, CBytes};
use d2_bnet::{bncs_client as client, bncs_server as server, mcp_client as realm_client, mcp_server as realm_server};
use d2_transport::quic::{ALPN_GATEWAY, Identity, QuicConn, QuicEndpoint, QuicListener, QuicStream, ServerEndpointConfig};

use crate::{PATIENCE, on_free_port};

/// A QUIC server with the gateway's protocol name and a certificate of its own for `realm.test`.
pub struct Server {
    endpoint: Arc<QuicEndpoint>,
    listener: Arc<QuicListener>,
    identity: Identity,
}

impl Server {
    pub fn start() -> Self {
        let identity = Identity::generate_self_signed(&["realm.test".into()]).unwrap();
        let config = |addr| ServerEndpointConfig::new(addr, identity.clone(), vec![ALPN_GATEWAY.to_vec()]);
        let (endpoint, listener) = on_free_port(|addr| QuicEndpoint::server(config(addr)));
        Self { endpoint, listener: Arc::new(listener), identity }
    }

    pub fn addr(&self) -> SocketAddr {
        self.endpoint.local_addr().unwrap()
    }

    pub fn fingerprint(&self) -> [u8; 32] {
        self.identity.fingerprint()
    }

    pub fn cert(&self) -> Vec<u8> {
        self.identity.leaf_der().to_vec()
    }

    /// How many clients took the certificate since the last call.
    pub fn connections(&self) -> usize {
        self.listener.set_nonblocking(true).unwrap();
        std::iter::from_fn(|| self.listener.accept_conn().ok()).map(|conn| conn.close(0, b"")).count()
    }

    /// Runs one gateway after the other, each for the next client. The thread's result tells what they saw.
    pub fn serve<T: Send + 'static>(&self, gate: impl FnOnce(&mut dyn FnMut() -> Gate) -> T + Send + 'static) -> JoinHandle<T> {
        let listener = Arc::clone(&self.listener);
        thread::spawn(move || gate(&mut || Gate::accept(listener.accept_conn().unwrap())))
    }
}

/// An end is what a test may wait for, silence is not.
fn not_late(error: io::Error) {
    assert_ne!(error.kind(), io::ErrorKind::TimedOut, "the client neither sends nor ends");
}

/// The gateway's side of one connection. It checks what a real one would.
pub struct Gate {
    pub conn: QuicConn,
    pub stream: QuicStream,
    pub client_token: u32,
    /// The client's, once it is bound.
    pub session_key: [u8; 32],
    /// The announcement's echo grants class 7; an old gateway's does not.
    pub class7: bool,
    nonces: u8,
}

pub const SERVER_TOKEN: u32 = 0x0102_0304;
/// Of every account here.
pub const PASSWORD: &str = "Tr0ub4dor-And-3";

impl Gate {
    fn accept(conn: QuicConn) -> Self {
        let mut stream = conn.accept_bi().unwrap();
        stream.set_read_timeout(Some(PATIENCE)).unwrap();
        let mut first = [0];
        stream.read_exact(&mut first).unwrap();
        assert_eq!(first, [PROTOCOL_BNCS]);
        Self { conn, stream, client_token: 0, session_key: [0; 32], class7: false, nonces: 0 }
    }

    /// The next frame's id and body; `None` when the client is gone.
    pub fn read(&mut self) -> Option<(u8, Vec<u8>)> {
        let mut header = [0; 4];
        self.stream.read_exact(&mut header).map_err(not_late).ok()?;
        assert_eq!(header[0], 0xff);
        let mut body = vec![0; usize::from(u16::from_le_bytes([header[2], header[3]])) - 4];
        self.stream.read_exact(&mut body).map_err(not_late).ok()?;
        Some((header[1], body))
    }

    pub fn take<T: Body>(&mut self, id: u8) -> T {
        let (got, body) = self.read().expect("the client is gone");
        assert_eq!(got, id);
        T::from_body(&body).unwrap()
    }

    pub fn send(&mut self, id: u8, body: &impl Body) {
        self.stream.write_all(&bncs_frame(id, &body.to_body().unwrap()).unwrap()).unwrap();
    }

    /// The answer to 0x50, with a ping before it as the real one sends.
    pub fn info(&mut self) {
        let info: client::AuthInfo = self.take(0x50);
        assert_eq!(info, client::AuthInfo::classic_lod());
        self.send(0x25, &server::Ping { cookie: 77 });
        let value_string = CBytes(b"AAECAw==".to_vec());
        self.send(0x50, &server::AuthInfo { server_token: SERVER_TOKEN, value_string, ..Default::default() });
        assert_eq!(self.take::<client::Ping>(0x25).cookie, 77);
    }

    pub fn check(&mut self) {
        let check: client::AuthCheck = self.take(0x51);
        let answer = modern_check_revision(b"AAECAw==", CLASSIC_VERSION).unwrap();
        assert_eq!(check, client::AuthCheck::modern(check.client_token, &answer, "").unwrap());
        self.client_token = check.client_token;
        self.send(0x51, &server::AuthCheck::default());
    }

    fn nonce(&mut self) -> [u8; 32] {
        self.nonces += 1;
        [self.nonces; 32]
    }

    pub fn announced(&mut self) {
        let forms = FORM_SEAT_TICKETS_V2 | FORM_CLASS7;
        assert_eq!(self.take::<DeviceRequest>(0xe8), DeviceRequest::Announce { forms, mod_channels: 0xBF });
        let nonce = self.nonce();
        let forms = if self.class7 { forms } else { FORM_SEAT_TICKETS_V2 };
        self.send(0xe8, &DeviceReply::Announced { forms, mod_channels: 0xBF, nonce });
    }

    /// The request that binds a session key. Its signature is good for this connection and the last nonce.
    pub fn asked_to_bind(&mut self) {
        let request: DeviceRequest = self.take(0xe8);
        let binding = d2_tickets::ProofBinding { exporter: self.conn.channel_binding().unwrap(), nonce: [self.nonces; 32] };
        let (key, signature) = request.proof().expect("no session key came");
        d2_tickets::verify_classic_bind(key, signature, &binding, &request.signed_part().unwrap().unwrap()).unwrap();
        self.session_key = *key;
    }

    pub fn bound(&mut self) {
        self.asked_to_bind();
        self.send(0xe8, &DeviceReply::Bound);
    }

    /// Up to the first message with a name.
    pub fn greet(&mut self) {
        self.info();
        self.check();
        self.announced();
        self.bound();
    }

    /// The name of a new account with the right [`PASSWORD`].
    pub fn asked_to_create(&mut self) -> String {
        let create: client::CreateAccount2 = self.take(0x3d);
        assert_eq!(create.password_hash, password_hash(PASSWORD));
        create.account
    }

    /// The name of an account that signs in with the right [`PASSWORD`].
    pub fn asked_to_log_on(&mut self) -> String {
        let logon: client::LogonResponse2 = self.take(0x3a);
        assert_eq!((logon.client_token, logon.server_token), (self.client_token, SERVER_TOKEN));
        assert_eq!(logon.password_proof, password_proof(self.client_token, SERVER_TOKEN, &password_hash(PASSWORD)));
        logon.account
    }

    /// The answer to 0x3D.
    pub fn say_created(&mut self, status: u32, suggestion: Option<&str>) {
        self.send(0x3d, &server::CreateAccount2 { status, suggestion: suggestion.map(Into::into) });
    }

    /// The answer to 0x3A.
    pub fn say_logged_on(&mut self, status: u32, info: Option<&str>) {
        self.send(0x3a, &server::LogonResponse2 { status, info: info.map(Into::into) });
    }

    /// Signs the player in, whose name it gives.
    pub fn let_in(&mut self) -> String {
        let account = self.asked_to_log_on();
        self.say_logged_on(0, None);
        account
    }

    pub fn refuse(&mut self, reason: DeviceRefusal) {
        let next_nonce = Some(self.nonce());
        self.send(0xe8, &DeviceReply::Refused { reason, next_nonce });
    }

    pub fn refuse_and_close(&mut self, reason: DeviceRefusal) {
        self.send(0xe8, &DeviceReply::Refused { reason, next_nonce: None });
        self.finish();
    }

    /// Everything sent still arrives before the end.
    pub fn finish(&mut self) {
        let _ = self.stream.finish_and_drain(Duration::from_secs(5));
    }

    /// Waits until the client has closed, and takes nothing more from it.
    pub fn gone(&mut self) {
        assert_eq!(self.read(), None);
    }
}

/// The gateway's side of a realm stream.
pub struct Lobby(pub QuicStream);

impl Lobby {
    pub fn accept(gate: &Gate) -> Self {
        let mut stream = gate.conn.accept_bi().unwrap();
        stream.set_read_timeout(Some(PATIENCE)).unwrap();
        let mut first = [0];
        stream.read_exact(&mut first).unwrap();
        assert_eq!(first, [PROTOCOL_BNCS]);
        Self(stream)
    }

    /// The next frame's id and body; `None` when the client is gone.
    pub fn read(&mut self) -> Option<(u8, Vec<u8>)> {
        let mut header = [0; 3];
        self.0.read_exact(&mut header).map_err(not_late).ok()?;
        let mut body = vec![0; usize::from(u16::from_le_bytes([header[0], header[1]])) - 3];
        self.0.read_exact(&mut body).map_err(not_late).ok()?;
        Some((header[2], body))
    }

    pub fn take<T: Body>(&mut self, id: u8) -> T {
        let (got, body) = self.read().expect("the client is gone");
        assert_eq!(got, id);
        T::from_body(&body).unwrap()
    }

    pub fn send(&mut self, id: u8, body: &impl Body) {
        self.0.write_all(&mcp_frame(id, &body.to_body().unwrap()).unwrap()).unwrap();
    }
}

/// The list of these heroes, name and class.
pub fn heroes(of: &[(&str, u8)]) -> realm_server::CharList2 {
    let looks = |class: u8| {
        let mut looks = vec![0xff; 33];
        looks[13] = class + 1;
        CBytes(looks)
    };
    let characters =
        of.iter().map(|&(name, class)| realm_server::Character2 { expiration: 1, name: name.into(), statstring: looks(class) });
    realm_server::CharList2 { requested: 8, total: of.len() as u32, characters: characters.collect() }
}

/// Lists the hero of class 3 and lets it in, when the client chooses it by the name `hero`.
pub fn choose_on_gateway(lobby: &mut Lobby) {
    lobby.send(0x19, &heroes(&[("Hero", 3)]));
    assert_eq!(lobby.take::<realm_client::CharLogon>(0x07), realm_client::CharLogon { name: "hero".into() });
    lobby.send(0x07, &realm_server::CharLogon { result: 0 });
}
