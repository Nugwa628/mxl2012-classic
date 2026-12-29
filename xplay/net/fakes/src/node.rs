//! A game server: `d2-gs/1` up to the world, then whatever the test sends.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::HashSet;
use std::io::{self, ErrorKind, Read, Write};
use std::net::SocketAddr;
use std::sync::atomic::{AtomicU16, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::thread::{self, JoinHandle};
use std::time::Duration;

use d2_gs::d2gs_compression::{Codebook, custom_table_frame};
use d2_gs::d2gs_messages::{ClientMessage, FrameLen, c2s, c2s_frame_len};
use d2_gs::d2r::{
    CAP_REALM_PROOF, EXTENDED_CAPABILITIES, MOD_MESSAGE, ModHandshake, ModManifest, ModManifestEntry, Profile, ProofChallenge,
    ProofResult, ProofStatus, negotiate_server_with_proof_and_exact_mods, negotiate_server_with_seat_proof_and_mods,
};
use d2_gs::seat_proof::SeatChallenge;
use d2_tickets::{
    AnyTicket, KeyState, Principal, ProofBinding, SEAT_CHANNELS_KNOWN, SeatCapabilities, SeatGrant, SeatProofKind,
    SeatTicketBody, SigningKeyPair, TICKET_TTL_MS, TicketBody, VerifierKeys, VerifyContext, encode_character_name,
    encode_node_id, rig, verify_any_ticket, verify_seat_proof,
};
use d2_transport::PeerStream;
use d2_transport::preface::GsPreface;
use d2_transport::quic::{ALPN_GS, Identity, QuicConn, QuicEndpoint, QuicListener, ServerEndpointConfig};

use crate::{PATIENCE, now_ms, on_free_port, random};

/// The close codes of the real server (`d2-server-game`, `quic_admission.rs`).
pub mod close {
    pub const PREFACE: u32 = 0x5052_4546;
    pub const ADMISSION: u32 = 0x4144_4D54;
    pub const TOO_MANY: u32 = 0x4341_5053;
    pub const TICKET: u32 = 0x5449_434B;
}

/// What the gateway's answer to a join says besides the ticket.
pub const GAME_TOKEN: u32 = 0x0BAD_CAFE;
pub const GAME_ID: u16 = 0x0021;

/// The charm page's package on the realm.
pub const PAGES_ID: &str = "median-xl-2012-player-pages";

/// For the last words of the connections before the node ends.
const GOODBYES: Duration = Duration::from_secs(5);

const GSID: u32 = 7;
const INCARNATION: [u8; 16] = [0x1C; 16];

struct Facts {
    signer: SigningKeyPair,
    keys: VerifierKeys,
    fingerprint: [u8; 32],
    used: Mutex<HashSet<[u8; 16]>>,
    seated: Mutex<usize>,
    left: Condvar,
}

/// Counts a connection until its side of the test is done, also when it panics.
struct Seated(Arc<Facts>);

impl Seated {
    fn new(facts: &Arc<Facts>) -> Self {
        *facts.seated.lock().unwrap() += 1;
        Self(Arc::clone(facts))
    }
}

impl Drop for Seated {
    fn drop(&mut self) {
        *self.0.seated.lock().unwrap() -= 1;
        self.0.left.notify_all();
    }
}

/// Ends with its connections when dropped or finished.
pub struct FakeNode {
    endpoint: Arc<QuicEndpoint>,
    facts: Arc<Facts>,
    thread: Option<JoinHandle<Vec<io::Result<()>>>>,
}

impl FakeNode {
    /// Runs `serve` on a thread of its own for each connection. When it returns, the connection ends.
    pub fn start(serve: impl Fn(&mut Seat) -> io::Result<()> + Send + Sync + 'static) -> Self {
        let identity = Identity::generate_self_signed(&["node.test".into()]).unwrap();
        let config = |addr| ServerEndpointConfig::new(addr, identity.clone(), vec![ALPN_GS.to_vec()]);
        let (endpoint, listener) = on_free_port(|addr| QuicEndpoint::server(config(addr)));
        let signer = SigningKeyPair::from_seed(1, &random());
        let keys = VerifierKeys::from_public_entries(&[signer.public_entry(KeyState::Active)]).unwrap();
        let (used, seated, left) = (Mutex::default(), Mutex::default(), Condvar::new());
        let facts = Arc::new(Facts { signer, keys, fingerprint: identity.fingerprint(), used, seated, left });
        let thread = thread::spawn({
            let facts = Arc::clone(&facts);
            move || accept(&listener, &facts, &serve)
        });
        Self { endpoint, facts, thread: Some(thread) }
    }

    pub fn addr(&self) -> SocketAddr {
        self.endpoint.local_addr().unwrap()
    }

    /// SHA-256 of the certificate, as the gateway's 0xE4 names it.
    pub fn fingerprint(&self) -> [u8; 32] {
        self.facts.fingerprint
    }

    /// A ticket for this node, fresh and good.
    pub fn ticket(&self, character: &str, grant: SeatGrant) -> Vec<u8> {
        self.sign(self.ticket_body(character), grant)
    }

    /// The fields of a good ticket, for a test that changes one before it is signed.
    pub fn ticket_body(&self, character: &str) -> TicketBody {
        TicketBody {
            hardcore: false,
            ladder: false,
            dev_menu: false,
            edition: 3,
            issued_ms: now_ms(),
            ttl_ms: TICKET_TTL_MS,
            nonce: random(),
            lease_id: 1,
            lease_epoch: 1,
            node_id: encode_node_id("node-test").unwrap(),
            node_cert_sha256: self.facts.fingerprint,
            gsid: GSID,
            game_uid: 1,
            request_id: 1,
            account_ref: [1; 16],
            character: encode_character_name(character).unwrap(),
            mod_manifest_sha256: [0; 32],
            incarnation: INCARNATION,
            identity_ref: [2; 16],
        }
    }

    pub fn sign(&self, ticket: TicketBody, grant: SeatGrant) -> Vec<u8> {
        self.facts.signer.sign_seat(&SeatTicketBody { ticket, grant }).unwrap().to_vec()
    }

    /// Ends the node when its connections are done, or soon after. How each connection ended, in the order they came; a panic of `serve` goes on here.
    pub fn finish(mut self) -> Vec<io::Result<()>> {
        drop(self.facts.left.wait_timeout_while(self.facts.seated.lock().unwrap(), GOODBYES, |seated| *seated > 0).unwrap());
        self.endpoint.close();
        self.thread.take().unwrap().join().unwrap_or_else(|panic| std::panic::resume_unwind(panic))
    }
}

impl Drop for FakeNode {
    fn drop(&mut self) {
        self.endpoint.close();
        if let Some(thread) = self.thread.take() {
            let failed = thread.join().is_err();
            assert!(!failed || thread::panicking(), "the node's side of a test failed");
        }
    }
}

fn accept(
    listener: &QuicListener,
    facts: &Arc<Facts>,
    serve: &(impl Fn(&mut Seat) -> io::Result<()> + Send + Sync),
) -> Vec<io::Result<()>> {
    thread::scope(|scope| {
        let mut seats = Vec::new();
        while let Ok(conn) = listener.accept_conn() {
            let (facts, seated) = (Arc::clone(facts), Seated::new(facts));
            seats.push(scope.spawn(move || {
                let _seated = seated;
                let stream = PeerStream::Quic(conn.accept_bi()?);
                stream.set_read_timeout(Some(PATIENCE))?;
                serve(&mut Seat { conn, stream, facts, ticket: Vec::new(), book: None, manifest: ModManifest::default() })
            }));
        }
        seats.into_iter().map(|seat| seat.join().unwrap_or_else(|panic| std::panic::resume_unwind(panic))).collect()
    })
}

/// The grant of a player with a device key.
pub fn device_grant(principal: Principal, public_key: [u8; 32]) -> SeatGrant {
    SeatGrant { principal, proof: SeatProofKind::DeviceKey(public_key), ..owner_grant() }
}

/// The grant of an owner who shows the owner's file at the game server too.
pub fn owner_grant() -> SeatGrant {
    SeatGrant {
        principal: Principal::Owner,
        proof: SeatProofKind::RealmProof,
        capabilities: SeatCapabilities::classic(SEAT_CHANNELS_KNOWN),
        entitlements: 0,
    }
}

/// What the node offers and how it judges the proof.
#[derive(Clone, Debug)]
pub struct Offer {
    pub profile: Profile,
    pub manifest: ModManifest,
    /// The verdict on a good proof; a bad one is always `InvalidProof`.
    pub verdict: ProofStatus,
}

impl Default for Offer {
    /// The realm's profile and mods. The charm page has another channel number in each offer.
    fn default() -> Self {
        static CHANNEL: AtomicU16 = AtomicU16::new(100);
        let pages = ModManifestEntry {
            channel_id: CHANNEL.fetch_add(1, Ordering::Relaxed),
            mod_id: PAGES_ID.into(),
            min_version: "0.1.0".into(),
            required: true,
        };
        Self {
            profile: Profile::new(95032, EXTENDED_CAPABILITIES | CAP_REALM_PROOF),
            manifest: ModManifest { mods: vec![pages] }.offering_wide_states(),
            verdict: ProofStatus::Accepted,
        }
    }
}

/// One connection, seen from the node. The good way is [`Seat::join`]; a test that wants another one takes the steps itself or
/// writes to `stream`.
pub struct Seat {
    pub conn: QuicConn,
    pub stream: PeerStream,
    facts: Arc<Facts>,
    ticket: Vec<u8>,
    book: Option<Codebook>,
    manifest: ModManifest,
}

impl Seat {
    /// The whole way into the game, with compression: preface, profile, proof, mods, greeting, 0x68.
    pub fn join(&mut self, offer: &Offer) -> io::Result<c2s::JoinGame> {
        let ticket = self.preface()?;
        self.admit(&ticket, offer)?;
        self.greet(Some(&Codebook::default()))?;
        self.login(&ticket)
    }

    /// Reads the preface and checks its ticket as the real node does; a bad or used one closes the connection.
    pub fn preface(&mut self) -> io::Result<AnyTicket> {
        self.ticket = GsPreface::read_from_stream(&mut self.stream, PATIENCE)?.ticket;
        let node = encode_node_id("node-test").unwrap();
        let context = VerifyContext::new(node, self.facts.fingerprint, GSID, INCARNATION, now_ms());
        let ticket = verify_any_ticket(&self.ticket, &self.facts.keys, &context).ok();
        match ticket.filter(|ticket| self.facts.used.lock().unwrap().insert(ticket.body().nonce)) {
            Some(ticket) => Ok(ticket),
            None => Err(self.refuse(close::TICKET, "the ticket was refused")),
        }
    }

    /// Closes the connection with one of the codes in [`close`].
    pub fn refuse(&self, code: u32, why: &'static str) -> io::Error {
        self.conn.close(code, b"refused");
        io::Error::new(ErrorKind::PermissionDenied, why)
    }

    /// Profile, the proof that the ticket names, and mods.
    pub fn admit(&mut self, ticket: &AnyTicket, offer: &Offer) -> io::Result<ModHandshake> {
        let nonce = random();
        let exporter = self.conn.channel_binding()?;
        let judge = |good: bool| match offer.verdict {
            _ if !good => ProofResult::rejected(ProofStatus::InvalidProof, "bad proof"),
            ProofStatus::Accepted => ProofResult::accepted(),
            verdict => ProofResult::rejected(verdict, "as the test says"),
        };
        self.manifest = offer.manifest.clone();
        let grant = ticket.grant().ok_or(ErrorKind::InvalidData)?;
        match grant.device_key() {
            Some(key) => {
                let binding = ProofBinding { exporter, nonce };
                negotiate_server_with_seat_proof_and_mods(
                    &mut self.stream,
                    offer.profile,
                    &SeatChallenge { ttl_secs: 30, nonce },
                    |proof| judge(verify_seat_proof(key, &proof.signature, &binding, &self.ticket).is_ok()),
                    &offer.manifest,
                )
            }
            None => negotiate_server_with_proof_and_exact_mods(
                &mut self.stream,
                offer.profile,
                &ProofChallenge::new(30, nonce),
                |shown| judge(rig::verify(&nonce, &exporter, &shown.proof, &shown.token, &shown.machine_hash).is_some()),
                &offer.manifest,
            )
            .map(|(_, mods)| mods),
        }
    }

    /// The greeting 0xAF. `None`: nothing is compressed.
    pub fn greet(&mut self, book: Option<&Codebook>) -> io::Result<()> {
        let greeting = match book {
            None => vec![0xAF, 0],
            Some(book) if book.lengths() == Codebook::default().lengths() => vec![0xAF, 1],
            Some(book) => custom_table_frame(book.lengths()).ok_or(ErrorKind::InvalidInput)?,
        };
        self.stream.write_all(&greeting)?;
        self.book = book.cloned();
        Ok(())
    }

    /// Another code from the next frame on.
    pub fn change_table(&mut self, book: &Codebook) -> io::Result<()> {
        self.send(&custom_table_frame(book.lengths()).ok_or(ErrorKind::InvalidInput)?)?;
        self.book = Some(book.clone());
        Ok(())
    }

    /// Reads 0x68 and checks it as the real node does.
    pub fn login(&mut self, ticket: &AnyTicket) -> io::Result<c2s::JoinGame> {
        let frame = self.read()?;
        let Ok(ClientMessage::JoinGame(join)) = ClientMessage::decode(&frame) else {
            return Err(self.refuse(close::ADMISSION, "not a login"));
        };
        let good = join.token == GAME_TOKEN
            && join.game_id == GAME_ID
            && (join.version, join.product_constant, join.join_constant) == (14, 0xED5F_CC50, 0x91A5_19B6)
            && join.class_id < 7
            && join.client_name == ticket.body().character;
        if good { Ok(join) } else { Err(self.refuse(close::TICKET, "a login that does not fit the ticket")) }
    }

    /// Messages for the client, in one compressed frame if there is compression.
    pub fn send(&mut self, messages: &[u8]) -> io::Result<()> {
        match &self.book {
            Some(book) => self.stream.write_all(&book.deflate_frame(messages)?),
            None => self.stream.write_all(messages),
        }
    }

    /// 0xEC on the channel of the mod `id` in this game.
    pub fn send_mod(&mut self, id: &str, payload: &[u8]) -> io::Result<()> {
        let channel = self.channel(id).ok_or(ErrorKind::NotFound)?;
        self.send(&mod_message(channel, payload))
    }

    pub fn channel(&self, id: &str) -> Option<u16> {
        self.manifest.mods.iter().find(|entry| entry.mod_id == id).map(|entry| entry.channel_id)
    }

    /// The next whole message of the client. The end of the stream is `UnexpectedEof`.
    pub fn read(&mut self) -> io::Result<Vec<u8>> {
        let mut frame = Vec::new();
        loop {
            let whole = match frame.first() {
                Some(&MOD_MESSAGE) if frame.len() < 5 => None,
                Some(&MOD_MESSAGE) => Some(5 + usize::from(u16::from_le_bytes([frame[3], frame[4]]))),
                Some(_) => match c2s_frame_len(&frame) {
                    FrameLen::Complete(n) => Some(n),
                    FrameLen::Incomplete => None,
                    FrameLen::Unsupported => return Err(io::Error::new(ErrorKind::InvalidData, "an unknown client message")),
                },
                None => None,
            };
            if whole == Some(frame.len()) {
                return Ok(frame);
            }
            let mut byte = [0];
            self.stream.read_exact(&mut byte)?;
            frame.push(byte[0]);
        }
    }

    /// A message of the client on the channel of the mod `id`: its payload.
    pub fn read_mod(&mut self, id: &str) -> io::Result<Vec<u8>> {
        let mut frame = self.read()?;
        let on_channel = self.channel(id).is_some_and(|channel| frame.starts_with(&mod_message(channel, &[])[..3]));
        if on_channel { Ok(frame.split_off(5)) } else { Err(io::Error::new(ErrorKind::InvalidData, "another message")) }
    }
}

fn mod_message(channel: u16, payload: &[u8]) -> Vec<u8> {
    let size = u16::try_from(payload.len()).unwrap();
    [&[MOD_MESSAGE], &channel.to_le_bytes()[..], &size.to_le_bytes(), payload].concat()
}
