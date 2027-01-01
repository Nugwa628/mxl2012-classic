//! What has to come out for one message, worked out from the id maps and not with the code under test: each field stays,
//! moves to its number on the other side, or is left out and counted. And messages to try it with.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::{HashMap, HashSet};
use std::sync::Arc;

use d2_gs::d2gs_messages::{CLIENT_WIDTHS, FrameLen, SERVER_WIDTHS, c2s_frame_len, s2c_frame_len};
use d2_gs::d2r::{Event as D2rEvent, WarlockMinion, WarlockState};
use d2_gs::item_commands::{ItemGuid, encode_item_stat_for_profile, parse_item_stat_for_profile};
use d2_gs::monsters::{
    AssignBits, AssignStop, AssignTables, MonsterClassId, SentStat, ServerUnitId, SuperUniqueId, UniqueInfo, decode_assign_bits,
    encode_assign_bits,
};
use d2_gs::unit_states::{SendWidth, StateMessage, StateStat, decode_state_message_for_profile};
use d2_tables::DataProfile;
use xplay_core::abi::{WARLOCK_CHANNEL, WARLOCK_MAX_PAYLOAD};
use xplay_core::maps::{Classic, Table};
use xplay_core::translate::{ModChannel, Output, ServerMessage, Translator};
use xplay_world::rules::{Rule, client_rule, server_rule};
use xplay_world::{Tables, World};

use super::{JOIN, NoItems, OWN};

const STAT_LEVEL: u16 = 12;
const MODIFIER_SKILL: u16 = 350;
const SHORT_PARAM: u16 = 355;
const CHANGE_CLASS: u16 = 142;
const NO_ROW: u16 = 0xFFFF;
const SUMMIT: u16 = 137;
const HIRED: u8 = 7;
const KINDS: &[u8] = &[0, 1, 2, 3, 4, 5];
const SKILLS_OF_A_MESSAGE: usize = 168;

/// How a number of the realm is read: a stand-in is good for what is only shown.
#[derive(Clone, Copy, PartialEq, Eq)]
pub enum How {
    Shown,
    Same,
    /// [`want`] has more to say about it.
    Special,
}

/// Every place of a server message that holds a row of a table: id, offset, bytes.
pub const PLACES: &[(u8, usize, usize, Table, How)] = &[
    (0x11, 6, 2, Table::Overlay, How::Shown),
    (0x1D, 1, 2, Table::ItemStatCost, How::Special),
    (0x1E, 1, 2, Table::ItemStatCost, How::Special),
    (0x1F, 1, 2, Table::ItemStatCost, How::Special),
    (0x20, 5, 2, Table::ItemStatCost, How::Special),
    (0x21, 7, 2, Table::Skills, How::Same),
    (0x22, 7, 2, Table::Skills, How::Same),
    (0x23, 7, 2, Table::Skills, How::Special),
    (0x3F, 6, 2, Table::Skills, How::Special),
    (0x4C, 6, 2, Table::Skills, How::Shown),
    (0x4D, 6, 4, Table::Skills, How::Shown),
    (0x51, 6, 2, Table::Objects, How::Special),
    (0x59, 5, 1, Table::CharStats, How::Shown),
    (0x5A, 3, 4, Table::MonStats, How::Special),
    (0x5A, 3, 4, Table::Objects, How::Special),
    (0x5B, 7, 1, Table::CharStats, How::Shown),
    (0x5D, 4, 2, Table::Sounds, How::Special),
    (0x73, 5, 2, Table::Missiles, How::Shown),
    (0x7A, 2, 1, Table::PetType, How::Special),
    (0x7A, 3, 2, Table::MonStats, How::Special),
    (0x7B, 2, 2, Table::Skills, How::Special),
    (0x81, 1, 1, Table::PetType, How::Shown),
    (0x81, 2, 2, Table::MonStats, How::Shown),
    (0x94, 6, 2, Table::Skills, How::Special),
    (0x98, 5, 2, Table::MonStats, How::Special),
    (0x99, 6, 2, Table::Skills, How::Shown),
    (0x9A, 6, 4, Table::Skills, How::Shown),
    (0x9E, 1, 1, Table::ItemStatCost, How::Special),
    (0x9F, 1, 1, Table::ItemStatCost, How::Special),
    (0xA0, 1, 1, Table::ItemStatCost, How::Special),
    (0xA1, 1, 1, Table::ItemStatCost, How::Special),
    (0xA2, 1, 1, Table::ItemStatCost, How::Special),
    (0xA3, 2, 2, Table::Skills, How::Same),
    (0xA4, 1, 2, Table::MonStats, How::Shown),
    (0xA5, 6, 2, Table::Skills, How::Same),
];

/// Bytes that the engine takes only some values of. Those of an id without a line here may be anything.
const BYTES: &[(u8, usize, &[u8])] = &[
    (0x01, 1, &[0, 1, 2]),
    (0x03, 1, &[0, 1, 2, 3, 4]),
    (0x03, 6, &[1, 40, 75, 103, 109, 136]),
    (0x03, 7, &[0]),
    (0x07, 5, &[1, 2, 100, 136]),
    (0x08, 5, &[1, 2, 100, 136]),
    (0x09, 1, &[5]),
    (0x09, 7, &[1, 99]),
    (0x0A, 1, &[1, 2, 3, 4, 5]),
    (0x0B, 1, &[0]),
    (0x0C, 1, &[0, 1]),
    (0x0C, 6, &[1, 6, 7, 8]),
    (0x0D, 1, &[0, 1]),
    (0x0D, 6, &[1, 6, 7, 8]),
    (0x0E, 1, &[0, 1]),
    (0x0E, 6, &[1, 6, 7, 8]),
    (0x0E, 7, KINDS),
    (0x0F, 1, &[0, 1]),
    (0x0F, 6, &[1, 6, 7, 8]),
    (0x10, 1, &[0, 1]),
    (0x10, 6, &[1, 6, 7, 8]),
    (0x10, 7, KINDS),
    (0x11, 1, &[0, 1, 2, 3, 4]),
    (0x15, 1, &[0, 1]),
    (0x15, 6, &[1, 99]),
    (0x15, 8, &[1, 99]),
    (0x21, 1, &[0, 1]),
    (0x22, 1, &[0, 1]),
    (0x23, 1, &[0, 1]),
    (0x26, 3, KINDS),
    (0x26, 8, &[0, 1, 18]),
    (0x27, 1, &[1, 2]),
    (0x27, 6, &[0, 1, 2, 7]),
    (0x28, 1, &[1, 6]),
    (0x2C, 1, &[0, 1, 2, 4]),
    (0x3F, 1, &[0, 5, 9]),
    (0x42, 1, &[0, 1, 4]),
    (0x47, 1, &[0, 1]),
    (0x48, 1, &[0, 1]),
    (0x4C, 1, &[0, 1]),
    (0x4C, 9, KINDS),
    (0x4D, 1, &[0, 1, 2]),
    (0x51, 1, &[2]),
    (0x51, 8, &[1, 99]),
    (0x51, 13, &[0, 1, 137]),
    (0x53, 1, &[0, 1, 5]),
    (0x53, 2, &[0]),
    (0x53, 3, &[0]),
    (0x53, 4, &[0]),
    (0x53, 8, &[0, 0x7F]),
    (0x57, 8, &[0, 1, 43]),
    (0x57, 9, &[0, 1, 43]),
    (0x57, 10, &[0, 1, 43]),
    (0x58, 5, &[0, 1, 4, 5, 6, 7]),
    (0x59, 22, &[1, 99]),
    (0x5A, 1, &[0, 2, 6, 6, 6, 7, 18]),
    (0x5A, 2, &[0, 1, 18]),
    (0x5A, 7, &[0, 1, 2]),
    (0x5D, 1, &[1, 0x21]),
    (0x5D, 2, &[1, 0x10]),
    (0x5D, 3, &[0, 1, 14]),
    (0x60, 2, &[0, 40, 137]),
    (0x61, 1, &[0, 1, 7]),
    (0x67, 5, &[0, 1, 8, 29]),
    (0x67, 12, &[0, 1, 2, 16]),
    (0x68, 5, &[0, 1, 8, 29]),
    (0x68, 10, KINDS),
    (0x68, 17, &[0, 1, 2, 16]),
    (0x69, 5, &[0, 1, 8, 29]),
    (0x6A, 5, &[0, 1, 8, 29]),
    (0x6A, 6, KINDS),
    (0x6B, 5, &[0, 1, 8, 29]),
    (0x6C, 5, &[0, 1, 8, 29]),
    (0x6C, 6, KINDS),
    (0x73, 25, KINDS),
    (0x76, 1, &[0, 1, 4]),
    (0x7A, 1, &[0, 1]),
    (0x7B, 1, &[0, 7, 15]),
    (0x7C, 1, &[0, 4]),
    (0x7D, 1, &[0, 4]),
    (0x89, 1, &[0, 19]),
    (0x8A, 1, &[1]),
    (0x8E, 1, &[0, 1]),
    (0x92, 1, &[0, 1]),
    (0x99, 1, &[0, 1]),
    (0x99, 9, KINDS),
    (0x9A, 1, &[0, 1]),
    (0xA3, 1, &[0, 1, 2, 3]),
    (0xA3, 6, &[0, 1]),
    (0xA3, 11, KINDS),
    (0xA5, 1, &[0, 1]),
    (0xAB, 1, &[0, 1]),
];

/// Choices made from bytes; zeros after the last one.
pub struct Dice<'a>(pub &'a [u8]);

impl Dice<'_> {
    pub fn byte(&mut self) -> u8 {
        self.0.split_off_first().copied().unwrap_or(0)
    }
    pub fn word(&mut self) -> u32 {
        u32::from_le_bytes([(); 4].map(|()| self.byte()))
    }
    pub fn below(&mut self, end: usize) -> usize {
        usize::from(u16::from_le_bytes([self.byte(), self.byte()])) % end.max(1)
    }
    pub fn of<T: Copy>(&mut self, all: &[T]) -> T {
        all[self.below(all.len())]
    }
    /// Bytes without a meaning of their own, all from one choice.
    fn noise(&mut self, count: usize) -> Vec<u8> {
        let mut state = self.word();
        let next = |_| {
            state = state.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
            (state >> 24) as u8
        };
        (0..count).map(next).collect()
    }
}

pub fn number(p: &[u8], at: usize, bytes: usize) -> u32 {
    p[at..at + bytes].iter().rev().fold(0, |all, &b| all << 8 | u32::from(b))
}

pub fn put(p: &mut [u8], at: usize, bytes: usize, value: u32) {
    p[at..at + bytes].copy_from_slice(&value.to_le_bytes()[..bytes]);
}

fn with(p: &[u8], at: usize, bytes: usize, value: u32) -> Vec<u8> {
    let mut p = p.to_vec();
    put(&mut p, at, bytes, value);
    p
}

fn row(t: &Tables, how: How, table: Table, native: u32) -> Option<u32> {
    match t.maps().to_classic(table, native) {
        Classic::Same(row) => Some(row.into()),
        Classic::StandIn(row) if how != How::Same => Some(row.into()),
        _ => None,
    }
}

/// The table that a stat's parameter names a row of, and how many bits of something else are below it.
pub fn about(t: &Tables, classic: u16) -> Option<(Table, u32)> {
    match (t.engine().stats[usize::from(classic)].encode, classic) {
        (1, _) | (_, 151) => Some((Table::Skills, 0)),
        (2 | 3, _) => Some((Table::Skills, 6)),
        (_, 98) => Some((Table::States, 0)),
        (_, 155) => Some((Table::MonStats, 0)),
        (_, 83) => Some((Table::CharStats, 0)),
        (_, 188) => Some((Table::CharStats, 3)),
        (_, 342..=348) => Some((Table::ItemTypes, 0)),
        _ => None,
    }
}

fn moved(t: &Tables, native: u16, old: u32) -> Option<(u16, u32)> {
    let stat = row(t, How::Same, Table::ItemStatCost, native.into())? as u16;
    let param = match about(t, stat) {
        Some((_, 3)) if old & 7 > 2 => return None,
        Some((table, low)) => row(t, How::Same, table, old >> low)? << low | old & ((1 << low) - 1),
        None => old,
    };
    // Both engines keep 16 bits of it.
    (param.max(old) <= 0xFFFF).then_some((stat, param))
}

fn cut(value: i32, w: SendWidth) -> i32 {
    let spare = 32 - u32::from(w.bits);
    if w.signed { value << spare >> spare } else { ((value as u32) << spare >> spare) as i32 }
}

/// A stat of a list as it has to arrive.
fn sent(t: &Tables, state: Option<u16>, s: StateStat) -> Option<StateStat> {
    let (stat, param) = moved(t, s.stat, s.param)?;
    let value = match (stat, state) {
        (MODIFIER_SKILL, _) => row(t, How::Same, Table::Skills, s.value as u32)? as i32,
        (SHORT_PARAM, Some(CHANGE_CLASS)) => row(t, How::Shown, Table::MonStats, s.value as u32)? as i32,
        _ => s.value,
    };
    let w = t.engine().stats[usize::from(stat)].send;
    let fits = w.bits > 0 && cut(value, w) == value && u64::from(param) < 1 << w.param_bits;
    fits.then_some(StateStat { stat, param, value })
}

fn list(t: &Tables, state: Option<u16>, stats: &[StateStat], left: &mut u64) -> Vec<StateStat> {
    let new: Vec<_> = stats.iter().filter_map(|&s| sent(t, state, s)).collect();
    *left += (stats.len() - new.len()) as u64;
    new
}

fn classic_width(t: &Tables) -> impl Fn(u16) -> Option<SendWidth> {
    |stat| t.engine().stats.get(usize::from(stat)).map(|row| row.send)
}

/// What the messages so far say about the game, as far as it decides what comes out for the next one.
#[derive(Default)]
struct Known {
    own: Option<u32>,
    connected: bool,
    /// A menu of a person was opened, so a quest's text has a place.
    talk: bool,
    players: HashMap<u32, u8>,
    /// 1.14d objects; `None` for one that was left out.
    objects: HashMap<u32, Option<u16>>,
    /// Portals to the area that only D2R has.
    closed: HashSet<u32>,
    /// Owner and hireling.
    hired: HashMap<u32, u32>,
    own_hired_dead: bool,
    asked: bool,
}

impl Known {
    fn left_out(&self, object: u32) -> bool {
        self.objects.get(&object) == Some(&None)
    }

    fn highest_level(&self, t: &Tables, player: Option<u32>) -> i64 {
        let class = player
            .and_then(|player| self.players.get(&player))
            .and_then(|&class| row(t, How::Shown, Table::CharStats, class.into()));
        t.engine().max_levels[class.unwrap_or(0) as usize].into()
    }

    fn may_revive(&self) -> bool {
        self.own_hired_dead && !self.asked && self.own.is_none_or(|own| !self.hired.contains_key(&own))
    }

    fn hire(&mut self, owner: u32, hireling: u32) {
        self.hired.insert(owner, hireling);
        self.own_hired_dead &= self.own != Some(owner);
    }

    /// After `p` of the server, that came out in some form or not.
    fn learn(&mut self, t: &Tables, p: &[u8], came_out: bool) {
        match p[0] {
            0x0A if p[1] == 2 => {
                self.objects.remove(&number(p, 2, 4));
                self.closed.remove(&number(p, 2, 4));
            }
            0x0B if p[1] == 0 => self.own = self.own.or(Some(number(p, 2, 4))),
            0x27 => match p[1] {
                1 => self.talk |= p[6] < 8 && !(p[6] == 1 && p[8] == 3),
                2 => {}
                _ => self.talk = false,
            },
            0x2A => self.asked = false,
            0x51 if p[1] == 2 && number(p, 2, 4) != u32::MAX => {
                let guid = number(p, 2, 4);
                let class = row(t, How::Shown, Table::Objects, number(p, 6, 2)).map(|class| class as u16);
                let there = |class: u16| has_mode(t, class.into(), p[12]) && number(p, 8, 4) != 0;
                if class.is_none_or(there) {
                    self.objects.insert(guid, class);
                    self.closed.remove(&guid);
                    if matches!(class, Some(0x3B | 0x3C)) && u16::from(p[13]) == SUMMIT {
                        self.closed.insert(guid);
                    }
                }
            }
            0x59 if came_out => _ = self.players.insert(number(p, 1, 4), p[5]),
            0x5B if came_out => _ = self.players.insert(number(p, 3, 4), p[7]),
            0x5C => {
                self.players.remove(&number(p, 1, 4));
                self.hired.remove(&number(p, 1, 4));
            }
            0x60 if !self.left_out(number(p, 3, 4)) => {
                if u16::from(p[2]) == SUMMIT {
                    self.closed.insert(number(p, 3, 4));
                } else if !matches!(self.objects.get(&number(p, 3, 4)), Some(Some(class)) if !matches!(class, 0x3B | 0x3C)) {
                    self.closed.remove(&number(p, 3, 4));
                }
            }
            0x7A if p[1] == 0 => self.hired.retain(|_, hireling| *hireling != number(p, 9, 4)),
            0x7A if p[2] == HIRED => self.hire(number(p, 5, 4), number(p, 9, 4)),
            0x81 if p[1] == HIRED => self.hire(number(p, 4, 4), number(p, 8, 4)),
            0x9B => {
                self.asked = false;
                self.own_hired_dead = number(p, 1, 2) != u32::from(NO_ROW);
                if let Some(own) = self.own.filter(|_| self.own_hired_dead) {
                    self.hired.remove(&own);
                }
            }
            0xAF => self.connected = true,
            0xB0 => *self = Self { connected: self.connected, ..Self::default() },
            _ => {}
        }
    }
}

fn has_mode(t: &Tables, object: u32, mode: u8) -> bool {
    mode < 8 && t.engine().objects[object as usize] >> mode & 1 == 1
}

/// What comes out, and how much is counted.
type Want = (Vec<Vec<u8>>, u64);

fn want(t: &Tables, known: &Known, p: &[u8]) -> Want {
    let id = p[0];
    let nothing = || (vec![], 1);
    let whole = |new: Vec<u8>| (vec![new], 0);
    let part = |new: Vec<u8>| (vec![new], 1);
    let shown = |table, native| row(t, How::Shown, table, native);
    let same = |table, native| row(t, How::Same, table, native);
    let level = |new: Vec<u8>, stat: u32, player: Option<u32>, value: i64| {
        let fits = stat != u32::from(STAT_LEVEL) || (0..=known.highest_level(t, player)).contains(&value);
        if fits { whole(new) } else { nothing() }
    };
    if matches!(server_rule(id), Rule::Drop | Rule::Refuse) {
        return nothing();
    }
    match id {
        0x0A if p[1] == 0 && known.own == Some(number(p, 2, 4)) => nothing(),
        0x0A | 0x0E if p[1] == 2 && known.left_out(number(p, 2, 4)) => nothing(),
        0x0B if known.own.is_some() => nothing(),
        0x1D..=0x20 => {
            let at = if id == 0x20 { 5 } else { 1 };
            let Some(stat) = same(Table::ItemStatCost, number(p, at, 2)).filter(|&stat| stat < 255) else { return nothing() };
            let new = [&p[..at], &[stat as u8], &p[at + 2..]].concat();
            let (player, value) =
                (if id == 0x20 { Some(number(p, 1, 4)) } else { known.own }, number(p, at + 2, p.len() - at - 2));
            level(new, stat, player, if p.len() - at == 6 { i64::from(value as i32) } else { value.into() })
        }
        0x9E..=0xA2 => match same(Table::ItemStatCost, p[1].into()) {
            Some(stat) if stat == u32::from(p[1]) => {
                let value = number(p, 6, p.len() - 6);
                level(p.to_vec(), stat, None, if id == 0xA0 { i64::from(value as i32) } else { value.into() })
            }
            _ => nothing(),
        },
        0x23 => match t.maps().to_classic(Table::Skills, number(p, 7, 2)) {
            Classic::Same(skill) => whole(with(p, 7, 2, skill.into())),
            Classic::Unknown => nothing(),
            _ => part(with(&with(p, 7, 2, 0), 9, 4, u32::MAX)),
        },
        0x28 if p[1] == 1 && !(known.talk && known.own.is_some()) => part([&[id, 6, 0, 0, 0, 0, 0], &p[7..]].concat()),
        0x3F if number(p, 6, 2) == u32::from(NO_ROW) => whole(p.to_vec()),
        0x3F => match shown(Table::Skills, number(p, 6, 2)) {
            Some(skill) => whole(with(p, 6, 2, skill)),
            // The engine only asks whether it is 0xFFFF.
            None => whole(with(p, 6, 2, 0)),
        },
        // A shrine: that is the player's number, not a skill.
        0x4D if p[1] == 2 => whole(p.to_vec()),
        0x4C | 0x4D | 0x99 | 0x9A => {
            let bytes = if matches!(id, 0x4D | 0x9A) { 4 } else { 2 };
            let Some(skill) = shown(Table::Skills, number(p, 6, bytes)) else { return nothing() };
            let row = t.engine().skills[skill as usize];
            let animates = p[1] == 0 && (row.starts || matches!(id, 0x4C | 0x4D));
            if animates && row.anim >= 20 { nothing() } else { whole(with(p, 6, bytes, skill)) }
        }
        0x51 => {
            let Some(object) = shown(Table::Objects, number(p, 6, 2)).filter(|_| p[1] == 2) else { return nothing() };
            if !has_mode(t, object, p[12]) {
                return nothing();
            }
            let new = with(p, 6, 2, object);
            whole(if matches!(object, 0x3B | 0x3C) && p[13] == SUMMIT as u8 { with(&new, 13, 1, 0) } else { new })
        }
        0x5A if p[1] > 0x12 => nothing(),
        0x5A if p[1] == 6 && matches!(p[7], 1 | 2) => {
            let (table, killer) = (if p[7] == 1 { Table::MonStats } else { Table::Objects }, number(p, 3, 4));
            match shown(table, killer) {
                Some(killer) => whole(with(p, 3, 4, killer)),
                None if p[7] == 1 && killer == u32::MAX => whole(p.to_vec()),
                None => part([&p[..3], &[0; 5], &p[8..24], &[0; 16]].concat()),
            }
        }
        0x5D if p[1] == 0x21 && p[2] == 0x10 => match shown(Table::Sounds, number(p, 4, 2)) {
            Some(sound) => whole(with(p, 4, 2, sound)),
            None => nothing(),
        },
        0x60 if u16::from(p[2]) == SUMMIT || known.left_out(number(p, 3, 4)) => nothing(),
        0x60 if matches!(known.objects.get(&number(p, 3, 4)), Some(Some(class)) if !matches!(class, 0x3B | 0x3C)) => nothing(),
        0x82 if known.left_out(number(p, 21, 4)) || known.left_out(number(p, 25, 4)) => nothing(),
        0x7A => match (shown(Table::PetType, p[2].into()), shown(Table::MonStats, number(p, 3, 2))) {
            (Some(kind), Some(monster)) => whole(with(&with(p, 2, 1, kind), 3, 2, monster)),
            _ if p[1] == 0 => whole(with(p, 2, 3, 0)),
            _ => nothing(),
        },
        0x7B => {
            let (skill, hand) = (number(p, 2, 2) & 0xFFF, number(p, 2, 2) & 0xF000);
            match same(Table::Skills, skill) {
                _ if skill == 0xFFF => whole(p.to_vec()),
                Some(skill) => whole(with(p, 2, 2, hand | skill)),
                None => part(with(p, 2, 2, hand | 0xFFF)),
            }
        }
        0x7F if number(p, 8, 2) == u32::from(SUMMIT) => whole(with(p, 8, 2, 120)),
        0x94 => {
            let old = p[6..].as_chunks::<3>().0;
            let new: Vec<_> =
                old.iter().filter_map(|one| Some(with(one, 0, 2, same(Table::Skills, number(one, 0, 2))?))).collect();
            let messages: Vec<_> = new
                .chunks(SKILLS_OF_A_MESSAGE)
                .map(|part| [&[id, part.len() as u8], &p[2..6], &part.concat()].concat())
                .collect();
            (messages, (old.len() - new.len()) as u64 + u64::from(new.is_empty()))
        }
        0x98 if number(p, 5, 2) == u32::from(NO_ROW) => whole(p.to_vec()),
        0x98 => shown(Table::MonStats, number(p, 5, 2)).map_or_else(nothing, |monster| whole(with(p, 5, 2, monster))),
        0xAF if known.connected => nothing(),
        0xAF => whole(vec![0xAF, 0]),
        0xE1 | 0xE2 if t.maps().classic_rows(Table::States) <= 255 => nothing(),
        _ => {
            let mut new = p.to_vec();
            for &(_, at, bytes, table, how) in PLACES.iter().filter(|place| place.0 == id && place.4 != How::Special) {
                let Some(row) = row(t, how, table, number(p, at, bytes)) else { return nothing() };
                put(&mut new, at, bytes, row);
            }
            let charge = id == 0xA3 && t.engine().skills[number(&new, 2, 2) as usize].charges && !matches!(p[1], 1..=3);
            if charge { nothing() } else { whole(new) }
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Outcome {
    Same,
    /// It came out whole, with other numbers or another length.
    Moved,
    /// Something of it was left out, or all.
    Left,
}

/// Compares what came out for a message, with `skipped` parts counted. `valid`: the engine's own checks have nothing
/// against it, so what has a 1.14d form has to arrive. Of any other message everything may be left out too.
fn judge(t: &Tables, known: &Known, p: &[u8], out: &[Vec<u8>], skipped: u64, valid: bool) -> Outcome {
    let refused = !valid && out.is_empty() && skipped > 0;
    match p[0] {
        0x9C | 0x9D => return Outcome::Same,
        _ if refused => return Outcome::Left,
        0xA7..=0xAA | 0xEC => states(t, p, out, skipped),
        0xAC => monster(t, p, out, skipped, valid),
        0x3E => item_stat(t, p, out, skipped),
        _ => {
            let want = want(t, known, p);
            assert_eq!((out.to_vec(), skipped), want, "{p:02X?}");
        }
    }
    match skipped {
        0 if out == [p] => Outcome::Same,
        0 => Outcome::Moved,
        _ => Outcome::Left,
    }
}

fn states(t: &Tables, p: &[u8], out: &[Vec<u8>], skipped: u64) {
    let (native, _) = decode_state_message_for_profile(p, DataProfile::D2r34Extended, |stat| t.native_width(stat)).unwrap();
    let mut left = 0;
    let (unit_type, unit_id) = native.unit();
    let state = |native: u16| {
        let state = row(t, How::Same, Table::States, native.into())?;
        (unit_type != 4 || t.engine().item_states[state as usize]).then_some(state as u16)
    };
    let mut want = match &native {
        _ if unit_type > 1 && (unit_type != 4 || p[0] == 0xAA) => None,
        StateMessage::On { state: s, .. } => state(*s).map(|state| StateMessage::On { unit_type, unit_id, state }),
        StateMessage::Off { state: s, .. } => state(*s).map(|state| StateMessage::Off { unit_type, unit_id, state }),
        StateMessage::Set { state: s, stats, .. } => state(*s).map(|state| match list(t, Some(state), stats, &mut left) {
            stats if stats.is_empty() => StateMessage::On { unit_type, unit_id, state },
            stats => StateMessage::Set { unit_type, unit_id, state, stats },
        }),
        StateMessage::All { states: old, .. } => {
            let mut states = Vec::new();
            for (s, stats) in old {
                let Some(state) = state(*s) else {
                    left += 1;
                    continue;
                };
                let stats = stats.as_ref().map(|stats| list(t, Some(state), stats, &mut left)).filter(|stats| !stats.is_empty());
                states.push((state, stats));
            }
            Some(StateMessage::All { unit_type, unit_id, states })
        }
    };
    if want.is_none() {
        left += 1;
    }
    while let Some(one) = &mut want
        && one.to_server_message_for_profile(DataProfile::Legacy114d, classic_width(t)).is_err()
    {
        left += 1;
        match one {
            StateMessage::Set { stats, .. } if !stats.is_empty() => _ = stats.pop(),
            _ => want = None,
        }
    }
    let got: Vec<_> =
        out.iter().map(|m| decode_state_message_for_profile(m, DataProfile::Legacy114d, classic_width(t)).unwrap()).collect();
    let want: Vec<_> = want.into_iter().map(|one| (one, out.first().map_or(0, Vec::len))).collect();
    assert_eq!(got, want, "{native:?}");
    assert_eq!(skipped, left, "counted for {native:?}");
}

pub struct Realm<'a>(pub &'a Tables);

impl AssignTables for Realm<'_> {
    fn comp_info(&self, class: MonsterClassId, component: usize) -> Option<u32> {
        Some(self.0.native_look(class.0)?[component].into())
    }
    fn stat_send_bits(&self, stat: u16) -> Option<(u8, u8)> {
        self.0.native_width(stat).filter(|w| w.bits > 0).map(|w| (w.param_bits, w.bits))
    }
}

struct Engine<'a>(&'a Tables);

impl Engine<'_> {
    fn look(&self, monster: u16) -> Option<&[u8; 16]> {
        self.0.engine().looks.get(usize::from(self.0.engine().monsters[usize::from(monster)]))
    }
}

impl AssignTables for Engine<'_> {
    fn comp_info(&self, class: MonsterClassId, component: usize) -> Option<u32> {
        Some(self.look(class.0)?[component].into())
    }
    fn stat_send_bits(&self, stat: u16) -> Option<(u8, u8)> {
        classic_width(self.0)(stat).filter(|w| w.bits > 0).map(|w| (w.param_bits, w.bits))
    }
}

fn monster(t: &Tables, p: &[u8], out: &[Vec<u8>], skipped: u64, valid: bool) {
    let class = number(p, 5, 2);
    let Some(monster) = row(t, How::Shown, Table::MonStats, class) else {
        assert!(out.is_empty() && skipped == 1, "{p:02X?} came out as {out:02X?}, {skipped} counted");
        return;
    };
    let [new] = out else { panic!("{p:02X?} came out as {out:02X?}, {skipped} counted") };
    let head = with(&with(&p[..13], 5, 2, monster), 12, 1, new.len() as u32);
    assert_eq!(new[..13], head, "{p:02X?}");
    let got = decode_assign_bits(MonsterClassId(monster as u16), &new[13..], Some(&Engine(t)));
    assert_eq!(got.stop, AssignStop::Complete, "{new:02X?} for {p:02X?}");
    assert!(got.padding_bits < 8, "{new:02X?} for {p:02X?}");

    let native = decode_assign_bits(MonsterClassId(class as u16), &p[13..], Some(&Realm(t)));
    let zeros = native.padding_bits < 9 && u16::from(p[p.len() - 1]) >> (8 - native.padding_bits) == 0;
    let odd = native.stop != AssignStop::Complete || !zeros;
    if odd {
        assert!(!valid && skipped > 0, "{p:02X?} is not a message of the realm: {native:?}");
        return;
    }
    let mut left = 0;
    let engine = Engine(t);
    let look = engine.look(monster as u16);
    let components = native.components.and_then(|old| {
        let Some(look) = look else {
            left += 1;
            return None;
        };
        Some(std::array::from_fn(|part| {
            let kept = old[part] == 0 || old[part] < look[part];
            left += u64::from(!kept);
            if kept { old[part] } else { 0 }
        }))
    });
    let unique = native.unique.map(|mut unique| {
        let old = unique.superunique_id;
        unique.superunique_id =
            old.and_then(|id| row(t, How::Same, Table::SuperUniques, id.0.into())).map(|id| SuperUniqueId(id as u16));
        if old.is_some() && unique.superunique_id.is_none() {
            (unique.superunique, unique.unique) = (false, true);
            left += 1;
        }
        let modifiers = unique.umods.len();
        unique.umods.retain(|&modifier| modifier < 44);
        left += (modifiers - unique.umods.len()) as u64;
        unique
    });
    let old: Vec<_> = native
        .stats
        .iter()
        .map(|s| StateStat { stat: s.stat, param: s.param, value: cut(s.value as i32, t.native_width(s.stat).unwrap()) })
        .collect();
    let stats = list(t, None, &old, &mut left);
    let bits = |value: i32, stat| (value as u32) << (32 - u32::from(t.engine().stats[usize::from(stat)].send.bits));
    let got_stats: Vec<_> = got.stats.iter().map(|s| (s.stat, s.param, bits(s.value as i32, s.stat))).collect();
    let want_stats: Vec<_> = stats.iter().map(|s| (s.stat, s.param, bits(s.value, s.stat))).collect();
    assert_eq!(
        (got.mode, got.components, got.unique, got.stored_owner, got_stats),
        (native.mode, components, unique, native.stored_owner, want_stats),
        "monster {class}: {old:?}"
    );
    assert_eq!(skipped, left, "counted for {p:02X?}");
}

fn item_stat(t: &Tables, p: &[u8], out: &[Vec<u8>], skipped: u64) {
    let native = parse_item_stat_for_profile(p, DataProfile::D2r34Extended).unwrap();
    let Some((stat, layer)) = moved(t, native.stat, native.layer.into()) else {
        assert!(out.is_empty() && skipped == 1, "{native:?} came out as {out:02X?}, {skipped} counted");
        return;
    };
    let [new] = out else { panic!("{native:?} came out as {out:02X?}, {skipped} counted") };
    let got = parse_item_stat_for_profile(new, DataProfile::Legacy114d).unwrap();
    assert_eq!((got.item, got.stat, got.value, got.layer), (native.item, stat, native.value, layer as u16));
    // Whether it is worn, the bit after the number of the unit.
    let worn = |p: &[u8]| {
        let at = [9, 18, 9, 34][usize::from(p[2] & 3)];
        p[2 + at / 8] >> (at % 8) & 1
    };
    assert_eq!(worn(p), worn(new), "{p:02X?} came out as {new:02X?}");
    assert_eq!(skipped, 0, "{native:?}");
}

/// A server message of the right length for its id with these bytes in it. Ids without a length get some.
pub fn shape(id: u8, payload: &[u8]) -> Vec<u8> {
    let width = SERVER_WIDTHS.get(usize::from(id)).copied().unwrap_or(0);
    let fill = |length: usize| {
        let mut p = vec![id];
        p.extend(payload.iter().copied().chain(std::iter::repeat(0)).take(length - 1));
        p
    };
    let sized = |mut p: Vec<u8>, at, bytes| {
        let length = p.len() as u32;
        put(&mut p, at, bytes, length);
        p
    };
    let first = usize::from(payload.first().copied().unwrap_or(0));
    let most = payload.len().min(64);
    match id {
        0x1D => fill(4),
        0x1E => fill(5),
        0x1F => fill(7),
        0x20 => fill(11),
        0x16 => {
            let count = 1 + first % 15;
            with(&sized(fill(4 + 9 * count), 1, 2), 3, 1, count as u32)
        }
        0x26 => {
            let text = |from: usize, to: usize| payload[from..to].iter().copied().filter(|&b| b != 0).chain([0]);
            fill(10).into_iter().chain(text(0, most / 2)).chain(text(most / 2, most)).collect()
        }
        0x3E => sized(fill(2 + most), 1, 1),
        0x5B => sized(fill(36 + most), 1, 2),
        0x94 => with(&fill(6 + 3 * (first % 24)), 1, 1, first as u32 % 24),
        0xA6 => sized(fill(4 + most), 2, 2),
        0xA8 | 0xAA => sized(fill(7 + payload.len().min(128)), 6, 1),
        0xAC => sized(fill(13 + payload.len().min(128)), 12, 1),
        0xAE => with(&fill(3 + most), 1, 2, most as u32),
        0xAF => with(&fill(if first == 0 { 2 } else { 1 + first.min(64) }), 1, 1, first.min(64) as u32),
        0xB3 => with(&fill(8 + most), 1, 1, 1 + most as u32),
        0xE1 => {
            let count = first % 5;
            let mut p = with(&fill(6 + 10 * count), 5, 1, count as u32);
            for i in 0..count {
                p[15 + 10 * i] &= 1;
            }
            p
        }
        0xE2 => fill(15),
        _ if width > 0 => fill(width as usize),
        _ => fill(1 + most.min(32)),
    }
}

/// Any choice of the realm, as a message that the engine takes. Unmapped rows are among them.
pub fn valid(t: &Tables, id: u8, dice: &mut Dice<'_>) -> Vec<u8> {
    match id {
        0xA7..=0xAA => return valid_state(t, id, dice),
        0xAC => {
            let class = dice.below(t.maps().native_rows(Table::MonStats)) as u16;
            return assign(t, class, &valid_monster(t, class, dice));
        }
        0x3E => {
            let stat = dice.below(t.maps().native_rows(Table::ItemStatCost)) as u16;
            let param = param(t, stat, dice) as u16;
            let (item, value) = (dice.word() >> dice.of(&[0, 8, 16, 24]), dice.word() >> dice.of(&[0, 8, 16, 24]));
            let worn = dice.byte() & 1 == 1;
            return encode_item_stat_for_profile(ItemGuid(item), worn, stat, value, param, DataProfile::D2r34Extended).unwrap();
        }
        0xE1 => {
            let count = dice.below(5);
            let minions = (0..count)
                .map(|_| WarlockMinion {
                    unit_id: dice.word(),
                    class_id: dice.below(t.maps().native_rows(Table::MonStats)) as u16,
                    skill_id: dice.below(t.maps().native_rows(Table::Skills)) as u16,
                    skill_level: dice.byte(),
                    bound: dice.byte() & 1 == 1,
                })
                .collect();
            return D2rEvent::WarlockState(WarlockState { owner_id: dice.word(), minions }).encode().unwrap();
        }
        0xE2 => {
            let skill_id = dice.of(&[379, 380, 381, 382]);
            let serial = dice.word().max(1);
            let target_id = if dice.byte() & 1 == 1 { u32::MAX } else { dice.word() };
            return D2rEvent::WarlockSkillSuccess { owner_id: dice.word(), skill_id, serial, target_id }.encode().unwrap();
        }
        _ => {}
    }
    let filler = dice.noise(110);
    let mut p = shape(id, &filler);
    match id {
        0x16 => (0..usize::from(p[3])).for_each(|unit| p[4 + 9 * unit] &= 1),
        0x52 => p[1..].iter_mut().for_each(|quest| *quest %= 15),
        0x59 => p[21] = 0,
        0x5A => (p[23], p[39]) = (0, 0),
        0x5B => {
            p.truncate(34);
            p[23] = 0;
            for most in [3, 27] {
                p.extend(std::iter::repeat_n(b'G', dice.below(most + 1)).chain([0]));
            }
            let size = p.len() as u32;
            put(&mut p, 1, 2, size);
        }
        0x63 => put(&mut p, 5, 2, dice.of(&[0, 0x101, 0x102])),
        0x7F if dice.byte() & 1 == 1 => put(&mut p, 8, 2, SUMMIT.into()),
        _ => {}
    }
    for &(_, at, values) in BYTES.iter().filter(|line| line.0 == id) {
        p[at] = dice.of(values);
    }
    for (n, &(_, at, bytes, table, _)) in PLACES.iter().enumerate().filter(|(_, place)| place.0 == id) {
        let row = dice.below(t.maps().native_rows(table)) as u32;
        if at + bytes <= p.len() {
            put_row(t, &mut p, n, row);
        }
    }
    p
}

/// Puts a row of the realm into a place of [`PLACES`], and next to it what the engine wants with it.
pub fn put_row(t: &Tables, p: &mut [u8], place: usize, row: u32) {
    let (id, at, bytes, table, _) = PLACES[place];
    match (id, table) {
        (0x7B, _) => return put(p, at, bytes, number(p, at, bytes) & 0xF000 | row & 0xFFF),
        (0x5A, table) if p[1] != 6 || p[7] != 1 + u8::from(table == Table::Objects) => return,
        (0x5D, _) if p[1] != 0x21 || p[2] != 0x10 => return,
        (0x51, _) => {
            let modes = t.maps().to_classic(table, row).row().map_or(1, |row| t.engine().objects[usize::from(row)]);
            p[12] = modes.trailing_zeros().min(7) as u8;
        }
        _ => {}
    }
    put(p, at, bytes, row);
}

/// The next stat from this one on that the realm sends in lists.
pub fn sendable(t: &Tables, from: u16) -> u16 {
    let rows = t.maps().native_rows(Table::ItemStatCost) as u16;
    (from..rows).chain(0..from).find(|&stat| t.native_width(stat).is_some_and(|w| w.bits > 0)).unwrap()
}

fn param(t: &Tables, stat: u16, dice: &mut Dice<'_>) -> u32 {
    match row(t, How::Same, Table::ItemStatCost, stat.into()).and_then(|stat| about(t, stat as u16)) {
        Some((table, low)) => (dice.below(t.maps().native_rows(table)) as u32) << low | dice.word() & ((1 << low) - 1),
        None => dice.word() & 0xFFFF,
    }
}

/// The least and the most that a width holds, and what is next to them and to 0.
pub fn edges(w: SendWidth) -> Vec<i32> {
    let half = 1i32 << (w.bits - 1);
    [0, 1, -1, i32::MAX, i32::MIN, half, half.wrapping_sub(1)].map(|value| cut(value, w)).to_vec()
}

pub fn valid_stat(t: &Tables, state: Option<u16>, stat: u16, dice: &mut Dice<'_>) -> StateStat {
    let w = t.native_width(stat).unwrap();
    let state = state.and_then(|state| row(t, How::Same, Table::States, state.into()));
    let value = match (row(t, How::Same, Table::ItemStatCost, stat.into()), state) {
        (Some(350), _) => dice.below(t.maps().native_rows(Table::Skills)) as i32,
        (Some(355), Some(142)) => dice.below(t.maps().native_rows(Table::MonStats)) as i32,
        _ if dice.byte() & 1 == 1 => dice.of(&edges(w)),
        _ => dice.word() as i32,
    };
    let param = param(t, stat, dice) & ((1u64 << w.param_bits) - 1) as u32;
    StateStat { stat, param, value: cut(value, w) }
}

fn valid_stats(t: &Tables, state: Option<u16>, dice: &mut Dice<'_>) -> Vec<StateStat> {
    let rows = t.maps().native_rows(Table::ItemStatCost);
    let count = dice.below(5);
    (0..count)
        .map(|_| {
            let stat = sendable(t, dice.below(rows) as u16);
            valid_stat(t, state, stat, dice)
        })
        .collect()
}

/// The realm's bytes of a state message; as an 0xEC message if one byte can't hold the state.
pub fn realm_states(t: &Tables, message: &StateMessage) -> Option<Vec<u8>> {
    message.encode_for_profile(DataProfile::D2r34Extended, |stat| t.native_width(stat)).ok()
}

fn valid_state(t: &Tables, id: u8, dice: &mut Dice<'_>) -> Vec<u8> {
    let rows = t.maps().native_rows(Table::States);
    let unit_id = dice.word();
    let change_class = t.native(Table::States, CHANGE_CLASS.into()).unwrap();
    let any_state = |dice: &mut Dice<'_>, end| if dice.byte() < 32 { change_class } else { dice.below(end) as u16 };
    if id == 0xAA {
        let count = dice.below(6);
        let mut states: Vec<_> = (0..count)
            .map(|_| {
                let state = any_state(dice, 255);
                (state, (dice.byte() & 3 != 0).then(|| valid_stats(t, Some(state), dice)))
            })
            .collect();
        loop {
            let message = StateMessage::All { unit_type: dice.of(&[0, 1]), unit_id, states: states.clone() };
            match realm_states(t, &message) {
                Some(p) => return p,
                None => _ = states.pop(),
            }
        }
    }
    let unit_type = dice.of(&[0, 1, 4]);
    let state = any_state(dice, rows);
    let message = match id {
        0xA7 => StateMessage::On { unit_type, unit_id, state },
        0xA8 => StateMessage::Set { unit_type, unit_id, state, stats: valid_stats(t, Some(state), dice) },
        _ => StateMessage::Off { unit_type, unit_id, state },
    };
    realm_states(t, &message).unwrap()
}

pub fn plain_monster() -> AssignBits {
    AssignBits {
        mode: 1,
        components: None,
        unique: None,
        stored_owner: None,
        stats: Vec::new(),
        padding_bits: 1,
        stop: AssignStop::Complete,
    }
}

pub fn realm_stat(s: StateStat) -> SentStat {
    SentStat { stat: s.stat, param: s.param, value: s.value as u32 }
}

fn valid_monster(t: &Tables, class: u16, dice: &mut Dice<'_>) -> AssignBits {
    let look = t.native_look(class).unwrap();
    let flags = dice.byte();
    let flag = |bit: u8| flags >> bit & 1 == 1;
    let unique = flag(1).then(|| {
        let superunique = flag(2);
        let modifiers = dice.below(10);
        UniqueInfo {
            champion: flag(3),
            unique: flag(4),
            superunique,
            minion: flag(5),
            ghostly: flag(6),
            superunique_id: superunique.then(|| SuperUniqueId(dice.below(t.maps().native_rows(Table::SuperUniques)) as u16)),
            umods: (0..modifiers).map(|_| 1 + dice.byte() % 50).collect(),
            name_seed: dice.below(65536) as u16,
            hireling_owner: flag(7).then(|| ServerUnitId(dice.word())),
        }
    });
    let mut stats = valid_stats(t, None, dice);
    // Its list has 9 bits for the number of a stat.
    stats.retain(|s| s.stat < 511);
    AssignBits {
        mode: dice.byte() & 15,
        components: flag(0).then(|| std::array::from_fn(|part| dice.below(look[part].into()) as u8)),
        unique,
        stored_owner: (dice.byte() & 1 == 1).then(|| dice.word() >> 1),
        padding_bits: stats.is_empty().into(),
        stats: stats.into_iter().map(realm_stat).collect(),
        stop: AssignStop::Complete,
    }
}

pub fn assign(t: &Tables, class: u16, bits: &AssignBits) -> Vec<u8> {
    let bits = encode_assign_bits(MonsterClassId(class), bits, Some(&Realm(t))).unwrap();
    let [low, high] = class.to_le_bytes();
    [&[0xAC, 7, 0, 0, 0, low, high, 9, 0, 9, 0, 128, 13 + bits.len() as u8], &bits[..]].concat()
}

/// What has to reach the server for a message of the engine; `None` if nothing may.
fn want_server(t: &Tables, known: &Known, p: &[u8]) -> Option<Vec<u8>> {
    let native = |table, row| t.maps().to_native(table, row).map(u32::from);
    match (p[0], client_rule(p[0])) {
        (_, Rule::Drop | Rule::Refuse | Rule::Stop) => None,
        (0x13, _) if number(p, 1, 4) == 2 && known.closed.contains(&number(p, 5, 4)) => None,
        (0x14 | 0x15, _) => {
            let mut texts = p[3..].split(|&b| b == 0);
            let (text, target) = (texts.next()?, texts.next()?);
            // The server takes no command from a text that is not UTF-8; one that plainly is the command is kept back too.
            let start = std::str::from_utf8(text).map_or(text.trim_ascii_start(), |text| text.trim_start().as_bytes());
            let command = p[0] == 0x15 && target.is_empty() && start.to_ascii_lowercase().starts_with(b"/players");
            let fits = |text: &[u8]| text.len() <= 255 && !text.contains(&0xFF);
            (!command && fits(text) && fits(target)).then(|| p.to_vec())
        }
        (0x18, _) => matches!(number(p, 13, 4), 0 | 2..=4).then(|| p.to_vec()),
        (0x32, _) => matches!(number(p, 9, 2), 0 | 2).then(|| p.to_vec()),
        (0x49, _) => (number(p, 5, 4) != u32::from(SUMMIT)).then(|| p.to_vec()),
        (0x4F, _) => matches!(number(p, 1, 2), 2..=4 | 7 | 8 | 0x12..=0x14 | 0x17 | 0x18).then(|| p.to_vec()),
        (0x62, _) => known.may_revive().then(|| p.to_vec()),
        (0x3B | 0x3C, _) => Some(with(p, 1, 2, native(Table::Skills, number(p, 1, 2))?)),
        (0x4D, _) => Some(with(p, 1, 2, native(Table::MonStats, number(p, 1, 2))?)),
        (0x51, _) if number(p, 1, 2) & 0x7FFF == 0x7FFF => Some(p.to_vec()),
        (0x51, _) => Some(with(p, 1, 2, native(Table::Skills, number(p, 1, 2) & 0x7FFF)? | number(p, 1, 2) & 0x8000)),
        (0x68, _) => {
            let (token, game) = (JOIN.token.to_le_bytes(), JOIN.game_id.to_le_bytes());
            let version = [14, 0, 0, 0, 0x50, 0xCC, 0x5F, 0xED, 0xB6, 0x19, 0xA5, 0x91];
            Some([&[0x68], &token[..], &game, &[JOIN.class_id], &version, &[p[20]], &JOIN.name].concat())
        }
        (0x6D, _) => Some(with(p, 9, 4, 0)),
        _ => Some(p.to_vec()),
    }
}

/// A message of the engine of the right length for its id with these bytes in it.
pub fn shape_client(id: u8, payload: &[u8]) -> Vec<u8> {
    let width = CLIENT_WIDTHS.get(usize::from(id)).copied().unwrap_or(0);
    let byte = |n: usize| payload.get(n).copied().unwrap_or(0);
    match id {
        0x14 | 0x15 => {
            let text = payload.iter().skip(1).take(40).copied().filter(|&b| b != 0);
            [id, byte(0), 0].into_iter().chain(text).chain([0, 0, 0]).collect()
        }
        _ if width > 0 => (0..width as usize).map(|n| if n == 0 { id } else { byte(n - 1) }).collect(),
        _ => [id].into_iter().chain(payload.iter().copied().take(32)).collect(),
    }
}

/// One that the engine sends, or would send if the player were up to something.
pub fn valid_client(t: &Tables, id: u8, dice: &mut Dice<'_>) -> Vec<u8> {
    let filler = dice.noise(40);
    let mut p = shape_client(id, &filler);
    match id {
        0x14 | 0x15 => {
            let texts: [&[u8]; 5] =
                [b"hello\0\0\0", b"hello\0Friend\0\0", b"/Players 8\0\0\0", b" /players 8\0Friend\0\0", b"\xFFc1\0\0\0"];
            p = [&p[..3], dice.of(&texts)].concat();
        }
        0x18 => put(&mut p, 13, 4, dice.of(&[0, 1, 2, 3, 4, 5, 6, u32::MAX])),
        0x32 => put(&mut p, 9, 2, dice.of(&[0, 1, 2, 3])),
        0x49 => put(&mut p, 5, 4, dice.of(&[1, 40, 136, 137])),
        0x4F => put(&mut p, 1, 2, dice.of(&[0, 1, 2, 3, 4, 7, 8, 0x12, 0x13, 0x14, 0x17, 0x18, 0x100, 0x107, 0x1234])),
        0x3B | 0x3C => put(&mut p, 1, 2, dice.below(t.maps().classic_rows(Table::Skills)) as u32),
        0x51 => put(&mut p, 1, 2, dice.below(t.maps().classic_rows(Table::Skills)) as u32 | dice.of(&[0, 0x8000])),
        0x4D => put(&mut p, 1, 2, dice.below(t.maps().classic_rows(Table::MonStats)) as u32),
        _ => {}
    }
    p
}

/// A game that looks at everything it hands out.
pub struct Judge {
    pub tables: Arc<Tables>,
    pub world: World<NoItems>,
    known: Known,
    /// How often each server message came out as [`Outcome`] says.
    pub seen: Vec<[u64; 3]>,
}

impl Judge {
    pub fn new(tables: Arc<Tables>) -> Self {
        let world = World::new(tables.clone(), NoItems { silent: true, ..NoItems::default() }, JOIN);
        let mut judge = Self { tables, world, known: Known::default(), seen: vec![[0; 3]; 256] };
        judge.server(&[&[0x0B, 0], &OWN.to_le_bytes()[..]].concat(), true);
        judge
    }

    /// Whether the player still is in the game: 0xB0 ends it.
    pub fn playing(&self) -> bool {
        self.seen[0xB0] == [0; 3]
    }

    fn count(&self) -> u64 {
        self.world.skipped().iter().map(|s| s.count).sum()
    }

    /// `p` as it is on the wire, a wide state message as 0xEC. Gives back what the engine gets.
    pub fn server(&mut self, p: &[u8], valid: bool) -> Vec<Vec<u8>> {
        let before = self.count();
        let message = match p {
            [0xEC, 0xFF, 0xFF, low, high, payload @ ..] if payload.len() == usize::from(u16::from_le_bytes([*low, *high])) => {
                ServerMessage::Mod { channel: ModChannel::WideStates, payload }
            }
            _ => ServerMessage::Packet(p),
        };
        let mut out = Output::default();
        if let Err(fault) = self.world.server_message(message, &mut out) {
            assert!(!valid, "{fault:?} for {p:02X?}");
            return Vec::new();
        }
        assert!(out.to_server.iter().next().is_none(), "{p:02X?} was answered");
        let new: Vec<_> = out.to_engine.iter().map(<[u8]>::to_vec).collect();
        new.iter().for_each(|one| engine_takes(one));
        let outcome = judge(&self.tables, &self.known, p, &new, self.count() - before, valid);
        self.known.learn(&self.tables, p, !new.is_empty());
        self.seen[usize::from(p[0])][outcome as usize] += 1;
        new
    }

    /// The same for a message of the engine. Gives back what the server gets.
    pub fn engine(&mut self, p: &[u8], valid: bool) -> Vec<Vec<u8>> {
        let before = self.count();
        let mut out = Output::default();
        self.world.engine_message(p, &mut out).unwrap();
        let got: Vec<_> = out.to_server.iter().map(<[u8]>::to_vec).collect();
        let counted = self.count() - before;
        if got.is_empty() && counted == 1 && !valid && out.to_engine.iter().next().is_none() {
            return got;
        }
        let want = want_server(&self.tables, &self.known, p);
        // The closed portal says why nothing happens.
        let notice = p[0] == 0x13 && want.is_none();
        assert_eq!(out.to_engine.iter().count(), usize::from(notice), "{p:02X?}");
        out.to_engine.iter().for_each(engine_takes);
        assert_eq!((&got, counted), (&Vec::from_iter(want.clone()), u64::from(want.is_none())), "{p:02X?}");
        got.iter().for_each(|one| assert_eq!(c2s_frame_len(one), FrameLen::Complete(one.len()), "{one:02X?}"));
        self.known.talk &= p[0] != 0x30;
        self.known.asked |= p[0] == 0x62 && !got.is_empty();
        got
    }
}

/// The 1.14d stream has to know the length and the id.
pub fn engine_takes(p: &[u8]) {
    if let [0xEC, lo, hi, len_lo, len_hi, ..] = *p
        && u16::from_le_bytes([lo, hi]) == WARLOCK_CHANNEL
    {
        let size = usize::from(u16::from_le_bytes([len_lo, len_hi]));
        assert!((1..=WARLOCK_MAX_PAYLOAD).contains(&size) && p.len() == 5 + size, "{p:02X?}");
        return;
    }
    assert_eq!(s2c_frame_len(p), FrameLen::Complete(p.len()), "{p:02X?}");
    assert!(p.len() <= 512, "{p:02X?}");
    assert!(p[0] < 0xB5 && matches!(server_rule(p[0]), Rule::Pass | Rule::Convert(_)), "{p:02X?}");
}

/// Every row of the realm in every place that names one, and of the engine in its own messages.
pub fn every_row(judge: &mut Judge) {
    let t = judge.tables.clone();
    let none = [0; 200];
    for (place, &(id, at, bytes, table, _)) in PLACES.iter().enumerate() {
        let mut p = valid(&t, id, &mut Dice(&none));
        match (id, table) {
            (0x5A, table) => (p[1], p[7]) = (6, 1 + u8::from(table == Table::Objects)),
            (0x5D, _) => (p[1], p[2]) = (0x21, 0x10),
            (0x7A, _) => p[1] = 1,
            (0x94, _) => p = vec![0x94, 1, 1, 0, 0, 0, 0, 0, 5],
            _ => {}
        }
        for row in 0..t.maps().native_rows(table).min(1 << (8 * bytes.min(2))) as u32 {
            put_row(&t, &mut p, place, row);
            assert!(id == 0x7B || number(&p, at, bytes) == row, "0x{id:02X} has no row {row}");
            judge.server(&p, true);
            match id {
                // As a portal it would lead to an area that only D2R has.
                0x51 => _ = judge.server(&with(&p, 13, 1, SUMMIT.into()), true),
                // The pet goes.
                0x7A => _ = judge.server(&with(&p, 1, 1, 0), true),
                _ => {}
            }
        }
    }
    // Numbers that stand for no row at all.
    for (id, at, bytes) in [(0x3F, 6, 2), (0x5A, 3, 4), (0x7B, 2, 2), (0x98, 5, 2)] {
        let mut p = with(&valid(&t, id, &mut Dice(&none)), at, bytes, u32::MAX);
        if id == 0x5A {
            (p[1], p[7]) = (6, 1);
        }
        assert_eq!(judge.server(&p, true), [p]);
    }
    assert_eq!(judge.server(&[0x3F, 0xFF, 1, 0, 0, 0, 0xFF, 0xFF], true).len(), 1);
    let many: Vec<u8> = (0..200u8).flat_map(|skill| [skill, 0, 1]).collect();
    assert_eq!(judge.server(&[&[0x94, 200, 1, 0, 0, 0], &many[..]].concat(), true).len(), 2);
    for state in 0..t.maps().native_rows(Table::States) as u16 {
        for unit_type in [0, 1, 4] {
            let stats = vec![StateStat { stat: sendable(&t, 0), param: 0, value: 0 }];
            let messages = [
                StateMessage::On { unit_type, unit_id: 7, state },
                StateMessage::Off { unit_type, unit_id: 7, state },
                StateMessage::Set { unit_type, unit_id: 7, state, stats: stats.clone() },
                StateMessage::All {
                    unit_type: unit_type & 1,
                    unit_id: 7,
                    states: vec![(0, None), (state, Some(stats)), (1, None)],
                },
            ];
            // 0xAA has one byte for a state.
            for message in &messages[..if state < 255 { 4 } else { 3 }] {
                judge.server(&realm_states(&t, message).unwrap(), true);
            }
        }
    }
    for (id, table) in [(0x3B, Table::Skills), (0x3C, Table::Skills), (0x51, Table::Skills), (0x4D, Table::MonStats)] {
        for row in 0..t.maps().classic_rows(table) as u32 {
            judge.engine(&with(&shape_client(id, &[]), 1, 2, row), true);
        }
        // Past the end; for a hotkey it is an empty one.
        judge.engine(&with(&shape_client(id, &[]), 1, 2, 0x7FFF), true);
    }
}

/// Every stat with the edges of its width, and with every row that its parameter or value can name.
pub fn every_stat(judge: &mut Judge) {
    let t = judge.tables.clone();
    let stats: Vec<u16> =
        (0..t.maps().native_rows(Table::ItemStatCost) as u16).filter(|&stat| sendable(&t, stat) == stat).collect();
    let change_class = t.native(Table::States, CHANGE_CLASS.into()).unwrap();
    let mut send = |state: u16, list: Vec<StateStat>| {
        let all =
            StateMessage::All { unit_type: 0, unit_id: 7, states: vec![(state, Some(list.clone())), (1, Some(list.clone()))] };
        judge.server(&realm_states(&t, &all).unwrap(), true);
        // The list of a monster has 9 bits for a stat and at most 16 of them.
        let stats: Vec<_> = list.iter().filter(|s| s.stat < 511).copied().map(realm_stat).collect();
        judge.server(&assign(&t, 0, &AssignBits { padding_bits: stats.is_empty().into(), stats, ..plain_monster() }), true);
        judge.server(&realm_states(&t, &StateMessage::Set { unit_type: 0, unit_id: 7, state, stats: list }).unwrap(), true);
    };
    for stat in &stats {
        let w = t.native_width(*stat).unwrap();
        let of = |value: i32, param: u32| StateStat {
            stat: *stat,
            param: param & ((1u64 << w.param_bits) - 1) as u32,
            value: cut(value, w),
        };
        // Among others, so that the first, the middle and the last of a list are seen.
        let near = |stat: &u16| StateStat { stat: *stat, param: 0, value: 0 };
        for value in edges(w) {
            send(0, vec![near(&stats[0]), of(value, 0), near(&stats[1])]);
            send(0, vec![of(value, u32::MAX), of(value, 0)]);
        }
        let classic = row(&t, How::Same, Table::ItemStatCost, (*stat).into());
        if let Some((table, low)) = classic.and_then(|stat| about(&t, stat as u16)).filter(|_| w.param_bits > 0) {
            for row in 0..t.maps().native_rows(table) as u32 {
                for below in [0, (1 << low) - 1] {
                    send(0, vec![of(0, row << low | below)]);
                }
            }
        }
        let named = match classic {
            Some(350) => Table::Skills,
            Some(355) => Table::MonStats,
            _ => continue,
        };
        for row in 0..t.maps().native_rows(named) as i32 {
            send(change_class, vec![of(row, 0)]);
        }
    }
    for stat in 0..t.maps().native_rows(Table::ItemStatCost) as u16 {
        for value in [0, 1, 0xFF, 0x100, 0xFFFF, 0x10000, u32::MAX] {
            for worn in [false, true] {
                let p = encode_item_stat_for_profile(ItemGuid(value ^ 5), worn, stat, value, 0, DataProfile::D2r34Extended);
                judge.server(&p.unwrap(), true);
            }
        }
        let classic = row(&t, How::Same, Table::ItemStatCost, stat.into());
        if let Some((table, low)) = classic.and_then(|stat| about(&t, stat as u16)) {
            for param in (0..t.maps().native_rows(table) as u32).flat_map(|row| [row << low, row << low | ((1 << low) - 1)]) {
                if let Ok(param) = u16::try_from(param) {
                    let p = encode_item_stat_for_profile(ItemGuid(5), false, stat, 1, param, DataProfile::D2r34Extended);
                    judge.server(&p.unwrap(), true);
                }
            }
        }
    }
}

/// Every monster with every choice of its parts, and every boss with a name.
pub fn every_monster(judge: &mut Judge) {
    let t = judge.tables.clone();
    for class in 0..t.maps().native_rows(Table::MonStats) as u16 {
        let look = *t.native_look(class).unwrap();
        for choice in 0..look.into_iter().max().unwrap().max(1) {
            let components = Some(look.map(|choices| choice.min(choices.saturating_sub(1))));
            judge.server(&assign(&t, class, &AssignBits { components, ..plain_monster() }), true);
        }
    }
    for name in 0..t.maps().native_rows(Table::SuperUniques) as u16 {
        let unique = UniqueInfo {
            superunique: true,
            superunique_id: Some(SuperUniqueId(name)),
            umods: vec![5, 43, 44],
            ..UniqueInfo::default()
        };
        judge.server(&assign(&t, 0, &AssignBits { unique: Some(unique), ..plain_monster() }), true);
    }
}
