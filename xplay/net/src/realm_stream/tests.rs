// SPDX-License-Identifier: AGPL-3.0-or-later

use std::io::{Read, Write};
use std::net::Shutdown;
use std::sync::mpsc;
use std::thread;

use d2_bnet::frame::mcp_frame;
use d2_bnet::wire::{CBytes, Ipv4};
use d2_transport::quic::QuicStream;

use super::*;
use crate::testing::{Gate, limit, not_late, signed_in};

/// The gateway's side of a realm stream.
struct Lobby(QuicStream);

impl Lobby {
    fn accept(gate: &Gate) -> Self {
        let mut stream = gate.conn.accept_bi().unwrap();
        stream.set_read_timeout(Some(Duration::from_secs(20))).unwrap();
        let mut first = [0];
        stream.read_exact(&mut first).unwrap();
        assert_eq!(first, [PROTOCOL_BNCS]);
        Self(stream)
    }

    fn read(&mut self) -> Option<(u8, Vec<u8>)> {
        let mut header = [0; 3];
        self.0.read_exact(&mut header).map_err(not_late).ok()?;
        let mut body = vec![0; usize::from(u16::from_le_bytes([header[0], header[1]])) - 3];
        self.0.read_exact(&mut body).map_err(not_late).ok()?;
        Some((header[2], body))
    }

    fn take<T: Body>(&mut self, id: u8) -> T {
        let (got, body) = self.read().expect("the client is gone");
        assert_eq!(got, id);
        T::from_body(&body).unwrap()
    }

    fn send(&mut self, id: u8, body: &impl Body) {
        self.0.write_all(&mcp_frame(id, &body.to_body().unwrap()).unwrap()).unwrap();
    }
}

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
    let (gateway, gate) = signed_in(|gate| {
        let mut lobby = Lobby::accept(&gate);
        let seen = play(&mut lobby);
        while lobby.read().is_some() {}
        seen
    });
    (Client::new(gateway), gate)
}

fn heroes(of: &[(&str, u8)]) -> server::CharList2 {
    let looks = |class: u8| {
        let mut looks = vec![0xff; 33];
        looks[13] = class + 1;
        CBytes(looks)
    };
    let characters =
        of.iter().map(|&(name, class)| server::Character2 { expiration: 1, name: name.into(), statstring: looks(class) });
    server::CharList2 { requested: 8, total: of.len() as u32, characters: characters.collect() }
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

/// Lists one hero and lets it in, on both sides.
fn choose_on_gateway(lobby: &mut Lobby) {
    lobby.send(0x19, &heroes(&[("Hero", 3)]));
    assert_eq!(lobby.take::<client::CharLogon>(0x07), logon("hero"));
    lobby.send(0x07, &server::CharLogon { result: 0 });
}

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
    assert_eq!(client.read(), frame(0x04, &answer(1, 0)));
    assert!(client.gateway.player.take_endpoint().is_none());
    for (id, result) in [(2, 0), (3, 0x2a), (4, 0), (5, 0x2a)] {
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
        lobby.take::<client::CharLogon>(0x07)
    });
    let list = client.read();
    assert_eq!(list, frame(0x19, &heroes(&[("Hero", 3), ("Other", 7)])), "the menus show it");
    assert_eq!(client.send(0x07, &logon("oTHER")), Some(vec![7, 0x7a, 0, 0, 0]));
    assert_eq!(client.send(0x07, &logon("Hero")), None);
    assert_eq!(gate_end(client, gate), logon("Hero"));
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
            lobby.take::<client::JoinGame>(0x04);
            lobby.send(0xe4, &endpoint(1, b"ticket"));
            lobby.send(0x04, &answer(1, 0));
        }
    });
    for good in [false, false, true] {
        client.send(0x02, &client::CharCreate { character_class: 6, flags: 0x20, name: "New".into() });
        client.read();
        client.send(0x07, &logon("New"));
        client.read();
        client.send(0x04, &join(1));
        client.read();
        let hero = client.gateway.player.take_endpoint().map(|endpoint| endpoint.hero);
        assert_eq!(hero, good.then(|| Hero { name: "New".into(), class: 6 }));
    }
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
        let startup = second.read().unwrap();
        second.send(0x01, &server::Startup { result: 0 });
        (startup, second.read().unwrap(), second.read())
    });
    let stop = Stop::new();
    drop(gateway.player.open_realm(&stop, limit()).unwrap());
    let (mut reader, writer) = gateway.player.open_realm(&stop, limit()).unwrap();
    assert_eq!(writer.send(&[1, 2, 3], &stop, limit()), Ok(None));
    let mut frame = Vec::new();
    while reader.busy == 0 {
        assert_eq!(reader.read(&mut frame, &stop, Instant::now() + Duration::from_millis(100)), Ok(false));
    }
    free.send(()).unwrap();
    assert_eq!(reader.read(&mut frame, &stop, limit()), Ok(true));
    assert_eq!(frame, [1, 0, 0, 0, 0]);
    assert_eq!(writer.send(&[0x12], &stop, limit()), Ok(None));
    drop((reader, writer));
    assert_eq!(gate.join().unwrap(), ((1, vec![2, 3]), (0x12, vec![]), None));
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
