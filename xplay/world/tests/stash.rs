// SPDX-License-Identifier: AGPL-3.0-or-later
//! What the realm's stream may not say about shared stash items.
#![allow(clippy::unwrap_used, clippy::panic, clippy::indexing_slicing, reason = "a test")]

mod common;

use common::Game;
use xplay_core::abi::Reason;
use xplay_core::stash::SYNTHETIC_GUIDS;
use xplay_core::translate::ServerMessage;

fn removal(kind: u8, guid: u32) -> Vec<u8> {
    [&[0x0A, kind][..], &guid.to_le_bytes()].concat()
}

#[test]
fn only_the_adapter_removes_a_shared_stash_item() {
    const ITEM: u8 = 4;
    for guid in [SYNTHETIC_GUIDS, u32::MAX] {
        let mut game = Game::playing();
        let fault = game.both(ServerMessage::Packet(&removal(ITEM, guid))).unwrap_err();
        assert_eq!(fault.reason, Reason::Protocol);
    }
    let mut game = Game::playing();
    for (kind, guid) in [(ITEM, SYNTHETIC_GUIDS - 1), (1, SYNTHETIC_GUIDS), (2, u32::MAX)] {
        assert!(game.both(ServerMessage::Packet(&removal(kind, guid))).is_ok(), "{kind} {guid:#x}");
    }
}
