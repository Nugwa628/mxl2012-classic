// SPDX-License-Identifier: AGPL-3.0-or-later

use std::io::Write;
use std::net::Shutdown;
use std::sync::mpsc;
use std::thread;

use d2_bnet::frame::mcp_frame;
use d2_bnet::wire::Ipv4;

use super::*;
use crate::testing::{Gate, Lobby, choose_on_gateway, heroes, limit, signed_in, signed_in_to};

struct Client {
    reader: RealmReader,
    writer: RealmWriter,
    gateway: crate::Gateway,
}

impl Client {
    fn new(gateway: crate::Gateway) -> Self {
        let (reader, writer) = gateway.player.open_realm(&Stop::new(), limit()).unwrap();
        Self { reader, writer, gateway }
    }

    fn send(&self, id: u8, body: &impl Body) -> Option<Vec<u8>> {
        self.writer.send(&frame(id, body), &Stop::new(), limit()).unwrap()
    }

    fn try_read(&mut self) -> Result<Vec<u8>, Ended> {
        let mut frame = Vec::new();
        assert!(self.reader.read(&mut frame, &Stop::new(), limit())?, "nothing came");
        Ok(frame)
    }

    fn read(&mut self) -> Vec<u8> {
        self.try_read().unwrap()
    }
}

/// As the engine sees it.
fn frame(id: u8, body: &impl Body) -> Vec<u8> {
    [&[id], body.to_body().unwrap().as_slice()].concat()
}

/// A client with an open realm stream, and a gateway that runs `play` on it.
fn in_lobby<T: Send + 'static>(play: impl FnOnce(&mut Lobby) -> T + Send + 'static) -> (Client, thread::JoinHandle<T>) {
    in_lobby_of(false, play)
}

fn in_lobby_of<T: Send + 'static>(
    class7: bool,
    play: impl FnOnce(&mut Lobby) -> T + Send + 'static,
) -> (Client, thread::JoinHandle<T>) {
    let (gateway, gate) = signed_in_to(class7, |gate| {
        let mut lobby = Lobby::accept(&gate);
        let seen = play(&mut lobby);
        while lobby.read().is_some() {}
        seen
    });
    (Client::new(gateway), gate)
}

fn logon(name: &str) -> client::CharLogon {
    client::CharLogon { name: name.into() }
}

fn join(request_id: u16) -> client::JoinGame {
    client::JoinGame { request_id, game_name: "game".into(), password: String::new() }
}

fn answer(request_id: u16, result: u32) -> server::JoinGame {
    server::JoinGame { request_id, game_token: 7, unknown: 0, game_server_ip: Ipv4([0; 4]), game_hash: 0x1234_5678, result }
}

fn endpoint(request_id: u16, ticket: &[u8]) -> server::JoinGameEndpoint {
    let candidates = vec!["127.0.0.1:24999".parse().unwrap(), "[::1]:24998".parse().unwrap()];
    server::JoinGameEndpoint {
        ticket: ticket.into(),
        ..server::JoinGameEndpoint::new(request_id, candidates, [3; 32], JoinReach::Punch)
    }
}

/// What the engine gets for a join that leads nowhere. It takes any address but zero for a good answer.
fn no_join(request_id: u16) -> Vec<u8> {
    let [low, high] = request_id.to_le_bytes();
    [&[4, low, high][..], &[0; 12], &[0x7a, 0, 0, 0]].concat()
}

/// Lets the hero in that the client chooses, and into the game it joins.
fn let_play(lobby: &mut Lobby) {
    lobby.take::<client::CharLogon>(0x07);
    lobby.send(0x07, &server::CharLogon { result: 0 });
    let request_id = lobby.take::<client::JoinGame>(0x04).request_id;
    lobby.send(0xe4, &endpoint(request_id, b"ticket"));
    lobby.send(0x04, &answer(request_id, 0));
}

/// The client's side of [`choose_on_gateway`].
fn choose(client: &mut Client) {
    assert_eq!(client.read()[0], 0x19);
    assert_eq!(client.send(0x07, &logon("hero")), None);
    assert_eq!(client.read(), [7, 0, 0, 0, 0]);
}

#[test]
fn a_good_join_gives_its_endpoint_once() {
    let ticket = [9; 1500];
    let (mut client, gate) = in_lobby(move |lobby| {
        choose_on_gateway(lobby);
        lobby.take::<client::JoinGame>(0x04);
        lobby.0.write_all(&mcp_frame(0xe5, &[0; 2000]).unwrap()).unwrap();
        lobby.send(0xe4, &endpoint(5, &ticket));
        lobby.send(0x04, &answer(5, 0));
    });
    choose(&mut client);
    client.send(0x04, &join(5));
    let expected = server::JoinGame { game_server_ip: Ipv4([198, 18, 0, 1]), ..answer(5, 0) };
    assert_eq!(client.read(), frame(0x04, &expected));
    let Client { reader, writer, gateway } = client;
    drop((reader, writer));
    let got = gateway.player.take_endpoint().unwrap();
    assert_eq!(got.candidates, endpoint(5, b"").candidates);
    assert_eq!((got.certificate, got.reach, got.ticket.expose()), ([3; 32], JoinReach::Punch, &ticket[..]));
    assert_eq!((got.token, got.hash, got.hero), (7, 0x1234_5678, Hero { name: "hero".into(), class: 3 }));
    assert!(gateway.player.take_endpoint().is_none());
    gate.join().unwrap();
}

#[test]
fn an_endpoint_belongs_to_the_last_join_only() {
    let (mut client, gate) = in_lobby(|lobby| {
        choose_on_gateway(lobby);
        // Not asked for.
        lobby.send(0xe4, &endpoint(1, b"unasked"));
        lobby.send(0x04, &answer(1, 0));
        // Another one's id, and a refusal with one.
        lobby.take::<client::JoinGame>(0x04);
        lobby.send(0xe4, &endpoint(9, b"other"));
        lobby.send(0x04, &answer(2, 0));
        lobby.take::<client::JoinGame>(0x04);
        lobby.send(0xe4, &endpoint(3, b"refused"));
        lobby.send(0x04, &answer(3, 0x2a));
        // Good, and then a new join takes it back.
        lobby.take::<client::JoinGame>(0x04);
        lobby.send(0xe4, &endpoint(4, b"old"));
        lobby.send(0x04, &answer(4, 0));
        lobby.take::<client::JoinGame>(0x04);
        lobby.send(0x04, &answer(5, 0x2a));
    });
    choose(&mut client);
    assert_eq!(client.read(), no_join(1));
    assert!(client.gateway.player.take_endpoint().is_none());
    for (id, result) in [(2, 0x7a), (3, 0x2a), (4, 0), (5, 0x2a)] {
        client.send(0x04, &join(id));
        assert_eq!(client.read()[15..], u32::to_le_bytes(result));
        if id != 4 {
            assert!(client.gateway.player.take_endpoint().is_none(), "{id}");
        }
    }
    gate_end(client, gate);
}

#[test]
fn a_warlock_is_refused_here() {
    let (mut client, gate) = in_lobby(|lobby| {
        lobby.send(0x19, &heroes(&[("Hero", 3), ("Other", 7)]));
        let chosen = lobby.take::<client::CharLogon>(0x07);
        lobby.send(0x07, &server::CharLogon { result: 0 });
        chosen
    });
    let list = client.read();
    assert_eq!(list, frame(0x19, &heroes(&[("Hero", 3), ("Other", 7)])), "the menus show it");
    assert_eq!(client.send(0x07, &logon("oTHER")), Some(vec![7, 0x7a, 0, 0, 0]));
    let stop = Stop::new();
    stop.stop();
    assert!(client.writer.send(&frame(0x07, &logon("Other")), &stop, limit()).unwrap_err().is_stopped());
    assert_eq!(client.send(0x07, &logon("Hero")), None);
    assert_eq!(client.read(), [7, 0, 0, 0, 0]);
    assert_eq!(gate_end(client, gate), logon("Hero"));
}

#[test]
fn a_warlock_logs_on_with_class7() {
    let (mut client, gate) = in_lobby_of(true, |lobby| {
        lobby.send(0x19, &heroes(&[("Other", 7)]));
        let chosen = lobby.take::<client::CharLogon>(0x07);
        lobby.send(0x07, &server::CharLogon { result: 0 });
        lobby.take::<client::JoinGame>(0x04);
        lobby.send(0xe4, &endpoint(1, b"ticket"));
        lobby.send(0x04, &answer(1, 0));
        chosen
    });
    client.read();
    assert_eq!(client.send(0x07, &logon("Other")), None);
    assert_eq!(client.read(), [7, 0, 0, 0, 0]);
    assert_eq!(client.send(0x04, &join(1)), None);
    client.read();
    let hero = client.gateway.player.take_endpoint().map(|endpoint| endpoint.hero);
    assert_eq!(hero, Some(Hero { name: "Other".into(), class: 7 }));
    assert_eq!(gate_end(client, gate), logon("Other"));
}

fn gate_end<T>(client: Client, gate: thread::JoinHandle<T>) -> T {
    drop(client);
    gate.join().unwrap()
}

#[test]
fn a_hero_is_known_from_its_creation_and_not_without_a_good_choice() {
    let (mut client, gate) = in_lobby(|lobby| {
        for (created, chosen) in [(0x14, 0), (0, 0x46), (0, 0)] {
            lobby.take::<client::CharCreate>(0x02);
            lobby.send(0x02, &server::CharCreate { result: created });
            lobby.take::<client::CharLogon>(0x07);
            lobby.send(0x07, &server::CharLogon { result: chosen });
        }
        lobby.take::<client::JoinGame>(0x04);
        lobby.send(0xe4, &endpoint(1, b"ticket"));
        lobby.send(0x04, &answer(1, 0));
    });
    for good in [false, false, true] {
        client.send(0x02, &client::CharCreate { character_class: 6, flags: 0x20, name: "New".into() });
        client.read();
        client.send(0x07, &logon("New"));
        client.read();
        let refusal = client.send(0x04, &join(1));
        assert_eq!(refusal, (!good).then(|| no_join(1)));
        if good {
            client.read();
        }
        let hero = client.gateway.player.take_endpoint().map(|endpoint| endpoint.hero);
        assert_eq!(hero, good.then(|| Hero { name: "New".into(), class: 6 }));
    }
    gate_end(client, gate);
}

/// The engine lists the heroes once and then only names one on each new stream.
#[test]
fn a_hero_stays_known_on_the_next_stream() {
    let (gateway, gate) = signed_in(|gate| {
        let mut first = Lobby::accept(&gate);
        choose_on_gateway(&mut first);
        assert_eq!(first.read(), None);
        drop(first);
        let mut second = Lobby::accept(&gate);
        let_play(&mut second);
        assert_eq!(second.read(), None);
    });
    let mut client = Client::new(gateway);
    choose(&mut client);
    let Client { reader, writer, gateway } = client;
    drop((reader, writer));
    let mut client = Client::new(gateway);
    assert_eq!(client.send(0x07, &logon("hero")), None);
    assert_eq!(client.read(), [7, 0, 0, 0, 0]);
    assert_eq!(client.send(0x04, &join(5)), None);
    assert_eq!(client.read()[15..], [0; 4]);
    let hero = client.gateway.player.take_endpoint().map(|endpoint| endpoint.hero);
    assert_eq!(hero, Some(Hero { name: "hero".into(), class: 3 }));
    gate_end(client, gate);
}

#[test]
fn no_game_without_a_known_hero_reaches_the_gateway() {
    let (mut client, gate) = in_lobby(|lobby| {
        lobby.send(0x19, &heroes(&[("Hero", 3)]));
        lobby.take::<client::CharLogon>(0x07);
        lobby.send(0x07, &server::CharLogon { result: 0 });
        lobby.read()
    });
    client.read();
    let create = client::CreateGame { request_id: 0x0106, game_name: "game".into(), ..Default::default() };
    let no_game = Some(vec![3, 6, 1, 0, 0, 0, 0, 0x7a, 0, 0, 0]);
    assert_eq!(client.send(0x04, &join(0x0105)), Some(no_join(0x0105)), "none chosen");
    assert_eq!(client.send(0x03, &create), no_game);
    assert_eq!(client.send(0x07, &logon("stranger")), None);
    assert_eq!(client.read(), [7, 0, 0, 0, 0]);
    assert_eq!(client.send(0x04, &join(0x0107)), Some(no_join(0x0107)), "not on the list");
    assert_eq!(client.send(0x03, &create), no_game);
    assert!(client.gateway.player.take_endpoint().is_none());
    assert_eq!(gate_end(client, gate), None);
}

#[test]
fn a_good_join_without_its_endpoint_is_a_refusal_for_the_engine() {
    let (mut client, gate) = in_lobby(|lobby| {
        choose_on_gateway(lobby);
        for id in [5, 6] {
            lobby.take::<client::JoinGame>(0x04);
            if id == 6 {
                lobby.send(0xe4, &endpoint(5, b"late"));
            }
            lobby.send(0x04, &server::JoinGame { game_server_ip: Ipv4([10, 0, 0, 1]), ..answer(id, 0) });
        }
    });
    choose(&mut client);
    for id in [5, 6] {
        assert_eq!(client.send(0x04, &join(id)), None);
        assert_eq!(client.read(), no_join(id));
        assert!(client.gateway.player.take_endpoint().is_none());
    }
    gate_end(client, gate);
}

#[test]
fn another_sign_in_knows_no_hero_of_the_last_one() {
    let (mut client, gate) = in_lobby(choose_on_gateway);
    choose(&mut client);
    gate_end(client, gate);
    let (mut client, gate) = in_lobby(|lobby| {
        lobby.take::<client::CharLogon>(0x07);
        lobby.send(0x07, &server::CharLogon { result: 0 });
        lobby.read()
    });
    client.send(0x07, &logon("hero"));
    client.read();
    assert_eq!(client.send(0x04, &join(5)), Some(no_join(5)));
    assert_eq!(gate_end(client, gate), None);
}

#[test]
fn a_full_account_learns_no_more_heroes() {
    let (mut client, gate) = in_lobby(|lobby| {
        for _ in 0..=MAX_HEROES {
            lobby.take::<client::CharCreate>(0x02);
            lobby.send(0x02, &server::CharCreate { result: 0 });
        }
        for _ in 0..2 {
            lobby.take::<client::CharLogon>(0x07);
            lobby.send(0x07, &server::CharLogon { result: 0 });
        }
        lobby.take::<client::JoinGame>(0x04);
        lobby.send(0x04, &answer(5, 0x2a));
    });
    for n in 0..=MAX_HEROES {
        client.send(0x02, &client::CharCreate { character_class: 6, flags: 0x20, name: format!("h{n}") });
        client.read();
    }
    for (name, known) in [("h255", false), ("H254", true)] {
        client.send(0x07, &logon(name));
        client.read();
        assert_eq!(client.send(0x04, &join(5)), (!known).then(|| no_join(5)), "{name}");
    }
    assert_eq!(client.read()[15..], [0x2a, 0, 0, 0]);
    gate_end(client, gate);
}

#[test]
fn frames_of_wrong_lengths() {
    let good = mcp_frame(0x12, b"\0motd\0").unwrap();
    for (sent, ok) in [
        (good, true),
        (mcp_frame(0x12, &[0; 1024]).unwrap(), false),
        (vec![2, 0, 0x12], false),
        (mcp_frame(0x04, &[0; 3]).unwrap(), false),
        (mcp_frame(0xe4, &[0; 3]).unwrap(), false),
    ] {
        let (mut client, gate) = in_lobby(move |lobby| lobby.0.write_all(&sent).unwrap());
        let got = client.try_read();
        assert_eq!(got.map_err(|ended| ended.reason), if ok { Ok(b"\x12\0motd\0".to_vec()) } else { Err(Reason::Protocol) });
        gate_end(client, gate);
    }
}

#[test]
fn a_place_that_is_still_taken_is_waited_for() {
    let (free, taken) = mpsc::channel();
    let (gateway, gate) = signed_in(move |gate| {
        let mut first = Lobby::accept(&gate);
        assert_eq!(first.read(), None);
        // Over on the wire, so another stream may open, but not let go.
        first.0.shutdown(Shutdown::Both).unwrap();
        taken.recv_timeout(Duration::from_secs(20)).unwrap();
        drop(first);
        let mut second = Lobby::accept(&gate);
        let (startup, next) = (second.read().unwrap(), second.read().unwrap());
        second.send(0x01, &server::Startup { result: 0 });
        (startup, next, second.read().unwrap(), second.read())
    });
    let stop = Stop::new();
    drop(gateway.player.open_realm(&stop, limit()).unwrap());
    let (mut reader, writer) = gateway.player.open_realm(&stop, limit()).unwrap();
    assert_eq!(writer.send(&[1, 2, 3], &stop, limit()), Ok(None));
    let mut frame = Vec::new();
    let mut fastest = Duration::MAX;
    while reader.busy < 4 {
        let (busy, started) = (reader.busy, Instant::now());
        assert_eq!(reader.read(&mut frame, &stop, started), Ok(false));
        if reader.busy > busy {
            fastest = fastest.min(started.elapsed());
        }
        thread::sleep(Duration::from_millis(1));
    }
    assert!(fastest < BUSY_PAUSE, "a refusal took {fastest:?} of a reader without time");
    // Goes out with the next stream.
    assert_eq!(writer.send(&[0x12], &stop, limit()), Ok(None));
    free.send(()).unwrap();
    assert_eq!(reader.read(&mut frame, &stop, limit()), Ok(true));
    assert_eq!(frame, [1, 0, 0, 0, 0]);
    assert_eq!(writer.send(&[0x12], &stop, limit()), Ok(None));
    drop((reader, writer));
    assert_eq!(gate.join().unwrap(), ((1, vec![2, 3]), (0x12, vec![]), (0x12, vec![]), None));
}

/// A gateway that never lets go of the first realm stream, and a client that has met its refusal on another one. A message to
/// the gateway makes it close the connection with 7.
fn without_a_place() -> (RealmReader, RealmWriter, crate::Gateway, mpsc::Sender<()>, thread::JoinHandle<()>) {
    let (free, taken) = mpsc::channel();
    let (gateway, gate) = signed_in(move |gate| {
        let mut first = Lobby::accept(&gate);
        assert_eq!(first.read(), None);
        first.0.shutdown(Shutdown::Both).unwrap();
        if taken.recv_timeout(Duration::from_secs(20)).is_ok() {
            gate.conn.close(7, b"");
        }
    });
    let stop = Stop::new();
    drop(gateway.player.open_realm(&stop, limit()).unwrap());
    let (mut reader, writer) = gateway.player.open_realm(&stop, limit()).unwrap();
    while reader.busy == 0 {
        assert_eq!(reader.read(&mut Vec::new(), &stop, Instant::now() + Duration::from_millis(20)), Ok(false));
    }
    (reader, writer, gateway, free, gate)
}

#[test]
fn a_place_that_never_gets_free_ends_the_stream_before_the_gateway_ends_everything() {
    let (mut reader, writer, mut gateway, free, gate) = without_a_place();
    let ended = reader.read(&mut Vec::new(), &Stop::new(), limit()).unwrap_err();
    assert_eq!((ended.reason, reader.busy), (Reason::Unavailable, BUSY_TRIES));
    assert_eq!(writer.send(&[0x12], &Stop::new(), limit()).unwrap_err().reason, Reason::Unavailable);
    assert_eq!(gateway.reader.read(&mut Vec::new(), &Stop::new(), Instant::now() + Duration::from_millis(20)), Ok(false));
    drop(free);
    gate.join().unwrap();
}

#[test]
fn more_than_can_be_said_again_ends_a_stream_without_a_place() {
    let (mut reader, writer, _gateway, free, gate) = without_a_place();
    let sent = (0..MAX_OPENING).map(|_| writer.send(&[0x12], &Stop::new(), limit())).find(Result::is_err);
    assert_eq!(sent.unwrap().unwrap_err().reason, Reason::Unavailable);
    assert_eq!(reader.read(&mut Vec::new(), &Stop::new(), limit()).unwrap_err().reason, Reason::Unavailable);
    drop(free);
    gate.join().unwrap();
}

#[test]
fn a_wait_for_another_stream_is_no_refusal() {
    let (mut reader, writer, _gateway, free, gate) = without_a_place();
    let conn = reader.shared.conn.clone();
    // Takes the room for another stream, and the gateway doesn't see it.
    let held = open_stream(&conn, Call { stop: &Stop::new(), until: limit() }).unwrap();
    let started = Instant::now();
    while started.elapsed() < 3 * BUSY_PAUSE {
        assert_eq!(reader.read(&mut Vec::new(), &Stop::new(), Instant::now() + Duration::from_millis(20)), Ok(false));
    }
    assert_eq!(reader.busy, 1);
    let limited = Instant::now();
    reader.limit = Some(limited + Duration::from_millis(20));
    let ended = reader.read(&mut Vec::new(), &Stop::new(), limit()).unwrap_err();
    assert!(limited.elapsed() < Duration::from_secs(5), "it waited for the caller's deadline");
    assert_eq!(ended.reason, Reason::NoAnswer);
    assert_eq!(writer.send(&[0x12], &Stop::new(), limit()).unwrap_err(), ended);
    drop((held, free));
    gate.join().unwrap();
}

#[test]
fn a_writer_without_a_stream_hears_of_the_end() {
    let (mut reader, writer, _gateway, free, gate) = without_a_place();
    let stop = Stop::new();
    stop.stop();
    assert!(writer.send(&[0x12], &stop, limit()).unwrap_err().is_stopped());
    free.send(()).unwrap();
    let ended = reader.read(&mut Vec::new(), &Stop::new(), limit()).unwrap_err();
    assert_eq!((ended.reason, ended.detail), (Reason::Closed, 7));
    assert_eq!(writer.send(&[0x12], &Stop::new(), limit()).unwrap_err(), ended);
    gate.join().unwrap();
}

#[test]
fn a_gateway_that_takes_nothing_is_lost_for_both_sides() {
    let (hold, held) = mpsc::channel::<()>();
    let (gateway, gate) = signed_in(move |gate| {
        let lobby = Lobby::accept(&gate);
        // Nobody reads it.
        let _ = held.recv();
        drop(lobby);
    });
    let Client { mut reader, writer, gateway } = Client::new(gateway);
    let read = thread::spawn(move || reader.read(&mut Vec::new(), &Stop::new(), limit()));
    let (writer, stop, started) = (lock(&writer.0.out).writer.clone(), Stop::new(), Instant::now());
    let long = mcp_frame(0x12, &[0; 8000]).unwrap();
    let ended = loop {
        assert!(started.elapsed() < Duration::from_secs(20), "it all went somewhere");
        if let Err(ended) = writer.send(&long, Call { stop: &stop, until: Instant::now() + Duration::from_millis(300) }) {
            break ended;
        }
    };
    assert_eq!(ended.reason, Reason::Lost);
    assert_eq!(read.join().unwrap().unwrap_err().reason, Reason::Lost);
    drop((hold, gateway));
    gate.join().unwrap();
}

#[test]
fn a_closed_connection_says_why_it_opens_no_stream() {
    use d2_transport::quic::LISTENER_BUSY_ERROR_CODE;
    for (code, reason, detail) in [(7, Reason::Closed, 7), (LISTENER_BUSY_ERROR_CODE, Reason::Unavailable, 0)] {
        let (send, is_in) = mpsc::channel();
        let (mut gateway, gate) = signed_in(move |gate| {
            is_in.recv().unwrap();
            gate.conn.close(code, b"");
            gate
        });
        send.send(()).unwrap();
        assert!(gateway.reader.read(&mut Vec::new(), &Stop::new(), limit()).is_err());
        let ended = gateway.player.open_realm(&Stop::new(), limit()).err().unwrap();
        assert_eq!((ended.reason, ended.detail), (reason, detail));
        drop(gate.join().unwrap());
    }
}

#[test]
fn a_ticket_does_not_stay_in_the_engines_buffer() {
    let (mut client, gate) = in_lobby(|lobby| lobby.send(0xe4, &endpoint(5, b"ticket")));
    let mut frame = vec![1; 4096];
    while client.reader.read(&mut frame, &Stop::new(), Instant::now() + Duration::from_millis(100)).unwrap()
        || frame.len() == 4096
    {}
    assert_eq!(frame.capacity(), 0);
    gate_end(client, gate);
}

#[test]
fn the_realm_stream_lives_without_the_player() {
    let (Client { mut reader, writer, gateway }, gate) = in_lobby(|lobby| {
        assert_eq!(lobby.read(), Some((0x12, vec![])));
        lobby.0.write_all(&mcp_frame(0x12, b"\0motd\0").unwrap()).unwrap();
    });
    // The connection ends with the chat.
    let crate::Gateway { reader: _chat, player, .. } = gateway;
    drop(player);
    assert_eq!(writer.send(&[0x12], &Stop::new(), limit()), Ok(None));
    assert_eq!(reader.read(&mut Vec::new(), &Stop::new(), limit()), Ok(true));
    drop((reader, writer));
    gate.join().unwrap();
}

#[test]
fn a_stop_ends_the_realm_stream_and_not_the_chat() {
    let (send, waiting) = mpsc::channel();
    let (gateway, gate) = signed_in(move |mut gate| {
        let mut lobby = Lobby::accept(&gate);
        assert_eq!(lobby.read().unwrap(), (0x12, vec![]));
        send.send(()).unwrap();
        assert!(lobby.read().is_none());
        gate.take::<d2_bnet::bncs_client::EnterChat>(0x0a)
    });
    let Client { mut reader, writer, gateway } = Client::new(gateway);
    let stop = Stop::new();
    let read = thread::spawn({
        let stop = stop.clone();
        move || reader.read(&mut Vec::new(), &stop, limit())
    });
    assert_eq!(writer.send(&[0x12], &stop, limit()), Ok(None));
    waiting.recv_timeout(Duration::from_secs(20)).unwrap();
    stop.stop();
    assert!(read.join().unwrap().unwrap_err().is_stopped());
    assert!(writer.send(&[0x12], &stop, limit()).unwrap_err().is_stopped());
    let enter = d2_bnet::frame::bncs_frame(0x0a, b"a\0\0").unwrap();
    gateway.writer.send(&enter, &Stop::new(), limit()).unwrap();
    gate.join().unwrap();
}

#[test]
fn the_gateway_can_end_the_stream_or_everything() {
    type End = fn(&Gate, &Lobby);
    let ends: [End; 2] = [|_, lobby| lobby.0.shutdown(Shutdown::Both).unwrap(), |gate, _| gate.conn.close(0, b"")];
    for end in ends {
        let (gateway, gate) = signed_in(move |gate| {
            let lobby = Lobby::accept(&gate);
            end(&gate, &lobby);
            gate
        });
        let mut client = Client::new(gateway);
        assert_eq!(client.try_read().unwrap_err().reason, Reason::Closed);
        drop(gate.join().unwrap());
    }
}
