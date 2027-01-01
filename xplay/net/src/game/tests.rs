//! Against a made-up game server that uses the real one's codecs.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::net::{SocketAddr, UdpSocket};
use std::sync::mpsc;
use std::thread;

use d2_gs::d2gs::GameLogon;
use d2_gs::d2gs_compression::Codebook;
use d2_gs::d2r::{
    BAG_ROWS, CAP_REALM_PROOF, CAP_SHARED_STASH, ClientModEntry, EXTENDED_CAPABILITIES, ModHandshake, ModManifest,
    ModManifestEntry, ModReject, Profile, ProofChallenge, ProofResult, ProofStatus, WIDE_STATES, encode_mod_message,
};
use d2_gs::seat_proof::{SeatChallenge, SeatProof};
use d2_gs::stash::{Action, Request, Slot, Tab, rewards_frame};
use d2_tickets::{ProofBinding, SeatGrant, SessionKey};
use d2_transport::JoinReach;
use d2_transport::quic::{PunchDirection, encode_punch_packet, verify_punch_packet};
use proptest::prelude::*;
use xplay_core::login::Secret;
use xplay_core::translate::Mods;
use xplay_fakes::{
    FakeNode, GAME_ID, GAME_TOKEN, Link, Offer, PAGES_ID, PATIENCE, Relay, Seat, class7_grant, classic_grant, close, on_free_port,
};

use super::*;
use crate::testing::{Silent, limit, soon};
use crate::{Dialer, Endpoint, Hero};

const WALK: [u8; 5] = [1, 2, 0, 3, 0];

struct Player {
    key: SessionKey,
    grant: SeatGrant,
    dialer: Dialer,
}

impl Player {
    fn new() -> Self {
        let key = SessionKey::generate().unwrap();
        Self { grant: classic_grant(key.public()), key, dialer: Dialer::new().unwrap() }
    }

    fn join(&self, node: &FakeNode, to: &[SocketAddr]) -> Endpoint {
        endpoint(node, to, node.ticket("Tester", self.grant))
    }

    fn open(&self, endpoint: Endpoint) -> Result<Game, Ended> {
        Game::open(endpoint, &self.key, &self.dialer, &Stop::new(), limit())
    }

    /// Joins, and tells why not.
    fn refused(&self, node: &FakeNode) -> Ended {
        self.open(self.join(node, &[node.addr()])).err().expect("the game opened")
    }
}

fn endpoint(node: &FakeNode, to: &[SocketAddr], ticket: Vec<u8>) -> Endpoint {
    Endpoint {
        candidates: to.to_vec(),
        certificate: node.fingerprint(),
        reach: JoinReach::Direct,
        ticket: Secret::new(ticket),
        token: GAME_ID,
        hash: GAME_TOKEN,
        hero: Hero { name: "tester".into(), class: 3 },
    }
}

impl Game {
    /// The first message, and the login that the world makes from [`Login`].
    fn enter(&mut self) {
        assert_eq!(self.packet()[0], 0xaf);
        let Login { token, game_id, class, name } = self.login;
        let name = std::str::from_utf8(&name).unwrap().trim_end_matches('\0');
        let login = GameLogon { game_hash: token, game_token: game_id, character_class: class, locale: 0, character_name: name };
        self.send(&login.encode().unwrap());
    }

    fn send(&mut self, message: &[u8]) {
        self.writer.send(message, &Stop::new(), limit()).unwrap();
    }

    fn try_next(&mut self) -> Result<ServerMessage<'_>, Ended> {
        self.reader.next(&Stop::new(), limit()).map(|message| message.expect("nothing came"))
    }

    fn packet(&mut self) -> Vec<u8> {
        match self.try_next().unwrap() {
            ServerMessage::Packet(packet) => packet.to_vec(),
            message => panic!("{message:?}"),
        }
    }

    fn end(&mut self) -> Ended {
        self.try_next().expect_err("the game goes on")
    }
}

fn opened(node: &FakeNode) -> (Game, Player) {
    let player = Player::new();
    let mut game = player.open(player.join(node, &[node.addr()])).unwrap();
    game.enter();
    (game, player)
}

/// Every code but the default one gives symbol 0 two bits and symbol 1 nine.
fn other_code() -> Codebook {
    let mut lengths = [9; 256];
    lengths[0] = 2;
    lengths[2..131].fill(8);
    Codebook::from_lengths(&lengths).unwrap()
}

/// Answers every message with its second byte, up to 0x69.
fn echo(seat: &mut Seat) -> io::Result<()> {
    seat.join(&Offer::default())?;
    loop {
        let message = seat.read()?;
        if message == [0x69] {
            return seat.stream.finish_and_drain(PATIENCE);
        }
        seat.send(&[0x1d, message[1], 0, 0])?;
    }
}

fn good(node: FakeNode) {
    let ends = node.finish();
    assert!(ends.iter().all(Result::is_ok), "{ends:?}");
}

#[test]
fn a_player_plays() {
    let node = FakeNode::start(|seat| {
        let mut offer = Offer::default();
        offer.manifest = offer.manifest.offering_bag_rows();
        let join = seat.join(&offer)?;
        assert_eq!(join.class_id, 3);
        assert_eq!(seat.read_mod(PAGES_ID)?, b"hello");
        let of = |seat: &Seat, id: &str, payload| encode_mod_message(seat.channel(id).unwrap(), payload).unwrap();
        // Several in one frame; the one for bag rows is for nobody here.
        let (page, state, bags) = (of(seat, PAGES_ID, b"page"), of(seat, WIDE_STATES, b"state"), of(seat, BAG_ROWS, b"x"));
        seat.send(&[&[5][..], &page, &bags, &state, &[5]].concat())?;
        // The change itself still comes in the old code.
        seat.change_table(&other_code())?;
        seat.send(&WALK_BACK)?;
        assert_eq!(seat.read()?, [0x69]);
        seat.stream.finish_and_drain(PATIENCE)
    });
    /// 0x11, as long as the common sizer says.
    const WALK_BACK: [u8; 8] = [0x11, 1, 2, 3, 4, 5, 6, 7];
    let (mut game, _player) = opened(&node);
    assert!(game.has_pages);
    assert_eq!(&game.login.name[..7], b"Tester\0");
    game.writer.send_mod(ModChannel::PlayerPages, b"hello", &Stop::new(), limit()).unwrap();
    assert_eq!(game.packet(), [5]);
    assert_eq!(game.try_next(), Ok(ServerMessage::Mod { channel: ModChannel::PlayerPages, payload: b"page" }));
    assert_eq!(game.try_next(), Ok(ServerMessage::Mod { channel: ModChannel::WideStates, payload: b"state" }));
    assert_eq!(game.packet(), [5]);
    assert_eq!(game.reader.left_out(), 1);
    assert_eq!(game.packet().len(), 130);
    assert_eq!(game.packet(), WALK_BACK);
    game.send(&[0x69]);
    game.writer.finish(&Stop::new(), limit()).unwrap();
    assert_eq!(game.end().reason, Reason::Closed);
    good(node);
}

#[test]
fn the_mods_numbers_are_new_in_each_game() {
    let node = FakeNode::start(|seat| {
        let mut offer = Offer::default();
        for entry in &mut offer.manifest.mods {
            entry.channel_id = entry.channel_id.wrapping_mul(7) | 1;
        }
        seat.join(&offer)?;
        let asked = seat.read_mod(PAGES_ID)?;
        seat.send_mod(PAGES_ID, &asked)?;
        seat.send_mod(WIDE_STATES, &asked)
    });
    let numbers = [1, 2].map(|_| {
        let (mut game, _player) = opened(&node);
        game.writer.send_mod(ModChannel::PlayerPages, b"?", &Stop::new(), limit()).unwrap();
        assert!(matches!(game.try_next().unwrap(), ServerMessage::Mod { channel: ModChannel::PlayerPages, payload: b"?" }));
        assert!(matches!(game.try_next().unwrap(), ServerMessage::Mod { channel: ModChannel::WideStates, payload: b"?" }));
        game.writer.channels.pages.unwrap()
    });
    assert_ne!(numbers[0], numbers[1]);
}

#[test]
fn a_game_without_the_charm_page() {
    let node = FakeNode::start(|seat| {
        let offer = Offer { manifest: ModManifest::default().offering_wide_states(), ..Offer::default() };
        seat.join(&offer)?;
        assert_eq!(seat.read()?, WALK);
        Ok(())
    });
    let (mut game, _player) = opened(&node);
    assert!(!game.has_pages);
    assert_eq!(game.writer.send_mod(ModChannel::PlayerPages, b"?", &Stop::new(), limit()).unwrap_err().reason, Reason::Internal);
    game.send(&WALK);
    assert_eq!(game.end().reason, Reason::Closed);
    good(node);
}

#[test]
fn a_ticket_for_another_is_never_shown() {
    let node = FakeNode::start(|_| panic!("somebody came"));
    let (player, other) = (Player::new(), Player::new());
    let to = [node.addr()];
    let with = |ticket| endpoint(&node, &to, ticket);
    let mut foreign = node.ticket_body("Tester");
    foreign.node_cert_sha256 = [1; 32];
    let mut warlock = player.join(&node, &to);
    warlock.hero.class = 7;
    for (joined, reason) in [
        (other.join(&node, &to), Reason::Ticket),
        (with(node.ticket("Another", player.grant)), Reason::Ticket),
        (with(node.sign(foreign, player.grant)), Reason::Ticket),
        (with(vec![1; 280]), Reason::Ticket),
        (with(Vec::new()), Reason::Ticket),
        (warlock, Reason::Warlock),
    ] {
        assert_eq!(player.open(joined).err().map(|ended| ended.reason), Some(reason));
    }
    assert!(node.finish().is_empty());
}

#[test]
fn a_class7_ticket_needs_the_cap() {
    let (seen, classes) = mpsc::channel();
    let node = FakeNode::start(move |seat| {
        let join = seat.join(&Offer::default())?;
        seen.send(join.class_id).unwrap();
        Ok(())
    });
    let player = Player::new();
    let of_class = |class, grant| {
        let mut joined = endpoint(&node, &[node.addr()], node.ticket("Tester", grant));
        joined.hero.class = class;
        player.open(joined)
    };
    let capable = class7_grant(player.key.public());
    for (class, grant) in [(7, player.grant), (8, capable)] {
        assert_eq!(of_class(class, grant).err().map(|ended| ended.reason), Some(Reason::Warlock), "{class}");
    }
    let mut game = of_class(7, capable).unwrap();
    assert_eq!(game.login.class, 7);
    game.enter();
    assert_eq!(classes.recv_timeout(PATIENCE), Ok(7));
    drop(game);
    assert_eq!(node.finish().len(), 1);
}

#[test]
fn a_ticket_is_good_for_one_try() {
    let node = FakeNode::start(echo);
    let player = Player::new();
    let ticket = node.ticket("Tester", player.grant);
    let once = || player.open(endpoint(&node, &[node.addr()], ticket.clone()));
    assert!(once().is_ok());
    let ended = once().err().unwrap();
    assert_eq!((ended.reason, ended.detail), (Reason::Ticket, close::TICKET));
}

#[test]
fn only_the_ticket_s_server_will_do() {
    let (node, other) = (FakeNode::start(echo), FakeNode::start(|_| panic!("somebody trusted the wrong one")));
    let player = Player::new();
    let silent = Silent::start();
    // The wrong one first, and second behind one that doesn't answer.
    for to in [vec![other.addr(), node.addr()], vec![silent.addr(), other.addr()]] {
        let ended = player.open(player.join(&node, &to)).err().unwrap();
        assert_eq!(ended.reason, Reason::Certificate);
    }
    let mut game = player.open(player.join(&node, &[silent.addr(), node.addr()])).unwrap();
    game.enter();
    assert!(other.finish().is_empty());
}

#[test]
fn the_server_s_close_codes_become_reasons() {
    for (code, reason) in [
        (close::TICKET, Reason::Ticket),
        (close::TOO_MANY, Reason::Unavailable),
        (close::PREFACE, Reason::NotAllowed),
        (close::ADMISSION, Reason::NotAllowed),
        (LISTENER_BUSY_ERROR_CODE, Reason::Unavailable),
        (99, Reason::Closed),
    ] {
        let node = FakeNode::start(move |seat| {
            seat.preface()?;
            Err(seat.refuse(code, "as the test says"))
        });
        let ended = Player::new().refused(&node);
        // Without a word that this client knows, an end this early means the ticket.
        let reason = if code == 99 { Reason::Ticket } else { reason };
        assert_eq!((ended.reason, ended.detail), (reason, code));
        assert_eq!(closed(code).reason, if code == 99 { Reason::Closed } else { reason });
    }
}

#[test]
fn a_refused_proof_becomes_a_reason() {
    use ProofStatus as S;
    let cases = [
        (S::Malformed, Reason::Protocol),
        (S::VersionMismatch, Reason::ClientTooOld),
        (S::UnknownOrReplayedNonce, Reason::Ticket),
        (S::Expired, Reason::Ticket),
        (S::InvalidProof, Reason::SeatProof),
        (S::ChannelBindingMismatch, Reason::SeatProof),
        (S::AudienceMismatch, Reason::SeatProof),
        (S::DuplicateIdentity, Reason::InUse),
        (S::InternalError, Reason::Unavailable),
        (S::SessionExpired, Reason::Ticket),
        (S::EntitlementMissing, Reason::NeedsExpansion),
        (S::Busy, Reason::Unavailable),
    ];
    thread::scope(|scope| {
        for (verdict, reason) in cases {
            scope.spawn(move || {
                let node = FakeNode::start(move |seat| seat.join(&Offer { verdict, ..Offer::default() }).map(drop));
                let ended = Player::new().refused(&node);
                assert_eq!((ended.reason, ended.detail), (reason, verdict as u32));
            });
        }
    });
}

#[test]
fn only_the_realm_s_whole_profile_will_do() {
    let good = Offer::default().profile.hello().unwrap();
    let with = |at: usize, value: u8| {
        let mut hello = good;
        hello[at] ^= value;
        hello
    };
    // Magic, kind, status, protocol, build, save version, capabilities (wide stats, warlock), layout.
    let cases = [
        (with(0, 1), Reason::Protocol),
        (with(4, 2), Reason::Protocol),
        (with(5, 1), Reason::Protocol),
        (with(6, 2), Reason::ClientTooOld),
        (with(8, 1), Reason::ClientTooOld),
        (with(12, 1), Reason::ClientTooOld),
        (with(17, 8), Reason::ClientTooOld),
        (with(16, 8), Reason::ClientTooOld),
        (with(20, 1), Reason::ClientTooOld),
        ([0xaf; 24], Reason::Protocol),
    ];
    // The shared stash is the one other profile, and only as it is.
    let stash = stash_offer().profile.hello().unwrap();
    let stash_with = |at: usize, value: u8| {
        let mut hello = stash;
        hello[at] ^= value;
        (hello, Reason::ClientTooOld)
    };
    let changed =
        [stash_with(8, 1), stash_with(12, 1), stash_with(16, 8), stash_with(17, 4), stash_with(17, 8), stash_with(20, 1)];
    for (hello, reason) in cases.into_iter().chain(changed) {
        let node = FakeNode::start(move |seat| {
            seat.preface()?;
            seat.stream.write_all(&hello)?;
            assert!(!matches!(seat.stream.read(&mut [0]), Ok(1..)), "the client took {hello:?}");
            Ok(())
        });
        assert_eq!(Player::new().refused(&node).reason, reason, "{hello:?}");
        good_or_gone(node);
    }
}

/// Its side of the test did not panic; the connection may have ended in any way.
fn good_or_gone(node: FakeNode) {
    assert_eq!(node.finish().len(), 1);
}

/// The server's half of the way, up to but not including step `steps`.
fn go(seat: &mut Seat, steps: usize) -> io::Result<()> {
    let offer = Offer::default();
    let mut exact = [0; 24];
    for step in 0..steps {
        match step {
            0 => {
                seat.preface()?;
            }
            1 => seat.stream.write_all(&offer.profile.hello()?)?,
            2 => {
                seat.stream.read_exact(&mut exact)?;
                seat.stream.write_all(&offer.profile.answer(&exact)?.0)?;
            }
            3 => seat.stream.write_all(&SeatChallenge { ttl_secs: 30, nonce: [7; 32] }.encode()?)?,
            4 => {
                SeatProof::read_from(&mut seat.stream)?;
                seat.stream.write_all(&ProofResult::accepted().encode()?)?;
            }
            5 => seat.stream.write_all(&offer.manifest.encode()?)?,
            6 => {
                ModHandshake::read_from(&mut seat.stream)?;
                seat.stream.write_all(&ModReject::accepted().encode()?)?;
            }
            _ => seat.greet(None)?,
        }
    }
    Ok(())
}

/// All of [`go`]; after the last one the game is open.
const STEPS: usize = 8;

#[test]
fn a_silent_server_ends_at_the_deadline_in_every_step() {
    thread::scope(|scope| {
        for steps in 0..STEPS {
            scope.spawn(move || {
                let node = FakeNode::start(move |seat| {
                    go(seat, steps)?;
                    // Until the client gives up.
                    while seat.stream.read(&mut [0; 64])? > 0 {}
                    Ok(())
                });
                let player = Player::new();
                let until = Instant::now() + Duration::from_millis(1500);
                let joined = player.join(&node, &[node.addr()]);
                let ended = Game::open(joined, &player.key, &player.dialer, &Stop::new(), until).err().unwrap();
                assert_eq!(ended.reason, Reason::NoAnswer, "after {steps} steps");
                assert!(Instant::now() >= until && Instant::now() < until + Duration::from_secs(5), "after {steps} steps");
            });
        }
    });
}

#[test]
fn a_server_that_hangs_up_ends_it_in_every_step() {
    thread::scope(|scope| {
        for steps in 0..=STEPS {
            scope.spawn(move || {
                let node = FakeNode::start(move |seat| {
                    go(seat, steps)?;
                    seat.stream.finish_and_drain(PATIENCE)
                });
                let player = Player::new();
                let joined = player.join(&node, &[node.addr()]);
                let ended = player.open(joined).and_then(|mut game| {
                    game.enter();
                    Err(game.end())
                });
                let ended: Ended = ended.map(|_: Game| ()).unwrap_err();
                let reason = if steps < 2 { Reason::Ticket } else { Reason::Closed };
                assert_eq!(ended.reason, reason, "after {steps} steps: {ended}");
            });
        }
    });
}

#[test]
fn a_stop_ends_it_at_once_in_every_step() {
    thread::scope(|scope| {
        for steps in 0..=STEPS {
            scope.spawn(move || {
                let (send, there) = mpsc::channel();
                let node = FakeNode::start(move |seat| {
                    go(seat, steps)?;
                    send.send(()).unwrap();
                    while seat.stream.read(&mut [0; 64])? > 0 {}
                    Ok(())
                });
                let player = Player::new();
                let stop = Stop::new();
                let joined = player.join(&node, &[node.addr()]);
                let running = scope.spawn({
                    let stop = stop.clone();
                    move || {
                        let mut game = Game::open(joined, &player.key, &player.dialer, &stop, limit())?;
                        while game.reader.next(&stop, limit())?.is_some() {}
                        Ok::<_, Ended>(())
                    }
                });
                there.recv().unwrap();
                let since = Instant::now();
                stop.stop();
                let ended = running.join().unwrap().unwrap_err();
                assert!(ended.is_stopped(), "after {steps} steps: {ended}");
                assert!(since.elapsed() < Duration::from_secs(5));
                good_or_gone(node);
            });
        }
    });
}

#[test]
fn a_stop_ends_a_dial() {
    let (node, silent) = (FakeNode::start(echo), Silent::start());
    let player = Player::new();
    for reach in [JoinReach::Direct, JoinReach::Punch] {
        let stop = Stop::new();
        let joined = Endpoint { reach, ..player.join(&node, &[silent.addr()]) };
        thread::scope(|scope| {
            let running = scope.spawn(|| Game::open(joined, &player.key, &player.dialer, &stop, limit()).err().unwrap());
            silent.wait_for_a_packet();
            stop.stop();
            assert!(soon(|| running.is_finished()));
            assert!(running.join().unwrap().is_stopped());
        });
    }
}

/// 0xED action 1 asks for the proof of a D2R player.
#[test]
fn nothing_is_signed_for_another_proof() {
    let native = ProofChallenge::new(30, [1; 32]).encode().unwrap();
    assert_eq!(native[..2], [0xed, 1]);
    let mut later = SeatChallenge { ttl_secs: 30, nonce: [1; 32] }.encode().unwrap().to_vec();
    later[2] += 1;
    for question in [native.to_vec(), later] {
        let node = FakeNode::start(move |seat| {
            go(seat, 3)?;
            seat.stream.write_all(&question)?;
            assert!(!matches!(seat.stream.read(&mut [0]), Ok(1..)), "the client answered");
            Ok(())
        });
        assert_eq!(Player::new().refused(&node).reason, Reason::Protocol);
        good_or_gone(node);
    }
}

/// An honest node takes the proof for this connection, ticket and nonce only.
#[test]
fn a_seat_is_proven_for_this_connection() {
    let (send, shown) = mpsc::channel();
    let node = FakeNode::start(move |seat| {
        go(seat, 4)?;
        let signature = SeatProof::read_from(&mut seat.stream)?.signature;
        send.send((signature, seat.conn.channel_binding()?)).unwrap();
        Ok(())
    });
    let player = Player::new();
    let ticket = node.ticket("Tester", player.grant);
    assert!(player.open(endpoint(&node, &[node.addr()], ticket.clone())).is_err());
    let (signature, exporter) = shown.recv().unwrap();
    let good = |nonce, exporter, ticket: &[u8]| {
        d2_tickets::verify_seat_proof(&player.key.public(), &signature, &ProofBinding { exporter, nonce }, ticket).is_ok()
    };
    assert!(good([7; 32], exporter, &ticket));
    assert!(!good([8; 32], exporter, &ticket) && !good([7; 32], [0; 32], &ticket) && !good([7; 32], exporter, &ticket[1..]));
}

fn entry(channel_id: u16, mod_id: &str, min_version: &str, required: bool) -> ModManifestEntry {
    ModManifestEntry { channel_id, mod_id: mod_id.into(), min_version: min_version.into(), required }
}

#[test]
fn a_mod_that_is_not_here_is_refused_by_name() {
    let long = "x".repeat(128);
    for (mods, named) in [
        (vec![entry(1, PAGES_ID, "0.1.0", true), entry(2, "new-thing", "1.0.0", true)], "new-thing"),
        (vec![entry(1, "nice-thing", "1.0.0", false), entry(2, PAGES_ID, "0.1.0", true)], "nice-thing"),
        (vec![entry(1, PAGES_ID, "0.2.0", true)], PAGES_ID),
        (vec![entry(1, PAGES_ID, "0.1.0", true), entry(65535, WIDE_STATES, "2.0.0", false)], WIDE_STATES),
        (vec![entry(1, &long, &format!("1.0.0-{}", "a".repeat(100)), true)], &long),
    ] {
        let (send, answers) = mpsc::channel();
        let manifest = ModManifest { mods };
        let node = FakeNode::start(move |seat| {
            go(seat, 5)?;
            seat.stream.write_all(&manifest.encode()?)?;
            send.send(ModHandshake::read_from(&mut seat.stream)?).unwrap();
            Ok(())
        });
        assert_eq!(Player::new().refused(&node).reason, Reason::Mods);
        let why = answers.recv().unwrap().refusal_reason.unwrap();
        assert!(why.contains(named), "{why}");
    }
}

#[test]
fn the_realm_s_data_package_is_accepted_and_an_unknown_one_still_is_not() {
    const DATA: &str = "median-xl-2012";
    let node = FakeNode::start(|seat| {
        let mut offer = Offer::default();
        offer.manifest.mods.push(entry(1, DATA, "0.1.0", true));
        seat.join(&offer).map(drop)
    });
    let (mut game, _player) = opened(&node);
    assert!(game.has_pages);
    assert_eq!(game.end().reason, Reason::Closed);
    good(node);

    let node = FakeNode::start(|seat| {
        go(seat, 5)?;
        let mut manifest = Offer::default().manifest;
        manifest.mods.extend([entry(1, DATA, "0.1.0", true), entry(2, "median-xl-2012-other", "0.1.0", true)]);
        seat.stream.write_all(&manifest.encode()?)?;
        ModHandshake::read_from(&mut seat.stream).map(drop)
    });
    assert_eq!(Player::new().refused(&node).reason, Reason::Mods);
    good(node);
}

#[test]
fn every_offered_mod_is_named_with_its_version() {
    let node = FakeNode::start(|seat| {
        go(seat, 5)?;
        let manifest = Offer::default().manifest.offering_bag_rows();
        seat.stream.write_all(&manifest.encode()?)?;
        let named = |mod_id: &str, version: &str| ClientModEntry { mod_id: mod_id.into(), version: version.into() };
        let mut mods = ModHandshake::read_from(&mut seat.stream)?.mods;
        mods.sort_by(|a, b| a.mod_id.cmp(&b.mod_id));
        assert_eq!(mods, [named(BAG_ROWS, "1.0.0"), named(WIDE_STATES, "1.0.0"), named(PAGES_ID, "0.1.0")]);
        let refusal = ModReject { accepted: false, message: "no".into(), issues: Vec::new() };
        seat.stream.write_all(&refusal.encode()?)?;
        seat.stream.finish_and_drain(PATIENCE)
    });
    assert_eq!(Player::new().refused(&node).reason, Reason::Mods);
    good_or_gone(node);
}

#[test]
fn a_list_of_mods_that_contradicts_itself_is_not_answered() {
    let one = |channel: u8, id: u8| [&[channel, 0, 1, 1, id, 5][..], b"1.0.0"].concat();
    for mods in [[one(1, b'a'), one(1, b'b')], [one(1, b'a'), one(2, b'a')], [one(0, b'a'), one(2, b'b')]] {
        let bytes = [&[0xe9, 2, 0][..], &mods.concat()].concat();
        let node = FakeNode::start(move |seat| {
            go(seat, 5)?;
            seat.stream.write_all(&bytes)?;
            assert!(!matches!(seat.stream.read(&mut [0]), Ok(1..)), "the client answered");
            Ok(())
        });
        assert_eq!(Player::new().refused(&node).reason, Reason::Protocol);
        good_or_gone(node);
    }
}

#[test]
fn messages_come_whole_whatever_the_pieces() {
    let node = FakeNode::start(|seat| {
        go(seat, 7)?;
        let page = encode_mod_message(seat.channel(PAGES_ID).unwrap_or(9), b"page").unwrap();
        // Not compressed: 0xAF 0, then a message of each kind of length.
        for byte in [&[0xaf, 0][..], &[5], &[0x94, 0, 1, 0, 0, 0], &page, &[0x1d, 1, 2, 3], &[5]].concat() {
            seat.stream.write_all(&[byte])?;
            seat.stream.flush()?;
        }
        Ok(())
    });
    let player = Player::new();
    let mut game = player.open(player.join(&node, &[node.addr()])).unwrap();
    assert_eq!(game.packet(), [0xaf, 0]);
    assert_eq!(game.packet(), [5]);
    assert_eq!(game.packet(), [0x94, 0, 1, 0, 0, 0]);
    // The message on channel 9 is nobody's.
    assert_eq!(game.packet(), [0x1d, 1, 2, 3]);
    assert_eq!(game.packet(), [5]);
    assert_eq!(game.reader.left_out(), 1);
    assert_eq!(game.end().reason, Reason::Closed);
}

#[test]
fn half_a_message_waits_for_the_next_read() {
    let (send, go_on) = mpsc::channel::<()>();
    let go_on = std::sync::Mutex::new(go_on);
    let node = FakeNode::start(move |seat| {
        go(seat, 8)?;
        seat.stream.write_all(&[0x1d, 1])?;
        go_on.lock().unwrap().recv().unwrap();
        seat.stream.write_all(&[2, 3, 0x1d])
    });
    let player = Player::new();
    let mut game = player.open(player.join(&node, &[node.addr()])).unwrap();
    assert_eq!(game.packet(), [0xaf, 0]);
    let stop = Stop::new();
    assert_eq!(game.reader.next(&stop, Instant::now() + Duration::from_millis(300)), Ok(None));
    assert_eq!(game.reader.next(&stop, Instant::now()), Ok(None));
    send.send(()).unwrap();
    assert_eq!(game.packet(), [0x1d, 1, 2, 3]);
    assert_eq!(game.end().reason, Reason::Lost, "the end came in the middle of a message");
}

#[test]
fn a_stop_is_no_loss_for_a_reader_that_waits() {
    let node = FakeNode::start(echo);
    let (mut game, _player) = opened(&node);
    let stop = Stop::new();
    let ended = thread::scope(|scope| {
        let reading = scope.spawn(|| game.reader.next(&stop, limit()).map(|_| ()).unwrap_err());
        thread::sleep(Duration::from_millis(200));
        stop.stop();
        reading.join().unwrap()
    });
    assert!(ended.is_stopped(), "{ended}");
    drop(game);
    good_or_gone(node);
}

/// As a server for the common client does, which then waits for this side.
#[test]
fn a_shorter_greeting_is_not_waited_for() {
    let node = FakeNode::start(|seat| {
        seat.preface()?;
        seat.stream.write_all(&[0xaf, 1])?;
        while seat.stream.read(&mut [0; 64])? > 0 {}
        Ok(())
    });
    let start = Instant::now();
    assert_eq!(Player::new().refused(&node).reason, Reason::Protocol);
    assert!(start.elapsed() < Duration::from_secs(5));
    good_or_gone(node);
}

/// What the engine never gets, sent without end: a mod's messages that nobody knows, and compressed frames with nothing in them.
#[test]
fn a_server_that_never_stops_does_not_hold_up_a_read() {
    let unknown = Codebook::default().deflate_frame(&encode_mod_message(99, b"x").unwrap()).unwrap();
    for flood in [unknown.repeat(100), vec![1; 4096]] {
        let node = FakeNode::start(move |seat| {
            seat.join(&Offer::default())?;
            loop {
                seat.stream.write_all(&flood)?;
            }
        });
        let (mut game, _player) = opened(&node);
        let start = Instant::now();
        assert_eq!(game.reader.next(&Stop::new(), start + Duration::from_millis(200)), Ok(None));
        assert!(start.elapsed() < Duration::from_secs(2), "{:?}", start.elapsed());
        drop(game);
        good_or_gone(node);
    }
}

#[test]
fn a_send_ends_at_the_deadline() {
    // Takes nothing, or everything as fast as it can.
    for takes in [false, true] {
        let (send, go_on) = mpsc::channel::<()>();
        let go_on = std::sync::Mutex::new(go_on);
        let node = FakeNode::start(move |seat| {
            seat.join(&Offer::default())?;
            while takes && seat.stream.read(&mut [0; 0x4000])? > 0 {}
            let _ = go_on.lock().unwrap().recv_timeout(PATIENCE);
            Ok(())
        });
        let (mut game, _player) = opened(&node);
        let start = Instant::now();
        let much = vec![1; 64 << 20];
        let ended = game.writer.send(&much, &Stop::new(), start + Duration::from_millis(20)).unwrap_err();
        assert_eq!(ended.reason, Reason::Lost);
        assert!(start.elapsed() < Duration::from_secs(3), "{:?}", start.elapsed());
        let _ = send.send(());
        good_or_gone(node);
    }
}

#[test]
fn a_length_shorter_than_its_own_header_is_refused() {
    for message in [
        &[0x3e, 1, 0, 0][..],
        &[0x9c, 0, 1, 0],
        &[0x16, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
        &[0xec, 0, 0, 1, 0, 9],
        &[0xae, 0xfe, 1, 0],
    ] {
        assert_eq!(measure(message).map_err(|ended| ended.reason), Err(Reason::Protocol), "{message:x?}");
    }
}

#[test]
fn what_can_t_be_read_ends_the_game() {
    let frame = |packets| Codebook::default().deflate_frame(packets).unwrap();
    let too_long = [frame(&[0; 2000]), frame(&[5])].concat();
    for (sent, compressed) in [
        // Longer than the engine's buffer; a frame without a length; ids that nobody knows; the shared stash.
        (too_long, true),
        (vec![0, 0], true),
        (vec![0x17], false),
        (vec![0xb5], false),
        (vec![0xe5, 0, 0], false),
        (vec![0xff, 1, 1, 1, 1], false),
        (vec![0x3e, 0], false),
        ([&[0xaf, 0x20][..], &[0; 31]].concat(), false),
        ([&[0xec, 1, 0][..], &[1, 0x40]].concat(), false),
        ([&[0x26][..], &[1; 2000]].concat(), false),
    ] {
        let of = sent.clone();
        let node = FakeNode::start(move |seat| {
            go(seat, 7)?;
            seat.stream.write_all(&[0xaf, u8::from(compressed)])?;
            seat.stream.write_all(&of)?;
            while seat.stream.read(&mut [0; 64])? > 0 {}
            Ok(())
        });
        let player = Player::new();
        let mut game = player.open(player.join(&node, &[node.addr()])).unwrap();
        assert_eq!(game.packet()[0], 0xaf);
        let ended = game.reader.next(&Stop::new(), Instant::now() + Duration::from_secs(10)).expect_err("it went on");
        assert_eq!(ended.reason, Reason::Protocol, "{:02x?}", &sent[..2.min(sent.len())]);
    }
}

#[test]
fn a_refused_login_has_the_server_s_number() {
    // Instead of the first message, and after the engine's login.
    for early in [true, false] {
        let node = FakeNode::start(move |seat| {
            go(seat, if early { 7 } else { 8 })?;
            seat.stream.write_all(&[0xb4, 7, 0, 0, 0])?;
            seat.stream.finish_and_drain(PATIENCE)
        });
        let player = Player::new();
        let ended = match player.open(player.join(&node, &[node.addr()])) {
            Err(ended) if early => ended,
            Ok(mut game) if !early => {
                assert_eq!(game.packet(), [0xaf, 0]);
                assert_eq!(game.packet(), [0xb4, 7, 0, 0, 0]);
                game.end()
            }
            other => panic!("{:?}", other.err()),
        };
        assert_eq!((ended.reason, ended.detail), (Reason::NotAllowed, 7));
    }
}

#[test]
fn another_first_message_is_no_game() {
    let node = FakeNode::start(|seat| {
        go(seat, 7)?;
        seat.stream.write_all(&[5])?;
        seat.stream.finish_and_drain(PATIENCE)
    });
    assert_eq!(Player::new().refused(&node).reason, Reason::Protocol);
}

#[test]
fn the_last_message_arrives_before_the_stop() {
    let node = FakeNode::start(|seat| {
        seat.join(&Offer::default())?;
        assert_eq!(seat.read()?, [0x69]);
        Ok(())
    });
    // A slow network, so that it is still on its way when the game stops.
    let relay = Relay::start(node.addr(), Link { lost_percent: 0, delay: Duration::from_millis(100) });
    let player = Player::new();
    let mut game = player.open(player.join(&node, &[relay.addr()])).unwrap();
    game.enter();
    let stop = Stop::new();
    game.writer.send(&[0x69], &stop, limit()).unwrap();
    game.writer.finish(&stop, limit()).unwrap();
    stop.stop();
    assert!(game.reader.next(&stop, limit()).unwrap_err().is_stopped());
    good(node);
}

#[test]
fn a_bad_network_only_slows_the_game() {
    let node = FakeNode::start(echo);
    let relay = Relay::start(node.addr(), Link { lost_percent: 5, delay: Duration::from_millis(80) });
    let player = Player::new();
    let mut game = player.open(player.join(&node, &[relay.addr()])).unwrap();
    game.enter();
    for n in 0..200 {
        game.send(&[1, n, 0, 3, 0]);
    }
    for n in 0..200 {
        assert_eq!(game.packet(), [0x1d, n, 0, 0]);
    }
    assert!(relay.counts().1 > 0);
}

#[test]
fn a_new_address_goes_on_with_the_game() {
    let node = FakeNode::start(|seat| {
        seat.join(&Offer::default())?;
        while seat.read()? != [0x69] {
            seat.send(&[5])?;
        }
        seat.stream.finish_and_drain(PATIENCE)
    });
    let relay = Relay::start(node.addr(), Link::default());
    let player = Player::new();
    let mut game = player.open(player.join(&node, &[relay.addr()])).unwrap();
    game.enter();
    let ask = |game: &mut Game| {
        game.send(&WALK);
        assert_eq!(game.packet(), [5]);
    };
    ask(&mut game);
    relay.move_client();
    ask(&mut game);
    player.dialer.endpoint().rebind(None).unwrap();
    ask(&mut game);
    game.send(&[0x69]);
    game.writer.finish(&Stop::new(), limit()).unwrap();
    good(node);
}

/// Takes the transport's 30 seconds without a sign of life.
#[test]
fn a_dead_network_is_noticed() {
    let node = FakeNode::start(echo);
    let relay = Relay::start(node.addr(), Link::default());
    let player = Player::new();
    let mut game = player.open(player.join(&node, &[relay.addr()])).unwrap();
    game.enter();
    relay.set(Link { lost_percent: 100, delay: Duration::ZERO });
    let ended = game.reader.next(&Stop::new(), Instant::now() + Duration::from_secs(50)).unwrap_err();
    assert_eq!(ended.reason, Reason::Lost);
    assert_eq!(game.writer.send(&WALK, &Stop::new(), limit()).unwrap_err().reason, Reason::Lost);
}

#[test]
fn a_server_behind_a_router_is_knocked_at() {
    let node = FakeNode::start(echo);
    let player = Player::new();
    let ticket = node.ticket_body("Tester");
    let nonce = ticket.nonce_hash();
    let router: UdpSocket = on_free_port(UdpSocket::bind);
    router.set_read_timeout(Some(PATIENCE)).unwrap();
    let joined = Endpoint {
        reach: JoinReach::Punch,
        ..endpoint(&node, &[node.addr(), router.local_addr().unwrap()], node.sign(ticket, player.grant))
    };
    thread::scope(|scope| {
        scope.spawn(|| {
            let mut packet = [0; 2048];
            let (size, from) = router.recv_from(&mut packet).unwrap();
            assert!(verify_punch_packet(&packet[..size], &nonce, PunchDirection::ClientToNode));
            router.send_to(&encode_punch_packet(&nonce, PunchDirection::NodeToClient), from).unwrap();
            // The one that answered is dialled first. It stays silent, so the next one gets its turn.
            loop {
                let (size, _) = router.recv_from(&mut packet).unwrap();
                if size >= 1200 {
                    return;
                }
            }
        });
        player.open(joined).unwrap().enter();
    });
}

#[test]
fn nobody_knocks_after_a_stop() {
    let (node, silent) = (FakeNode::start(echo), Silent::start());
    let (player, stop) = (Player::new(), Stop::new());
    let joined = Endpoint { reach: JoinReach::Punch, ..player.join(&node, &[silent.addr()]) };
    thread::scope(|scope| {
        let running = scope.spawn(|| Game::open(joined, &player.key, &player.dialer, &stop, limit()).err().unwrap());
        silent.wait_for_a_packet();
        stop.stop();
        assert!(running.join().unwrap().is_stopped());
    });
    stop.wait_alone();
    assert_eq!(Arc::strong_count(player.dialer.endpoint()), 1, "somebody still knocks");
    // The usual row is eight; one may have been on its way.
    assert!(silent.count_packets() <= 1);
}

#[test]
fn nothing_is_left_of_a_game() {
    let node = FakeNode::start(echo);
    let player = Player::new();
    let game = player.open(player.join(&node, &[node.addr()])).unwrap();
    drop(game);
    // The node's connection ends with it, and the socket has no other owner.
    assert!(soon(|| Arc::strong_count(player.dialer.endpoint()) == 1));
    assert_eq!(node.finish().len(), 1);
}

proptest! {
    /// Whatever comes, the reader's sizer gives a length that fits, asks for more, or ends the game.
    #[test]
    fn a_length_is_never_zero_or_too_long(bytes in prop::collection::vec(any::<u8>(), 0..300), first in any::<u8>()) {
        let bytes = [&[first][..], &bytes].concat();
        if let Ok(Some(length)) = measure(&bytes) {
            prop_assert!((1..=bytes.len()).contains(&length));
            prop_assert_eq!(measure(&bytes[..length]), Ok(Some(length)), "it does not depend on what follows");
        }
    }
}

#[test]
fn the_profile_is_the_realm_s() {
    assert_eq!(Offer::default().profile, open::PROFILE);
}

const OPTIONAL_MODS: [(&str, ModChannel); 4] = [
    ("median-xl-2012-dev-menu", ModChannel::DevMenu),
    ("median-xl-2012-vendor-refresh", ModChannel::VendorRefresh),
    ("median-xl-2012-belt-refill", ModChannel::BeltRefill),
    ("median-xl-2012-stash-send", ModChannel::StashSend),
];

/// The pages, the wide states and the chosen optional mods, on channels of their own in each offer.
fn offering(chosen: [bool; 4], first: u16) -> Offer {
    let mut offer = Offer::default();
    let optional = OPTIONAL_MODS.iter().zip(chosen).filter(|(_, on)| *on).enumerate();
    offer.manifest.mods.extend(optional.map(|(n, ((id, _), _))| entry(first + n as u16 * 41, id, "0.1.0", true)));
    offer
}

#[test]
fn every_mod_is_routed_both_ways_whatever_its_number() {
    let node = FakeNode::start(|seat| {
        seat.join(&offering([true; 4], 3000))?;
        for (id, _) in
            OPTIONAL_MODS.into_iter().chain([(PAGES_ID, ModChannel::PlayerPages), (WIDE_STATES, ModChannel::WideStates)])
        {
            let asked = seat.read_mod(id)?;
            seat.send_mod(id, &asked)?;
        }
        Ok(())
    });
    let (mut game, _player) = opened(&node);
    assert_eq!(game.mods, Mods { dev_menu: true, vendor_refresh: true, belt_refill: true, stash_send: true });
    let all = OPTIONAL_MODS.map(|(_, c)| c).into_iter().chain([ModChannel::PlayerPages, ModChannel::WideStates]);
    for channel in all {
        game.writer.send_mod(channel, b"?", &Stop::new(), limit()).unwrap();
        assert_eq!(game.try_next(), Ok(ServerMessage::Mod { channel, payload: b"?" }));
    }
    assert_eq!(game.reader.left_out(), 0);
    good(node);
}

#[test]
fn each_optional_mod_is_on_by_itself() {
    for on in 0..=OPTIONAL_MODS.len() {
        let chosen = std::array::from_fn(|n| n == on);
        let node = FakeNode::start(move |seat| seat.join(&offering(chosen, 20)).map(drop));
        let (mut game, _player) = opened(&node);
        let [dev_menu, vendor_refresh, belt_refill, stash_send] = chosen;
        assert_eq!(game.mods, Mods { dev_menu, vendor_refresh, belt_refill, stash_send });
        assert!(game.has_pages);
        for (n, (_, channel)) in OPTIONAL_MODS.iter().enumerate() {
            let sent = game.writer.send_mod(*channel, b"?", &Stop::new(), limit());
            assert_eq!(sent.map_err(|ended| ended.reason), if n == on { Ok(()) } else { Err(Reason::Internal) });
        }
        good_or_gone(node);
    }
}

#[test]
fn a_newer_version_of_an_optional_mod_is_refused() {
    for (id, _) in OPTIONAL_MODS {
        let (send, answers) = mpsc::channel();
        let node = FakeNode::start(move |seat| {
            go(seat, 5)?;
            seat.stream.write_all(&ModManifest { mods: vec![entry(1, id, "0.2.0", true)] }.encode()?)?;
            send.send(ModHandshake::read_from(&mut seat.stream)?).unwrap();
            Ok(())
        });
        assert_eq!(Player::new().refused(&node).reason, Reason::Mods);
        assert!(answers.recv().unwrap().refusal_reason.unwrap().contains(id));
    }
}

/// The offer of a server that shares the stash with this seat.
fn stash_offer() -> Offer {
    let capabilities = EXTENDED_CAPABILITIES | CAP_REALM_PROOF | CAP_SHARED_STASH;
    Offer { profile: Profile::new(95032, capabilities), ..Offer::default() }
}

/// One frame of each kind that a server sends: a chunk, its end, a full chunk, a result, rewards.
fn stash_frames() -> Vec<Vec<u8>> {
    let request = Request { nonce: 1, generation: 1, action: Action::DepositAll };
    let full = [&[0xe5, 255, 1][..], &[7; 255]].concat();
    vec![vec![0xe5, 3, 1, 1, 2, 3], vec![0xe5, 0, 0], full, request.result(1, true).unwrap(), rewards_frame(1, 2, 0).unwrap()]
}

fn stash_request(action: Action) -> [u8; 29] {
    Request { nonce: 1, generation: 1, action }.encode().unwrap().try_into().unwrap()
}

#[test]
fn both_profiles_are_taken_and_tell_of_the_stash() {
    for (offer, shared) in [(Offer::default(), false), (stash_offer(), true)] {
        let node = FakeNode::start(move |seat| seat.join(&offer).map(drop));
        let (game, _player) = opened(&node);
        assert_eq!(game.has_shared_stash(), shared);
        good(node);
    }
}

#[test]
fn an_agreed_shared_stash_is_handed_out_whole() {
    let node = FakeNode::start(|seat| {
        seat.join(&stash_offer())?;
        seat.send(&[stash_frames().concat(), vec![5]].concat())
    });
    let (mut game, _player) = opened(&node);
    for frame in stash_frames() {
        assert_eq!(game.try_next(), Ok(ServerMessage::Stash(&frame)));
    }
    assert_eq!(game.packet(), [5]);
    good(node);
}

#[test]
fn a_shared_stash_that_was_not_agreed_on_ends_the_game() {
    for frame in stash_frames() {
        let node = FakeNode::start(move |seat| {
            seat.join(&Offer::default())?;
            seat.send(&frame)?;
            while seat.stream.read(&mut [0; 64])? > 0 {}
            Ok(())
        });
        let (mut game, _player) = opened(&node);
        assert_eq!(game.end().reason, Reason::Protocol);
        drop(game);
        good_or_gone(node);
    }
}

#[test]
fn only_a_stash_request_goes_out() {
    let asked = stash_request(Action::DepositAll);
    let node = FakeNode::start(move |seat| {
        seat.join(&stash_offer())?;
        let mut came = [0; 29];
        seat.stream.read_exact(&mut came)?;
        assert_eq!(came, asked, "what was refused before it did not go out");
        Ok(())
    });
    let (mut game, _player) = opened(&node);
    let padded = |head: &[u8]| {
        let mut frame = [0; 29];
        frame[..head.len()].copy_from_slice(head);
        frame
    };
    let result = Request { nonce: 1, generation: 1, action: Action::DepositAll }.result(1, true).unwrap();
    let reward = stash_request(Action::Reward { state: 218, enabled: true });
    let deposit = stash_request(Action::Deposit { from: Slot { tab: Tab::Backpack, x: 0, y: 0 } });
    let mut upload = deposit;
    upload[0] = 0xe5;
    for refused in [padded(&[0xe5, 26, 1]), padded(&result), reward, upload] {
        let sent = game.writer.send_stash_request(&refused, &Stop::new(), limit());
        assert_eq!(sent.map_err(|ended| ended.reason), Err(Reason::Internal), "{refused:x?}");
    }
    game.writer.send_stash_request(&asked, &Stop::new(), limit()).unwrap();
    good(node);
}

#[test]
fn no_stash_request_goes_out_without_the_capability() {
    let node = FakeNode::start(|seat| {
        seat.join(&Offer::default())?;
        assert_eq!(seat.read()?, WALK);
        Ok(())
    });
    let (mut game, _player) = opened(&node);
    let sent = game.writer.send_stash_request(&stash_request(Action::DepositAll), &Stop::new(), limit());
    assert_eq!(sent.map_err(|ended| ended.reason), Err(Reason::Internal));
    game.send(&WALK);
    good(node);
}

#[test]
fn the_stash_tabs_mod_is_taken_and_its_messages_go_nowhere() {
    const TABS: &str = "median-xl-2012-stash-tabs";
    let node = FakeNode::start(|seat| {
        let mut offer = Offer::default();
        offer.manifest.mods.push(entry(900, TABS, "0.1.0", true));
        seat.join(&offer)?;
        seat.send_mod(TABS, b"layout")?;
        seat.send(&[5])
    });
    let (mut game, _player) = opened(&node);
    assert_eq!(game.mods, Mods::default());
    assert_eq!(game.packet(), [5]);
    assert_eq!(game.reader.left_out(), 1);
    good(node);
}

#[test]
fn local_tcp_rejects_non_loopback() {
    let login = Login { token: 1, game_id: 2, class: 7, name: *b"Warlock\0\0\0\0\0\0\0\0\0" };
    let addr: SocketAddr = "192.0.2.1:4000".parse().unwrap();
    let err = Game::open_local_tcp(addr, [0x42; 32], login, &Stop::new(), limit()).err().unwrap();
    assert_eq!(err.reason, Reason::NotAllowed);
}

#[test]
fn local_tcp_handshakes_d2sp_profile_mods_and_greeting() {
    use std::io::{Read, Write};
    use std::net::TcpListener;

    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr = listener.local_addr().unwrap();
    let token = [0xAB; 32];
    let server = thread::spawn(move || {
        let (mut stream, _) = listener.accept().unwrap();
        let mut preface = [0u8; 38];
        stream.read_exact(&mut preface).unwrap();
        assert_eq!(&preface[..4], b"D2SP");
        assert_eq!(&preface[4..6], &[0x01, 0x00]);
        assert_eq!(&preface[6..38], &token);

        let profile = Profile::new(95032, d2_gs::d2r::EXTENDED_STASH_CAPABILITIES);
        let manifest = ModManifest {
            mods: vec![
                entry(1, WIDE_STATES, "1.0.0", true),
                entry(2, "median-xl-2012-player-pages", "0.1.0", true),
                entry(3, "median-xl-2012-vendor-refresh", "0.1.0", false),
            ],
        };
        d2_gs::d2r::negotiate_server_with_mods(&mut stream, profile, &manifest).unwrap();
        // 0xAF compression info (uncompressed)
        stream.write_all(&[0xaf, 0x00]).unwrap();
        stream.flush().unwrap();

        let mut walk = [0u8; 5];
        stream.read_exact(&mut walk).unwrap();
        assert_eq!(walk, WALK);
        let mut leave = [0u8; 1];
        stream.read_exact(&mut leave).unwrap();
        assert_eq!(leave, [0x69]);
    });

    let login = Login { token: 1, game_id: 2, class: 7, name: *b"Warlock\0\0\0\0\0\0\0\0\0" };
    let mut game = Game::open_local_tcp(addr, token, login, &Stop::new(), limit()).unwrap();
    assert!(game.has_shared_stash());
    assert!(game.has_pages);
    assert!(game.mods.vendor_refresh);
    assert!(!game.mods.dev_menu);
    assert_eq!(game.packet(), [0xaf, 0x00]);
    game.send(&WALK);
    game.send(&[0x69]);
    game.writer.finish(&Stop::new(), limit()).unwrap();
    server.join().unwrap();
}
