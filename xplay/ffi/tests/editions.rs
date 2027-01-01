//! A game opens with the tables of either edition, and with no mixture of them. In one process, one game after the other.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![cfg(target_os = "linux")]
#![allow(clippy::unwrap_used, clippy::panic, clippy::indexing_slicing, reason = "a test")]

#[allow(dead_code, reason = "the other tests use the rest")]
mod realm;

#[allow(dead_code, reason = "the other tests use the rest")]
mod c_api;

use std::ffi::CString;
use std::ptr::null;

use d2_xplay_client::*;
use xplay_core::abi::*;
use xplay_core::maps::Edition;
use xplay_fakes::{PASSWORD, Server};

use c_api::{log, read, send, until};

/// From `xp_open` to a game channel that was asked to open with these tables.
fn open_game(server: &Server, tables: &[(TableKind, Vec<u8>)]) {
    let (host, trust) = (CString::new(server.addr().to_string()).unwrap(), server.fingerprint());
    let config = Config {
        struct_size: size_of::<Config>() as u32,
        abi_version: ABI_VERSION,
        host: host.as_ptr(),
        server_name: null(),
        trust: trust.as_ptr(),
        trust_size: 32,
        trust_kind: TRUST_FINGERPRINT,
        data_dir: null(),
        client_version: c"1.0".as_ptr(),
    };
    let password = CString::new(PASSWORD).unwrap();
    let credentials = Credentials {
        struct_size: size_of::<Credentials>() as u32,
        reserved: 0,
        account: c"Guest".as_ptr(),
        password: password.as_ptr(),
    };
    assert_eq!(unsafe { xp_open(&config) }, 0);
    assert_eq!(unsafe { xp_sign_in(&credentials) }, 0);
    until(Channel::Bnet, State::Open);
    assert_eq!(xp_open_channel(Channel::Realm as i32), 0);
    until(Channel::Realm, State::Open);
    assert_eq!(read(Channel::Realm)[0], 0x19);
    for (request, answer) in realm::joining() {
        send(Channel::Realm, &request);
        assert_eq!(read(Channel::Realm)[0], answer);
    }
    assert_eq!(xp_close_channel(Channel::Bnet as i32), 0);
    for (kind, rows) in tables {
        let row_count = (rows.len() / kind.row_size()) as u32;
        assert_eq!(unsafe { xp_set_tables(*kind as u32, kind.row_size() as u32, row_count, rows.as_ptr().cast()) }, 0);
    }
    assert_eq!(xp_open_channel(Channel::Game as i32), 0);
}

/// The translator is made before the node is reached, and it takes the hero into the world.
fn plays(edition: Edition) {
    let server = Server::start();
    let node = realm::node();
    let gate = realm::gateway(&server, &node, node.addr());
    open_game(&server, &realm::tables_for(edition));
    until(Channel::Game, State::Open);
    assert_eq!(read(Channel::Game), [0xAF, 0]);
    send(Channel::Game, &[&[0x68][..], &[0; 36]].concat());
    send(Channel::Game, &[0x6B]);
    assert_eq!(read(Channel::Game), [4]);
    send(Channel::Game, &[0x69]);
    assert_eq!(xp_close_channel(Channel::Game as i32), 0);
    assert_eq!(xp_close(), 0);
    realm::good(node, gate);
}

/// No translator, and the log names the table.
fn refuses(tables: &[(TableKind, Vec<u8>)], table: &str) {
    let server = Server::start();
    let node = realm::node();
    let gate = realm::gateway(&server, &node, node.addr());
    log();
    open_game(&server, tables);
    until(Channel::Game, State::Ended);
    assert_eq!(c_api::info(Channel::Game).reason, Reason::Internal as i32);
    let wanted = format!("the game's tables: {table}: not the number of rows that the id maps are for");
    let lines = log();
    assert!(lines.contains(&wanted), "{lines:?}");
    assert_eq!(xp_close(), 0);
    gate.join().unwrap();
}

/// The tables of one edition, with one of them from the other.
fn mixed(of: Edition, from: Edition, kind: TableKind) -> Vec<(TableKind, Vec<u8>)> {
    let other = realm::tables_for(from).into_iter().find(|t| t.0 == kind).unwrap();
    realm::tables_for(of).into_iter().map(|t| if t.0 == kind { other.clone() } else { t }).collect()
}

#[test]
fn each_edition_plays_and_a_mixture_does_not() {
    use Edition::{V005, Warlock};
    plays(V005);
    plays(Warlock);
    refuses(&mixed(V005, Warlock, TableKind::States), "states");
    refuses(&mixed(Warlock, V005, TableKind::Stats), "itemstatcost");
    refuses(&mixed(Warlock, V005, TableKind::Skills), "skills");
    // Item types, missiles, overlays and pet types come as counts, and the first of them that is off is named.
    refuses(&mixed(V005, Warlock, TableKind::Counts), "itemtypes");
}
