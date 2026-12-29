//! The fakes against the plainest possible client.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::io::{self, Read, Write};
use std::net::SocketAddr;
use std::sync::Arc;
use std::time::{Duration, Instant};

use d2_gs::d2gs::GameLogon;
use d2_gs::d2gs_compression::{Codebook, Inbound};
use d2_gs::d2r::{
    ClientModEntry, ModManifest, Profile, ProofAndModsError, ProofNegotiationError, ProofPresentation, ProofStatus, WIDE_STATES,
    negotiate_client_proof_and_mods, negotiate_client_seat_proof_and_mods,
};
use d2_mod::net::builtin_wire::pages::{MSG_MOVE_DONE, MSG_WELCOME, MoveMsg, encode_hello, encode_move};
use d2_tickets::{DeviceKey, Principal, ProofBinding, rig};
use d2_transport::ServerTrust;
use d2_transport::preface::GsPreface;
use d2_transport::quic::{ALPN_GS, QuicConn, QuicEndpoint, QuicStream};

use crate::*;

fn profile() -> Profile {
    Offer::default().profile
}

fn known() -> Vec<ClientModEntry> {
    let entry = |(id, version): (&str, &str)| ClientModEntry { mod_id: id.into(), version: version.into() };
    [(PAGES_ID, "0.1.0"), (WIDE_STATES, "1.0.0")].map(entry).to_vec()
}

fn refusal(result: Result<ModManifest, ProofAndModsError>) -> ProofStatus {
    match result {
        Err(ProofAndModsError::Proof(ProofNegotiationError::Rejected(refused))) => refused.status,
        other => panic!("not refused: {:?}", other.is_ok()),
    }
}

struct Client {
    endpoint: Arc<QuicEndpoint>,
    conn: QuicConn,
    stream: Inbound<QuicStream>,
    ticket: Vec<u8>,
}

impl Client {
    fn dial(node: &FakeNode, addr: SocketAddr, ticket: Vec<u8>) -> io::Result<Self> {
        let endpoint = QuicEndpoint::client_default()?;
        let conn = endpoint.connect(addr, ALPN_GS, &ServerTrust::Pinned { fingerprint: node.fingerprint() }, None)?;
        let mut stream = conn.open_bi()?;
        stream.set_read_timeout(Some(PATIENCE))?;
        GsPreface::with_ticket(ticket.clone()).write_to(&mut stream)?;
        Ok(Self { endpoint, conn, stream: Inbound::new(stream), ticket })
    }

    fn device(node: &FakeNode, addr: SocketAddr) -> (Self, DeviceKey) {
        let key = DeviceKey::generate().unwrap();
        let ticket = node.ticket("Tester", device_grant(Principal::InvitedClassic, key.public()));
        (Self::dial(node, addr, ticket).unwrap(), key)
    }

    fn prove(&mut self, key: &DeviceKey) -> Result<ModManifest, ProofAndModsError> {
        let exporter = self.conn.channel_binding().unwrap();
        let ticket = &self.ticket;
        let sign = |nonce| key.sign_seat(&ProofBinding { exporter, nonce }, ticket);
        negotiate_client_seat_proof_and_mods(self.stream.get_mut(), profile(), &known(), |challenge| Ok(sign(challenge.nonce)))
            .map(|outcome| outcome.manifest_accepted.unwrap())
    }

    /// Reads the greeting and sends 0x68.
    fn enter(&mut self) {
        let greeting = self.read::<2>();
        self.stream.apply_compression_info(&greeting, &mut Vec::new());
        let login =
            GameLogon { game_hash: GAME_TOKEN, game_token: GAME_ID, character_class: 1, locale: 0, character_name: "Tester" };
        self.stream.write_all(&login.encode().unwrap()).unwrap();
    }

    fn read<const N: usize>(&mut self) -> [u8; N] {
        let mut out = [0; N];
        self.stream.read_exact(&mut out).unwrap();
        out
    }

    fn send_mod(&mut self, channel: u16, payload: &[u8]) {
        let size = payload.len() as u16;
        self.stream.write_all(&[&[0xEC], &channel.to_le_bytes()[..], &size.to_le_bytes(), payload].concat()).unwrap();
    }

    fn read_mod(&mut self, channel: u16) -> Vec<u8> {
        let head = self.read::<5>();
        assert_eq!((head[0], u16::from_le_bytes([head[1], head[2]])), (0xEC, channel));
        let mut payload = vec![0; usize::from(u16::from_le_bytes([head[3], head[4]]))];
        self.stream.read_exact(&mut payload).unwrap();
        payload
    }
}

/// Every code but the default one gives symbol 0 two bits and symbol 1 nine; the others fill the rest exactly.
fn other_code() -> Codebook {
    let mut lengths = [9; 256];
    lengths[0] = 2;
    lengths[2..131].fill(8);
    Codebook::from_lengths(&lengths).unwrap()
}

/// Whoever connects gets what it sends back, message by message, up to 0x69.
fn echo(seat: &mut Seat) -> io::Result<()> {
    seat.join(&Offer::default())?;
    loop {
        let message = seat.read()?;
        seat.send(&message)?;
        if message == [0x69] {
            return seat.stream.finish_and_drain(PATIENCE);
        }
    }
}

fn play(client: &mut Client, messages: u8) {
    for n in 0..messages {
        let walk = [1, n, 0, n, 0];
        client.stream.write_all(&walk).unwrap();
        assert_eq!(client.read::<5>(), walk);
    }
}

#[test]
fn a_device_plays_and_the_charm_page_answers() {
    let node = FakeNode::start(|seat| {
        seat.join(&Offer::default())?;
        for _ in 0..2 {
            let asked = seat.read_mod(PAGES_ID)?;
            for answer in CharmPages::default().answer(&asked) {
                seat.send_mod(PAGES_ID, &answer)?;
            }
        }
        // The change itself still comes in the old code.
        seat.change_table(&other_code())?;
        seat.send(&[0x05, 0x05])?;
        assert_eq!(seat.read()?, [0x69]);
        Ok(())
    });
    let (mut client, key) = Client::device(&node, node.addr());
    let manifest = client.prove(&key).unwrap();
    let channel = manifest.mods.iter().find(|entry| entry.mod_id == PAGES_ID).unwrap().channel_id;
    client.enter();
    client.send_mod(channel, &encode_hello(1, "test"));
    assert_eq!(client.read_mod(channel)[..2], MSG_WELCOME.to_le_bytes());
    assert_eq!(client.read_mod(channel)[..5], [103, 0, 0, 1, 1]);
    client.send_mod(channel, &encode_move(&MoveMsg { seq: 1, guid: 9, slot: 6, x: 0, y: 0 }));
    assert_eq!(client.read_mod(channel)[..2], MSG_MOVE_DONE.to_le_bytes());
    let table = client.read::<130>();
    assert!(client.stream.apply_compression_info(&table, &mut Vec::new()));
    assert_eq!(client.read::<2>(), [5, 5]);
    client.stream.write_all(&[0x69]).unwrap();
    assert_eq!(client.stream.read(&mut [0]).unwrap(), 0);
    assert!(matches!(node.finish()[..], [Ok(())]));
}

#[test]
fn an_owner_shows_the_file() {
    let node = FakeNode::start(echo);
    for name in [Some("somebody"), None] {
        let mut client = Client::dial(&node, node.addr(), node.ticket("Tester", owner_grant())).unwrap();
        let exporter = client.conn.channel_binding().unwrap();
        let shown = negotiate_client_proof_and_mods(client.stream.get_mut(), profile(), &known(), |challenge| {
            // Without a name: bound to another connection.
            let exporter = if name.is_some() { exporter } else { [0; 32] };
            let shown = rig::present("somebody", 1, &challenge.nonce, &exporter).unwrap();
            Ok(ProofPresentation::new(shown.proof, shown.token, shown.machine_hash))
        });
        assert_eq!(shown.is_ok(), name.is_some());
        if shown.is_ok() {
            client.enter();
            play(&mut client, 3);
        }
    }
}

#[test]
fn what_the_real_node_refuses_is_refused() {
    let node = FakeNode::start(|seat| seat.join(&Offer::default()).map(drop));
    let refused = |ticket: Vec<u8>| {
        let mut client = Client::dial(&node, node.addr(), ticket).unwrap();
        assert!(!matches!(client.stream.read(&mut [0]), Ok(1..)));
        client.conn.close_code()
    };
    let grant = owner_grant();
    let mut old = node.ticket_body("Tester");
    old.issued_ms -= 60_000;
    assert_eq!(refused(node.sign(old, grant)), Some(close::TICKET));
    let mut other = node.ticket_body("Tester");
    other.node_cert_sha256 = [1; 32];
    assert_eq!(refused(node.sign(other, grant)), Some(close::TICKET));
    let mut broken = node.ticket("Tester", grant);
    broken[40] ^= 1;
    assert_eq!(refused(broken), Some(close::TICKET));

    let (mut client, key) = Client::device(&node, node.addr());
    let ticket = client.ticket.clone();
    client.prove(&key).unwrap();
    assert_eq!(refused(ticket), Some(close::TICKET), "a ticket is good for one try");

    let (mut client, _) = Client::device(&node, node.addr());
    let stranger = DeviceKey::generate().unwrap();
    assert_eq!(refusal(client.prove(&stranger)), ProofStatus::InvalidProof);
}

#[test]
fn the_node_can_refuse_a_good_proof() {
    let offer = Offer { verdict: ProofStatus::SessionExpired, ..Offer::default() };
    let node = FakeNode::start(move |seat| seat.join(&offer).map(drop));
    let (mut client, key) = Client::device(&node, node.addr());
    assert_eq!(refusal(client.prove(&key)), ProofStatus::SessionExpired);
}

/// A node whose side of the test has failed.
fn failed_node() -> FakeNode {
    let node = FakeNode::start(|_| panic!("seen by the node"));
    let (mut client, _) = Client::device(&node, node.addr());
    // Its stream ends once the node has taken it.
    let _ = client.stream.read(&mut [0]);
    node
}

#[test]
#[should_panic(expected = "seen by the node")]
fn a_failure_on_the_node_s_side_fails_the_test() {
    failed_node().finish();
}

#[test]
#[should_panic(expected = "the node's side of a test failed")]
fn a_node_that_is_only_dropped_tells_too() {
    drop(failed_node());
}

#[test]
fn a_node_lets_its_last_player_finish() {
    let (send, is_in) = std::sync::mpsc::channel();
    let node = FakeNode::start(move |seat| {
        send.send(()).unwrap();
        std::thread::sleep(Duration::from_millis(300));
        // Fails on a connection that this side has closed.
        seat.stream.write_all(&[1])
    });
    let (_client, _) = Client::device(&node, node.addr());
    is_in.recv().unwrap();
    assert!(matches!(node.finish()[..], [Ok(())]));
}

#[test]
fn a_bad_network_loses_and_delays_and_the_game_goes_on() {
    let node = FakeNode::start(echo);
    let delay = Duration::from_millis(10);
    let relay = Relay::start(node.addr(), Link { lost_percent: 10, delay });
    let (mut client, key) = Client::device(&node, relay.addr());
    client.prove(&key).unwrap();
    client.enter();
    let start = Instant::now();
    play(&mut client, 40);
    assert!(start.elapsed() >= 40 * 2 * delay);
    let (passed, lost) = relay.counts();
    assert!(lost > 0 && passed > lost, "{passed} passed, {lost} lost");
}

#[test]
fn a_client_with_a_new_address_stays_connected() {
    let node = FakeNode::start(|seat| {
        seat.join(&Offer::default())?;
        let before = seat.conn.remote_address();
        while seat.read()? != [0x69] {
            seat.send(&[5])?;
        }
        assert_ne!(seat.conn.remote_address(), before);
        Ok(())
    });
    let relay = Relay::start(node.addr(), Link::default());
    let (mut client, key) = Client::device(&node, relay.addr());
    client.prove(&key).unwrap();
    client.enter();
    let ask = |client: &mut Client| {
        client.stream.write_all(&[1, 0, 0, 0, 0]).unwrap();
        assert_eq!(client.read::<1>(), [5]);
    };
    ask(&mut client);
    let new = relay.move_client();
    ask(&mut client);
    assert_ne!(new, relay.addr());
    // The client's own socket can change too.
    client.endpoint.rebind(None).unwrap();
    ask(&mut client);
    client.stream.write_all(&[0x69]).unwrap();
    assert_eq!(client.stream.read(&mut [0]).unwrap(), 0);
    assert!(matches!(node.finish()[..], [Ok(())]));
}

#[test]
fn a_dead_network_passes_nothing() {
    let node = FakeNode::start(echo);
    let relay = Relay::start(node.addr(), Link { lost_percent: 100, delay: Duration::ZERO });
    let endpoint = QuicEndpoint::client_default().unwrap();
    let trust = ServerTrust::Pinned { fingerprint: node.fingerprint() };
    let dialled = endpoint.connect_timeout(relay.addr(), ALPN_GS, &trust, None, Duration::from_millis(300));
    assert!(dialled.is_err());
    assert_eq!(relay.counts().0, 0);
    assert!(node.finish().is_empty());
}
