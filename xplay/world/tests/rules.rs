//! What holds for every message id.
// SPDX-License-Identifier: AGPL-3.0-or-later

mod common;

use common::Game;
use xplay_core::abi::Reason;
use xplay_core::translate::{ModChannel, ServerMessage};
use xplay_world::World;

#[test]
fn a_message_without_a_length_ends_the_game_and_never_reaches_the_engine() {
    for id in [0x17, 0x2B, 0x41, 0x80, 0x83, 0xAD, 0xB1, 0xB5, 0xE5, 0xEE, 0xFF] {
        let fault = Game::new().both(ServerMessage::Packet(&[id, 0, 0, 0])).unwrap_err();
        assert_eq!(fault.reason, Reason::Protocol, "0x{id:02X}");
    }
}

#[test]
fn what_1_14d_must_not_get_is_counted() {
    for (id, length) in [(0x40, 13), (0x6E, 1), (0x72, 1), (0x93, 8), (0x24, 90), (0xB2, 53), (0xE3, 7)] {
        let mut game = Game::new();
        let mut packet = vec![0; length];
        packet[0] = id;
        assert_eq!(game.server(&packet), Vec::<Vec<u8>>::new(), "0x{id:02X}");
        assert_eq!(game.skipped(true, id), 1, "0x{id:02X}");
    }
}

#[test]
fn what_the_items_left_out_is_told_too() {
    let mut game = Game::new();
    assert_eq!(game.skipped(true, 0x9C), 0);
    game.world = World::new(common::tables(), common::NoItems { silent: true, ..Default::default() }, common::JOIN);
    assert_eq!(game.skipped(true, 0x9C), 1);
}

#[test]
fn what_the_items_hold_leaves_before_a_message_of_the_charm_page() {
    let held = [4];
    let mut game = Game::new();
    game.world = World::new(common::tables(), common::NoItems { held: Some(held.into()), ..Default::default() }, common::JOIN);
    let mut page = || game.both(ServerMessage::Mod { channel: ModChannel::PlayerPages, payload: &[102, 0] }).unwrap();
    assert_eq!(page(), (vec![held.to_vec()], vec![]));
    assert_eq!(page(), (vec![], vec![]));
}

#[test]
fn the_connection_starts_once_and_uncompressed() {
    let mut game = Game::new();
    assert_eq!(game.server(&[0xAF, 1]), [[0xAF, 0]]);
    assert_eq!(game.server(&[0xAF, 1]), Vec::<Vec<u8>>::new());
}
