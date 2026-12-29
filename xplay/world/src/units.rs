//! What has to be remembered about units between messages.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::{HashMap, HashSet};

use crate::wire;

pub const PLAYER: u8 = 0;
pub const MONSTER: u8 = 1;
pub const OBJECT: u8 = 2;
pub const MISSILE: u8 = 3;
pub const ITEM: u8 = 4;
pub const WARP: u8 = 5;

const PETTYPE_HIREABLE: u8 = 7;

/// More of one kind than any game has: the server is broken, and the memory of a phone is not endless.
const MOST: usize = 65536;

/// Forgotten on 0x0A, 0x5C and at the end of the game.
#[derive(Debug, Default)]
pub struct Units {
    /// The player's own unit, from 0x0B.
    pub own: Option<u32>,
    /// True while the client's preset-talk buffer (0x27) is allocated for an NPC dialog.
    pub npc_text_ready: bool,
    /// Class of each player the engine knows, in the realm's numbers.
    players: HashMap<u32, u8>,
    /// Class of each object the engine has, in 1.14d numbers.
    objects: HashMap<u32, u16>,
    /// Native-only objects dropped at 0x51 so follow-up messages for them are dropped too.
    dropped_objects: HashSet<u32>,
    /// Portals (0x3B/0x3C) to area 137: shown to the engine, but clicks emit a local notice.
    closed_portals: HashSet<u32>,
    /// Living hireling GUID per owner GUID (from 0x81 / 0x7A).
    living_mercs: HashMap<u32, u32>,
    /// True after 0x9B reports a dead hireling and until 0x9B(0xFFFF) or 0x81/0x7A revives/replaces it.
    own_merc_dead: bool,
    /// A 0x62 is on its way: the server would take a second one for a living mercenary and delete it with its items.
    revive_asked: bool,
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
        self.dropped_objects.remove(&guid);
        self.closed_portals.remove(&guid);
        self.objects.insert(guid, class);
        self.objects.len() <= MOST
    }

    #[must_use]
    pub fn drop_object(&mut self, guid: u32) -> bool {
        self.objects.remove(&guid);
        self.closed_portals.remove(&guid);
        self.dropped_objects.insert(guid);
        self.dropped_objects.len() <= MOST
    }

    pub fn is_dropped_object(&self, guid: u32) -> bool {
        self.dropped_objects.contains(&guid)
    }

    #[must_use]
    pub fn close_portal(&mut self, guid: u32) -> bool {
        self.closed_portals.insert(guid);
        self.closed_portals.len() <= MOST
    }

    pub fn open_portal(&mut self, guid: u32) {
        self.closed_portals.remove(&guid);
    }

    pub fn is_closed_portal(&self, guid: u32) -> bool {
        self.closed_portals.contains(&guid)
    }

    /// Forgets an object on 0x0A. Returns true if it was remembered as a dropped native-only object.
    pub fn remove(&mut self, kind: u8, guid: u32) -> bool {
        if kind == OBJECT {
            self.objects.remove(&guid);
            self.closed_portals.remove(&guid);
            return self.dropped_objects.remove(&guid);
        }
        false
    }

    pub fn left(&mut self, guid: u32) {
        self.players.remove(&guid);
        self.living_mercs.remove(&guid);
    }

    pub fn own_merc_dead(&self) -> bool {
        self.own_merc_dead && self.own.is_none_or(|own| !self.living_mercs.contains_key(&own))
    }

    /// True once for each answer of the server (0x2A or 0x9B).
    #[must_use]
    pub fn ask_revive(&mut self) -> bool {
        !std::mem::replace(&mut self.revive_asked, true)
    }

    /// Tracks own player and mercenary liveness across modules (0x0B, 0x7A, 0x81, 0x9B, 0x5C).
    pub fn observe_server(&mut self, p: &[u8]) {
        match p.first().copied() {
            Some(0x0B) if wire::u8_at(p, 1) == Some(PLAYER) && self.own.is_none() => {
                self.own = wire::u32_at(p, 2);
            }
            Some(0x7A) => {
                let (Some(add), Some(pet_id)) = (wire::u8_at(p, 1), wire::u32_at(p, 9)) else { return };
                if add == 0 {
                    self.living_mercs.retain(|_, &mut id| id != pet_id);
                } else if wire::u8_at(p, 2) == Some(PETTYPE_HIREABLE)
                    && let Some(owner) = wire::u32_at(p, 5)
                {
                    self.note_living_merc(owner, pet_id);
                }
            }
            Some(0x81) if wire::u8_at(p, 1) == Some(PETTYPE_HIREABLE) => {
                if let (Some(owner), Some(pet_id)) = (wire::u32_at(p, 4), wire::u32_at(p, 8)) {
                    self.note_living_merc(owner, pet_id);
                }
            }
            Some(0x2A) => self.revive_asked = false,
            Some(0x9B) => {
                self.revive_asked = false;
                if let Some(name_id) = wire::u16_at(p, 1) {
                    if name_id == u16::MAX {
                        self.own_merc_dead = false;
                    } else {
                        self.own_merc_dead = true;
                        if let Some(own) = self.own {
                            self.living_mercs.remove(&own);
                        }
                    }
                }
            }
            Some(0x5C) => {
                if let Some(guid) = wire::u32_at(p, 1) {
                    self.living_mercs.remove(&guid);
                }
            }
            _ => {}
        }
    }

    fn note_living_merc(&mut self, owner: u32, pet_id: u32) {
        if self.living_mercs.len() < MOST || self.living_mercs.contains_key(&owner) || self.own == Some(owner) {
            self.living_mercs.insert(owner, pet_id);
        }
        if self.own == Some(owner) {
            self.own_merc_dead = false;
        }
    }
}
