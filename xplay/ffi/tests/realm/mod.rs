//! A made-up realm on loopback with one hero and one game.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::io;
use std::net::SocketAddr;
use std::sync::Arc;
use std::thread::JoinHandle;

use d2_bnet::wire::{Body, Ipv4};
use d2_bnet::{mcp_client as hero, mcp_server as lobby};
use d2_transport::JoinReach;
use xplay_core::abi::TableKind;
use xplay_core::maps::{Edition, MapBundle, Table};
use xplay_fakes::{
    FakeNode, GAME_ID, GAME_TOKEN, Gate, Lobby, Offer, PAGES_ID, PATIENCE, Seat, Server, choose_on_gateway, classic_grant,
};

/// The items' made-up tables.
#[path = "../../../items/tests/common/mod.rs"]
pub mod items;

pub const WALK: [u8; 5] = [1, 2, 0, 3, 0];

/// Tables as long as the realm's: made up for the items, and nothing in the others.
pub fn tables() -> Vec<(TableKind, Vec<u8>)> {
    tables_for(Edition::V005)
}

pub fn tables_for(edition: Edition) -> Vec<(TableKind, Vec<u8>)> {
    let maps = MapBundle::of(edition).unwrap();
    let counted = [Table::Missiles, Table::Overlay, Table::Sounds, Table::SuperUniques, Table::PetType, Table::ItemTypes];
    let sizes = [items::SIZES.set_items, items::SIZES.unique_items, items::SIZES.books].map(|count| count as usize);
    let counts = sizes.into_iter().chain(counted.map(|table| maps.classic_rows(table)));
    let empty = [
        (TableKind::Skills, Table::Skills),
        (TableKind::Monsters, Table::MonStats),
        (TableKind::Looks, Table::MonStats2),
        (TableKind::Objects, Table::Objects),
        (TableKind::States, Table::States),
        (TableKind::Classes, Table::CharStats),
    ]
    .map(|(kind, table)| (kind, vec![0; kind.row_size() * maps.classic_rows(table)]));
    let counts = (TableKind::Counts, counts.flat_map(|count| (count as u32).to_le_bytes()).collect());
    let filled = [
        (TableKind::Stats, items::stat_rows_for(edition).iter().flat_map(items::pack_stat).collect()),
        (TableKind::Items, items::item_rows().iter().flat_map(items::pack_item).collect()),
        (TableKind::Runes, items::rune_rows().iter().flat_map(items::pack_rune).collect()),
        counts,
    ];
    empty.into_iter().chain(filled).collect()
}

/// As the engine sees it.
pub fn frame(id: u8, body: &impl Body) -> Vec<u8> {
    [&[id], body.to_body().unwrap().as_slice()].concat()
}

/// The engine's side of the way from the list of heroes to the game: what it sends and how the answer begins.
pub fn joining() -> [(Vec<u8>, u8); 2] {
    let join = hero::JoinGame { request_id: 5, game_name: "game".into(), password: String::new() };
    [(frame(7, &hero::CharLogon { name: "hero".into() }), 7), (frame(4, &join), 4)]
}

/// A gateway that signs Guest in and lets the hero join the game at `to` on `node`. It goes on until the player leaves.
pub fn gateway(server: &Server, node: &Arc<FakeNode>, to: SocketAddr) -> JoinHandle<()> {
    gateway_with(server, node, to, false, lobby)
}

pub fn lobby(gate: &Gate) -> Lobby {
    let mut realm = Lobby::accept(gate);
    choose_on_gateway(&mut realm);
    realm
}

/// The same, with its own way to the stream on which the hero is chosen.
pub fn gateway_with(
    server: &Server,
    node: &Arc<FakeNode>,
    to: SocketAddr,
    new: bool,
    choose: impl FnOnce(&Gate) -> Lobby + Send + 'static,
) -> JoinHandle<()> {
    let node = Arc::clone(node);
    server.serve(move |next| {
        let mut gate = next();
        gate.greet();
        if new {
            assert_eq!(gate.asked_to_create(), "Guest");
            gate.say_created(0, None);
        }
        assert_eq!(gate.let_in(), "Guest");
        let mut realm = choose(&gate);
        let request_id = realm.take::<hero::JoinGame>(4).request_id;
        let ticket = node.ticket("Hero", classic_grant(gate.session_key));
        let endpoint = lobby::JoinGameEndpoint::new(request_id, vec![to], node.fingerprint(), JoinReach::Direct);
        realm.send(0xE4, &lobby::JoinGameEndpoint { ticket, ..endpoint });
        let game_server_ip = Ipv4([0; 4]);
        let answer =
            lobby::JoinGame { request_id, game_token: GAME_ID, unknown: 0, game_server_ip, game_hash: GAME_TOKEN, result: 0 };
        realm.send(4, &answer);
        gate.gone();
    })
}

/// Ends the game from the server's side. What counts has arrived by now, and the client may be gone before it answers this.
pub fn goodbye(seat: &mut Seat) -> io::Result<()> {
    let _ = seat.stream.finish_and_drain(PATIENCE);
    Ok(())
}

/// Says [4] when the hero is in the world, and [5] for each step until 0x69.
pub fn node() -> Arc<FakeNode> {
    Arc::new(FakeNode::start(|seat| {
        let login = seat.join(&Offer::default())?;
        assert_eq!((login.class_id, &login.client_name[..5]), (3, &b"Hero\0"[..]));
        assert_eq!(seat.read()?, [0x6B]);
        seat.send(&[4])?;
        assert_eq!(seat.read_mod(PAGES_ID)?.first(), Some(&1), "the charm page's hello");
        loop {
            match seat.read()?.as_slice() {
                [0x69] => return goodbye(seat),
                step => assert_eq!(step, WALK),
            }
            seat.send(&[5])?;
        }
    }))
}

pub fn good(node: Arc<FakeNode>, gate: JoinHandle<()>) {
    gate.join().unwrap();
    let ends = Arc::into_inner(node).unwrap().finish();
    assert!(ends.len() == 1 && ends[0].is_ok(), "{ends:?}");
}
