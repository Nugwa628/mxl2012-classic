//! What has to be remembered about units between messages.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::HashMap;

pub const PLAYER: u8 = 0;
pub const MONSTER: u8 = 1;
pub const OBJECT: u8 = 2;
pub const MISSILE: u8 = 3;
pub const ITEM: u8 = 4;
pub const WARP: u8 = 5;

/// More of one kind than any game has: the server is broken, and the memory of a phone is not endless.
const MOST: usize = 65536;

/// Forgotten on 0x0A, 0x5C and at the end of the game.
#[derive(Debug, Default)]
pub struct Units {
    /// The player's own unit, from 0x0B.
    pub own: Option<u32>,
    /// Class of each player the engine knows, in the realm's numbers.
    players: HashMap<u32, u8>,
    /// Class of each object the engine has.
    objects: HashMap<u32, u16>,
}

impl Units {
    pub fn player(&self, guid: u32) -> Option<u8> {
        self.players.get(&guid).copied()
    }

    pub fn object(&self, guid: u32) -> Option<u16> {
        self.objects.get(&guid).copied()
    }

    /// False if there are too many.
    #[must_use]
    pub fn add_player(&mut self, guid: u32, class: u8) -> bool {
        self.players.insert(guid, class);
        self.players.len() <= MOST
    }

    /// False if there are too many.
    #[must_use]
    pub fn add_object(&mut self, guid: u32, class: u16) -> bool {
        self.objects.insert(guid, class);
        self.objects.len() <= MOST
    }

    pub fn remove(&mut self, kind: u8, guid: u32) {
        if kind == OBJECT {
            self.objects.remove(&guid);
        }
    }

    pub fn left(&mut self, guid: u32) {
        self.players.remove(&guid);
    }
}
