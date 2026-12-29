//! Small servers for the tests of this crate.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::HashMap;
use std::fs;
use std::io::{self, Read, Write};
use std::net::{SocketAddr, UdpSocket};
use std::os::unix::fs::DirBuilderExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use d2_bnet::device_auth::{DeviceRefusal, DeviceReply, DeviceRequest, SignedInAs};
use d2_bnet::frame::{PROTOCOL_BNCS, bncs_frame};
use d2_bnet::hash::{CLASSIC_VERSION, modern_check_revision};
use d2_bnet::wire::{Body, CBytes};
use d2_bnet::{bncs_client as client, bncs_server as server};
use d2_transport::quic::{ALPN_GATEWAY, Identity, QuicConn, QuicEndpoint, QuicListener, QuicStream, ServerEndpointConfig};
use xplay_core::abi::{PRINCIPAL_INVITED, Reason, SIGN_IN_INVITE};
use xplay_core::login::{LoginStore, SavedLogin, Secret, Slot};

use crate::{Gateway, Realm, SignIn, Stop, Trust, lock};

const PORTS: std::ops::Range<u16> = 24000..25000;

/// A deadline that no good test reaches.
pub fn limit() -> Instant {
    Instant::now() + Duration::from_secs(20)
}

/// Whether `done` comes true, looking again for a few seconds: for what gives no event.
pub fn soon(mut done: impl FnMut() -> bool) -> bool {
    let until = Instant::now() + Duration::from_secs(5);
    while !done() {
        if Instant::now() > until {
            return false;
        }
        thread::yield_now();
    }
    true
}

/// Binds to a free port of the range the tests may use.
fn on_free_port<T>(mut bind: impl FnMut(SocketAddr) -> io::Result<T>) -> T {
    static NEXT: AtomicU32 = AtomicU32::new(0);
    let first = std::process::id().wrapping_mul(37);
    for _ in PORTS {
        let step = first.wrapping_add(NEXT.fetch_add(1, Ordering::Relaxed));
        let port = PORTS.start + (step % u32::from(PORTS.end - PORTS.start)) as u16;
        match bind(([127, 0, 0, 1], port).into()) {
            Err(error) if error.kind() == io::ErrorKind::AddrInUse => {}
            bound => return bound.unwrap(),
        }
    }
    panic!("no free port");
}

/// A UDP socket that never answers.
pub struct Silent(UdpSocket);

impl Silent {
    pub fn start() -> Self {
        let socket = on_free_port(UdpSocket::bind);
        socket.set_read_timeout(Some(Duration::from_secs(20))).unwrap();
        Self(socket)
    }

    pub fn addr(&self) -> SocketAddr {
        self.0.local_addr().unwrap()
    }

    pub fn wait_for_a_packet(&self) {
        self.0.recv(&mut [0; 2048]).unwrap();
    }
}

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

    pub fn realm(&self) -> Realm {
        Realm::new(&self.addr().to_string(), None, Trust::Fingerprint(self.fingerprint())).unwrap()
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
pub fn not_late(error: io::Error) {
    assert_ne!(error.kind(), io::ErrorKind::TimedOut, "the client neither sends nor ends");
}

/// The gateway's side of one connection. It checks what a real one would.
pub struct Gate {
    pub conn: QuicConn,
    pub stream: QuicStream,
    pub client_token: u32,
    nonces: u8,
}

pub const SERVER_TOKEN: u32 = 0x0102_0304;

impl Gate {
    fn accept(conn: QuicConn) -> Self {
        let mut stream = conn.accept_bi().unwrap();
        stream.set_read_timeout(Some(Duration::from_secs(20))).unwrap();
        let mut first = [0];
        stream.read_exact(&mut first).unwrap();
        assert_eq!(first, [PROTOCOL_BNCS]);
        Self { conn, stream, client_token: 0, nonces: 0 }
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
        assert_eq!(self.take::<DeviceRequest>(0xe8), DeviceRequest::Announce { forms: 1, mod_channels: 3 });
        let nonce = self.nonce();
        self.send(0xe8, &DeviceReply::Announced { forms: 1, nonce });
    }

    /// Up to the first request with a key.
    pub fn greet(&mut self) {
        self.info();
        self.check();
        self.announced();
    }

    /// A signed request whose signature is good for this connection and the last nonce.
    pub fn device(&mut self) -> DeviceRequest {
        let request: DeviceRequest = self.take(0xe8);
        let binding = d2_tickets::ProofBinding { exporter: self.conn.channel_binding().unwrap(), nonce: [self.nonces; 32] };
        let (key, signature) = request.proof().unwrap();
        d2_tickets::verify_device_login(key, signature, &binding, &request.signed_part().unwrap().unwrap()).unwrap();
        request
    }

    pub fn let_in(&mut self, principal: SignedInAs, account: &str) {
        self.send(0xe8, &DeviceReply::SignedIn { principal, account: account.into() });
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

/// A store in memory that counts and can refuse to save.
#[derive(Default)]
pub struct Memory {
    slots: Mutex<HashMap<Slot, SavedLogin>>,
    pub refuses: Mutex<Option<Slot>>,
}

impl Memory {
    pub fn with(slot: Slot, login: SavedLogin) -> Arc<Self> {
        let store = Arc::new(Self::default());
        store.save(slot, &login).unwrap();
        store
    }

    pub fn get(&self, slot: Slot) -> Option<SavedLogin> {
        self.load(slot).unwrap()
    }
}

impl LoginStore for Memory {
    fn load(&self, slot: Slot) -> Result<Option<SavedLogin>, Reason> {
        Ok(lock(&self.slots).get(&slot).cloned())
    }

    fn save(&self, slot: Slot, login: &SavedLogin) -> Result<(), Reason> {
        if *lock(&self.refuses) == Some(slot) {
            return Err(Reason::Storage);
        }
        lock(&self.slots).insert(slot, login.clone());
        Ok(())
    }

    fn forget(&self, slot: Slot) -> Result<(), Reason> {
        lock(&self.slots).remove(&slot);
        Ok(())
    }
}

/// A signed-in player at a gateway that then runs `play`.
pub fn signed_in<T: Send + 'static>(play: impl FnOnce(Gate) -> T + Send + 'static) -> (Gateway, JoinHandle<T>) {
    let server = Server::start();
    let device_key = Secret::new(vec![1; 32]);
    let store = Memory::with(
        Slot::Current,
        SavedLogin { account: "a".into(), principal: PRINCIPAL_INVITED, method: SIGN_IN_INVITE, device_key },
    );
    let gate = server.serve(|next| {
        let mut gate = next();
        gate.greet();
        gate.device();
        gate.let_in(SignedInAs::InvitedClassic, "a");
        play(gate)
    });
    (Gateway::sign_in(&server.realm(), SignIn::Saved, &*store, &Stop::new(), limit()).unwrap(), gate)
}

/// A folder for this user only, removed at the end.
pub struct Folder(PathBuf);

impl Folder {
    pub fn new() -> Self {
        static NEXT: AtomicU32 = AtomicU32::new(0);
        let name = format!("xplay-net-{}-{}", std::process::id(), NEXT.fetch_add(1, Ordering::Relaxed));
        let path = std::env::temp_dir().join(name);
        fs::DirBuilder::new().mode(0o700).create(&path).unwrap();
        Self(path)
    }

    pub fn path(&self) -> &Path {
        &self.0
    }

    pub fn names(&self) -> Vec<String> {
        let mut names: Vec<_> =
            fs::read_dir(&self.0).unwrap().map(|entry| entry.unwrap().file_name().into_string().unwrap()).collect();
        names.sort();
        names
    }
}

impl Drop for Folder {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}
