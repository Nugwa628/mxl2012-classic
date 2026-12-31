//! The last look at a message for the engine. The engine ends the game on some values (contracts/PACKETS.md, "Wrong-Value
//! Behavior"; Source/D2Client/Game/HostMessages.cpp has its checks), and an id without a length stalls its stream without
//! a word. What can be known without the engine's own world is looked at here, so nothing of it leaves the library.
// SPDX-License-Identifier: AGPL-3.0-or-later

use d2_gs::d2gs_messages::{FrameLen, s2c_frame_len};
use xplay_core::abi::WARLOCK_MAX_PAYLOAD;
use xplay_core::maps::Table;

use crate::tables::Tables;
use crate::units::{ITEM, MISSILE, MONSTER, OBJECT, PLAYER, Units, WARP};
use crate::wire;

const UNIT_TYPES: u8 = 6;
const DIFFICULTIES: u8 = 3;
const ACTS: u8 = 5;
const LEVELS: usize = 137;
const CUTSCENES: u8 = 8;
const QUEST_EVENTS: u8 = 20;
const QUESTS: usize = 41;
const QUEST_STEPS: u8 = 15;
const PRESET_TEXTS: u8 = 8;
const TEXT_COLORS: u8 = 19;
const NO_NPC: u8 = 6;
const HOTKEYS: u8 = 16;
const MONSTER_MESSAGES: u8 = 30;
const MONSTER_MODIFIERS: u8 = 44;
const PATH_TYPES: u8 = 17;
const DURIELS_LEAP: u8 = 0x65;
const ENVIRONMENT_CYCLES: u32 = 6;
const OBJECT_MODES: u32 = 8;
const ITEM_MODES: u32 = 7;
const PLAYER_MODES: u8 = 20;
const MOST_ITEM_BYTES: usize = 252;
const GUILD_TAG_BYTES: usize = 3;
const GUILD_NAME_BYTES: usize = 27;
/// In the engine's own cursor file, which no mod table changes.
const USE_CURSORS: u8 = 10;
const STAT_LEVEL: u8 = 12;
const PORTAL_BLUE: u16 = 0x3B;
const PORTAL_RED: u16 = 0x3C;
const WIDE_STATE_MIN: usize = 255;
const WARLOCK_ROSTER_MAX: usize = 24;
const WARLOCK_ROSTER_HEAD: usize = 7;
const WARLOCK_ROSTER_ENTRY: usize = 10;

/// Why the engine must not get this 1.14d message.
pub(crate) fn wrong(p: &[u8], tables: &Tables, units: &Units) -> Option<&'static str> {
    if s2c_frame_len(p) != FrameLen::Complete(p.len()) {
        return Some("a wrong length for 1.14d");
    }
    let id = *p.first()?;
    if has_unit_type(id) {
        let kind = wire::u8_at(p, 1)?;
        if kind >= UNIT_TYPES || (kind == WARP && id != 0x0A) {
            return Some("scmd.unit_type");
        }
    }
    if let Some(why) = wrong_size(id, p) {
        return Some(why);
    }
    if units.own.is_none() && needs_own_player(id, p) {
        return Some("scmd.no_player");
    }
    match id {
        0x01 => (wire::u8_at(p, 1)? >= DIFFICULTIES).then_some("scmd.difficulty"),
        0x03 => (wire::u8_at(p, 1)? >= ACTS || usize::from(wire::u16_at(p, 6)?) >= LEVELS).then_some("scmd.act"),
        0x07 | 0x08 => {
            let area = usize::from(wire::u8_at(p, 5)?);
            (area == 0 || area >= LEVELS).then_some("scmd.level")
        }
        0x09 => {
            if wire::u8_at(p, 1)? != WARP {
                return Some("scmd.unit_type");
            }
            wrong_new_unit(wire::u32_at(p, 2)?, wire::u16_at(p, 7)?, wire::u16_at(p, 9)?, false)
        }
        0x0A => (wire::u8_at(p, 1)? == PLAYER && units.own == wire::u32_at(p, 2)).then_some("scmd.no_player"),
        0x0B => {
            if wire::u8_at(p, 1)? != PLAYER {
                Some("scmd.unit_type")
            } else if units.own.is_some() {
                Some("scmd.own_player")
            } else {
                None
            }
        }
        0x0C..=0x10 => wrong_unit_message(id, p, tables, units),
        0x15 => wrong_warp(p),
        0x16 => wrong_unit_positions(p),
        0x1D..=0x1F => {
            let value = match id {
                0x1D => i64::from(wire::u8_at(p, 2)?),
                0x1E => i64::from(wire::u16_at(p, 2)?),
                _ => i64::from(wire::u32_at(p, 2)? as i32),
            };
            wrong_level(tables, units, units.own, wire::u8_at(p, 1)?, value)
        }
        0x20 => wrong_level(tables, units, Some(wire::u32_at(p, 1)?), wire::u8_at(p, 5)?, i64::from(wire::u32_at(p, 6)? as i32)),
        0x21..=0x23 => (!is_skill(tables, wire::u16_at(p, 7)?)).then_some("scmd.skill"),
        0x26 => {
            if wire::u8_at(p, 3)? >= UNIT_TYPES {
                return Some("scmd.unit_type");
            }
            (matches!(wire::u8_at(p, 1)?, 1 | 4 | 7) && wire::u8_at(p, 8)? >= TEXT_COLORS).then_some("scmd.color")
        }
        0x27 => match wire::u8_at(p, 1)? {
            MONSTER => (wire::u8_at(p, 6)? >= PRESET_TEXTS).then_some("scmd.text"),
            OBJECT => None,
            _ => (!units.npc_text_ready).then_some("scmd.text"),
        },
        0x28 => match wire::u8_at(p, 1)? {
            NO_NPC => None,
            MONSTER => (!units.npc_text_ready).then_some("scmd.npc"),
            _ => Some("scmd.unit_type"),
        },
        0x2B | 0x40 | 0x6E..=0x72 | 0xA6 | 0xAE => Some("scmd.unused"),
        0x3F => {
            let picture = wire::u8_at(p, 1)?;
            let cleared = picture == u8::MAX && wire::u16_at(p, 6)? == u16::MAX;
            (!cleared && picture >= USE_CURSORS).then_some("scmd.picture")
        }
        0x4C => {
            let kind = wire::u8_at(p, 1)?;
            if !casts(tables, kind, wire::u16_at(p, 6)?) {
                return Some("scmd.skill");
            }
            if wire::u8_at(p, 9)? >= UNIT_TYPES {
                return Some("scmd.target_type");
            }
            (!moves(kind)).then_some("scmd.unit_type")
        }
        0x4D => {
            let kind = wire::u8_at(p, 1)?;
            if kind == OBJECT {
                return None;
            }
            let raw = wire::u32_at(p, 6)? as i32;
            let Ok(skill) = u16::try_from(raw) else {
                return Some("scmd.skill");
            };
            if !casts(tables, kind, skill) {
                return Some("scmd.skill");
            }
            (!moves(kind)).then_some("scmd.unit_type")
        }
        0x51 => {
            if wire::u8_at(p, 1)? != OBJECT {
                return Some("scmd.unit_type");
            }
            if !has_mode(tables, wire::u16_at(p, 6)?, u32::from(wire::u8_at(p, 0x0C)?)) {
                return Some("scmd.object");
            }
            wrong_new_unit(wire::u32_at(p, 2)?, wire::u16_at(p, 8)?, wire::u16_at(p, 0x0A)?, false)
        }
        0x52 => p.get(1..=QUESTS).is_none_or(|qs| qs.iter().any(|&q| q >= QUEST_STEPS)).then_some("scmd.quest"),
        0x53 => {
            let index = wire::u32_at(p, 1)?;
            let ticks = wire::u32_at(p, 5)? as i32;
            (index >= ENVIRONMENT_CYCLES || ticks < 0).then_some("scmd.environment")
        }
        0x57 => (wire::u8_at(p, 8)? >= MONSTER_MODIFIERS
            || wire::u8_at(p, 9)? >= MONSTER_MODIFIERS
            || wire::u8_at(p, 10)? >= MONSTER_MODIFIERS)
            .then_some("scmd.monster_mods"),
        0x58 => (!matches!(wire::u8_at(p, 5)?, 0 | 1 | 4 | 5 | 6 | 7)).then_some("scmd.cube"),
        0x59 => {
            if !wire::player_name_ends(p) {
                return Some("scmd.text");
            }
            let guid = wire::u32_at(p, 1)?;
            if units.own == Some(guid) {
                return Some("scmd.own_player");
            }
            if usize::from(wire::u8_at(p, 5)?) >= tables.engine().max_levels.len() {
                return Some("scmd.class");
            }
            wrong_new_unit(guid, wire::u16_at(p, 0x16)?, wire::u16_at(p, 0x18)?, true)
        }
        0x5A => {
            if !wire::event_names_end(p) {
                return Some("scmd.text");
            }
            let event_type = wire::u8_at(p, 1)?;
            if event_type == 6 && wire::u8_at(p, 7)? == OBJECT && wire::u32_at(p, 3)? >= tables.engine().objects.len() as u32 {
                return Some("scmd.object");
            }
            (wire::u8_at(p, 2)? >= TEXT_COLORS && event_type != 12 && event_type != 14 && event_type <= 18)
                .then_some("scmd.color")
        }
        0x5B => {
            if wire::u32_at(p, 3)? == u32::MAX {
                Some("scmd.guid")
            } else if usize::from(wire::u8_at(p, 7)?) >= tables.engine().max_levels.len() {
                Some("scmd.class")
            } else {
                None
            }
        }
        0x5C => (wire::u32_at(p, 1)? == u32::MAX).then_some("scmd.guid"),
        0x5D => {
            if wire::u8_at(p, 2)? == 0x10
                && wire::u8_at(p, 1)? == 0x21
                && usize::from(wire::u16_at(p, 4)?) >= tables.maps().classic_rows(Table::Sounds)
            {
                return Some("scmd.sound");
            }
            (wire::u8_at(p, 3)? >= QUEST_STEPS).then_some("scmd.quest")
        }
        0x60 => {
            let guid = wire::u32_at(p, 3)?;
            units.object(guid).filter(|&class| class != PORTAL_BLUE && class != PORTAL_RED).map(|_| "scmd.portal")
        }
        0x61 => (wire::u8_at(p, 1)? >= CUTSCENES).then_some("scmd.cutscene"),
        0x63 => (!matches!(wire::u16_at(p, 5)?, 0 | 0x101 | 0x102)).then_some("scmd.waypoint"),
        0x67..=0x6D => wrong_monster_message(id, p),
        0x73 => (wire::u8_at(p, 0x19)? >= UNIT_TYPES).then_some("scmd.missile"),
        0x7B => {
            let slot = wire::u8_at(p, 1)?;
            let skill = usize::from(wire::u16_at(p, 2)? & 0x0FFF);
            (slot >= HOTKEYS || skill == tables.engine().skills.len()).then_some("scmd.hotkey")
        }
        0x89 => (wire::u8_at(p, 1)? >= QUEST_EVENTS).then_some("scmd.quest"),
        0x8A => (wire::u8_at(p, 1)? != MONSTER).then_some("scmd.unit_type"),
        0x8E => (wire::u8_at(p, 1)? > 1).then_some("scmd.bodies"),
        0x93 => Some("scmd.skill_tab"),
        0x94 => {
            let count = usize::from(wire::u8_at(p, 1)?);
            for i in 0..count {
                if !is_skill(tables, wire::u16_at(p, 6 + 3 * i)?) {
                    return Some("scmd.skill");
                }
            }
            None
        }
        0x99 | 0x9A => {
            let kind = wire::u8_at(p, 1)?;
            let skill = wire::u16_at(p, 6)?;
            let Some(row) = tables.engine().skills.get(usize::from(skill)) else {
                return Some("scmd.skill");
            };
            if row.starts && !casts(tables, kind, skill) {
                return Some("scmd.skill");
            }
            if !moves(kind) {
                return Some("scmd.unit_type");
            }
            (id == 0x99 && wire::u8_at(p, 9)? >= UNIT_TYPES).then_some("scmd.target_type")
        }
        0x9C | 0x9D => wrong_item_message(id, p),
        0x9E..=0xA2 => {
            let value = match id {
                0x9E | 0xA1 => i64::from(wire::u8_at(p, 6)?),
                0xA0 => i64::from(wire::u32_at(p, 6)? as i32),
                _ => i64::from(wire::u16_at(p, 6)?),
            };
            wrong_level(tables, units, None, wire::u8_at(p, 1)?, value)
        }
        0xA3 => {
            let kind = wire::u8_at(p, 6)?;
            if kind >= UNIT_TYPES || wire::u8_at(p, 0x0B)? >= UNIT_TYPES {
                return Some("scmd.unit_type");
            }
            let skill = wire::u16_at(p, 2)?;
            if tables.engine().skills.get(usize::from(skill)).is_some_and(|row| row.charges)
                && !matches!(wire::u8_at(p, 1)?, 1..=3)
            {
                return Some("scmd.skill");
            }
            (!moves(kind)).then_some("scmd.unit_type")
        }
        0xA5 => (!moves(wire::u8_at(p, 1)?)).then_some("scmd.unit_type"),
        0xA7..=0xAA => wrong_state(id, p, tables),
        0xAC => {
            if usize::from(wire::u16_at(p, 5)?) >= tables.engine().monsters.len() {
                return Some("scmd.monster");
            }
            wrong_new_unit(wire::u32_at(p, 1)?, wire::u16_at(p, 7)?, wire::u16_at(p, 9)?, false)
        }
        _ => None,
    }
}

/// The engine ends the game on these before its own player is there.
fn needs_own_player(id: u8, p: &[u8]) -> bool {
    matches!(id, 0x19..=0x1F | 0x53 | 0x5F | 0x60 | 0x63 | 0x73 | 0x74 | 0x77 | 0x7E)
        || (id == 0x58 && wire::u8_at(p, 5) == Some(5))
}

fn has_unit_type(id: u8) -> bool {
    matches!(
        id,
        0x0A..=0x11
            | 0x15
            | 0x21
            | 0x27
            | 0x2C
            | 0x42
            | 0x47
            | 0x48
            | 0x4C
            | 0x4D
            | 0x76
            | 0x7C
            | 0x7D
            | 0x8A
            | 0x92
            | 0x99
            | 0x9A
            | 0xA5
            | 0xA7..=0xAB
    )
}

fn wrong_size(id: u8, p: &[u8]) -> Option<&'static str> {
    let good = match id {
        0x16 => {
            let total = usize::from(wire::u16_at(p, 1)?);
            let count = usize::from(wire::u8_at(p, 3)?);
            count > 0 && total >= 4 + 9 * count
        }
        0x3E => wire::u8_at(p, 1)? >= 7,
        0x5B => valid_0x5b_size(p),
        0x9C => {
            let len = usize::from(wire::u8_at(p, 2)?);
            len > 8 && len <= MOST_ITEM_BYTES
        }
        0x9D => {
            let len = usize::from(wire::u8_at(p, 2)?);
            len > 13 && len <= MOST_ITEM_BYTES
        }
        0xA8 => wire::u8_at(p, 6)? >= 10,
        0xAA => wire::u8_at(p, 6)? >= 8,
        0xAC => wire::u8_at(p, 12)? >= 14,
        _ => true,
    };
    (!good).then_some("scmd.size")
}

fn valid_0x5b_size(p: &[u8]) -> bool {
    let Some(total) = wire::u16_at(p, 1).map(usize::from) else {
        return false;
    };
    let Some(name) = p.get(8..24) else {
        return false;
    };
    let Some(texts) = p.get(0x22..total) else {
        return false;
    };
    let Some(tag_len) = texts.iter().position(|&b| b == 0) else {
        return false;
    };
    let Some(rest) = texts.get(tag_len + 1..) else {
        return false;
    };
    let Some(guild_len) = rest.iter().position(|&b| b == 0) else {
        return false;
    };
    tag_len <= GUILD_TAG_BYTES && guild_len <= GUILD_NAME_BYTES && name.contains(&0)
}

fn wrong_unit_message(id: u8, p: &[u8], tables: &Tables, units: &Units) -> Option<&'static str> {
    let kind = wire::u8_at(p, 1)?;
    let guid = wire::u32_at(p, 2)?;
    let message = wire::u8_at(p, 6)?;
    if matches!(id, 0x0F | 0x10) && !moves(kind) {
        return Some("scmd.unit_type");
    }
    match kind {
        PLAYER => {
            const KNOWN: u32 = 1 << 0
                | 1 << 1
                | 1 << 2
                | 1 << 6
                | 1 << 7
                | 1 << 8
                | 1 << 9
                | 1 << 0x12
                | 1 << 0x13
                | 1 << 0x14
                | 1 << 0x17
                | 1 << 0x18
                | 1 << 0x19;
            if message >= 32 || (KNOWN >> message) & 1 == 0 {
                return Some("scmd.message");
            }
        }
        MONSTER => {
            if message >= MONSTER_MESSAGES || message == 0x15 || message == 0x16 {
                return Some("scmd.message");
            }
        }
        OBJECT => {
            if message != 3 || id == 0x0C {
                return Some("scmd.message");
            }
            if let Some(class) = units.object(guid) {
                let mode = if id == 0x0E { wire::u32_at(p, 8)? } else { u32::from(wire::u16_at(p, 9)?) };
                if !has_mode(tables, class, mode) {
                    return Some("scmd.message");
                }
            }
        }
        ITEM if id != 0x0E || (message == 2 && wire::u32_at(p, 8)? >= ITEM_MODES) => {
            return Some("scmd.message");
        }
        _ => {}
    }
    let to_unit = matches!(message, 0 | 2 | 0x18) || kind == MONSTER;
    if to_unit && matches!(id, 0x0E | 0x10) && kind <= MONSTER && wire::u8_at(p, 7)? >= UNIT_TYPES {
        return Some("scmd.target_type");
    }
    None
}

fn wrong_monster_message(id: u8, p: &[u8]) -> Option<&'static str> {
    if id != 0x6D {
        let message = wire::u8_at(p, 5)?;
        if message >= MONSTER_MESSAGES || message == 0x15 || message == 0x16 {
            return Some("scmd.message");
        }
    }
    if matches!(id, 0x68 | 0x6A | 0x6C) {
        let target_at = if id == 0x68 { 0x0A } else { 6 };
        if wire::u8_at(p, target_at)? >= UNIT_TYPES {
            return Some("scmd.target_type");
        }
    }
    if matches!(id, 0x67 | 0x68) {
        let path = wire::u8_at(p, if id == 0x67 { 0x0C } else { 0x11 })?;
        if (path >= PATH_TYPES && path != DURIELS_LEAP) || matches!(path, 4 | 10 | 14) {
            return Some("scmd.path_type");
        }
    }
    None
}

fn wrong_warp(p: &[u8]) -> Option<&'static str> {
    if !moves(wire::u8_at(p, 1)?) {
        return Some("scmd.unit_type");
    }
    if wire::u16_at(p, 6)? == 0 || wire::u16_at(p, 8)? == 0 {
        return Some("scmd.place");
    }
    None
}

fn wrong_unit_positions(p: &[u8]) -> Option<&'static str> {
    let count = usize::from(wire::u8_at(p, 3)?);
    for i in 0..count {
        let kind = wire::u8_at(p, 4 + 9 * i)?;
        if kind >= UNIT_TYPES || !moves(kind) {
            return Some("scmd.unit_type");
        }
    }
    None
}

fn wrong_new_unit(guid: u32, x: u16, y: u16, may_be_nowhere: bool) -> Option<&'static str> {
    if guid == u32::MAX {
        return Some("scmd.guid");
    }
    if !may_be_nowhere && x == 0 && y == 0 {
        return Some("scmd.place");
    }
    None
}

fn wrong_item_message(id: u8, p: &[u8]) -> Option<&'static str> {
    let guid = wire::u32_at(p, 4)?;
    if guid == u32::MAX {
        return Some("scmd.units");
    }
    if id != 0x9D {
        return None;
    }
    let action = wire::u8_at(p, 1)?;
    let owner_type = wire::u8_at(p, 8)?;
    if owner_type != PLAYER && owner_type != MONSTER && (owner_type != ITEM || !matches!(action, 5 | 0x13)) {
        return Some("item.owner");
    }
    if action == 0x13 && owner_type == ITEM && wire::u32_at(p, 9)? == guid {
        return Some("item.owner");
    }
    None
}

fn wrong_state(id: u8, p: &[u8], tables: &Tables) -> Option<&'static str> {
    let kind = wire::u8_at(p, 1)?;
    let state = usize::from(wire::u8_at(p, if id == 0xA8 { 7 } else { 6 })?);
    if id == 0xA8 && state >= tables.engine().item_states.len() {
        return Some("scmd.state");
    }
    if kind == PLAYER || kind == MONSTER {
        return None;
    }
    if kind != ITEM || id == 0xAA {
        return Some("scmd.unit_type");
    }
    if let Some(&allowed) = tables.engine().item_states.get(state)
        && !allowed
    {
        return Some("scmd.state");
    }
    None
}

fn wrong_level(tables: &Tables, units: &Units, guid: Option<u32>, stat: u8, value: i64) -> Option<&'static str> {
    if stat != STAT_LEVEL {
        return None;
    }
    let class = guid
        .and_then(|g| units.player(g))
        .and_then(|native| tables.classic(Table::CharStats, native.into()))
        .map_or(0, usize::from);
    let max = tables.engine().max_levels.get(class).copied().unwrap_or(0);
    (value < 0 || value > i64::from(max)).then_some("scmd.level_stat")
}

fn is_skill(tables: &Tables, skill: u16) -> bool {
    usize::from(skill) < tables.engine().skills.len()
}

fn casts(tables: &Tables, kind: u8, skill: u16) -> bool {
    tables.engine().skills.get(usize::from(skill)).is_some_and(|row| kind != PLAYER || row.anim < PLAYER_MODES)
}

fn has_mode(tables: &Tables, class: u16, mode: u32) -> bool {
    mode < OBJECT_MODES && tables.engine().objects.get(usize::from(class)).is_some_and(|&mask| (mask >> mode) & 1 != 0)
}

const fn moves(kind: u8) -> bool {
    matches!(kind, PLAYER | MONSTER | MISSILE)
}

/// Why the engine must not get this local Warlock channel message (`payload` follows `op`).
pub(crate) fn wrong_mod(op: u8, payload: &[u8], tables: &Tables) -> Option<&'static str> {
    if payload.len() >= WARLOCK_MAX_PAYLOAD {
        return Some("scmd.size");
    }
    match op {
        0xA7..=0xA9 => {
            let ok_len = if op == 0xA8 { payload.len() >= 9 } else { payload.len() == 7 };
            if !ok_len {
                return Some("scmd.size");
            }
            let kind = wire::u8_at(payload, 0)?;
            let state = usize::from(wire::u16_at(payload, 5)?);
            if state < WIDE_STATE_MIN || state >= tables.engine().item_states.len() {
                return Some("scmd.state");
            }
            if kind == PLAYER || kind == MONSTER {
                return None;
            }
            if kind != ITEM {
                return Some("scmd.unit_type");
            }
            (tables.engine().item_states.get(state) != Some(&true)).then_some("scmd.state")
        }
        0xE1 => {
            if payload.len() < WARLOCK_ROSTER_HEAD {
                return Some("scmd.size");
            }
            let count = usize::from(wire::u8_at(payload, 4)?);
            let first = wire::u8_at(payload, 5)?;
            let last = wire::u8_at(payload, 6)?;
            if count > WARLOCK_ROSTER_MAX || payload.len() != WARLOCK_ROSTER_HEAD + WARLOCK_ROSTER_ENTRY * count {
                return Some("scmd.size");
            }
            if first > 1 || last > 1 {
                return Some("scmd.warlock");
            }
            for i in 0..count {
                let at = WARLOCK_ROSTER_HEAD + WARLOCK_ROSTER_ENTRY * i;
                if usize::from(wire::u16_at(payload, at + 4)?) >= tables.engine().monsters.len() {
                    return Some("scmd.monster");
                }
                if !is_skill(tables, wire::u16_at(payload, at + 6)?) {
                    return Some("scmd.skill");
                }
                if wire::u8_at(payload, at + 9)? > 1 {
                    return Some("scmd.warlock");
                }
            }
            None
        }
        0xE2 => {
            if payload.len() != 14 {
                return Some("scmd.size");
            }
            if !is_skill(tables, wire::u16_at(payload, 4)?) {
                return Some("scmd.skill");
            }
            (wire::u32_at(payload, 6)? == 0).then_some("scmd.warlock")
        }
        _ => Some("scmd.warlock"),
    }
}

#[cfg(test)]
mod tests {
    use std::sync::Arc;

    use d2_gs::unit_states::SendWidth;
    use xplay_core::maps::{MapBundle, Table};

    use super::*;
    use crate::tables::{EngineTables, SkillRow, StatRow};

    const NOT_FOR_PLAYERS: usize = 5;
    const NEVER_STARTS: usize = 6;
    const CHARGES: usize = 7;

    fn test_tables() -> Tables {
        let maps = Arc::new(MapBundle::median().unwrap());
        let rows = |table| maps.classic_rows(table);
        let mut engine = EngineTables {
            stats: (0..rows(Table::ItemStatCost))
                .map(|_| StatRow { send: SendWidth { bits: 8, param_bits: 0, signed: false }, encode: 0 })
                .collect(),
            monsters: vec![0; rows(Table::MonStats)],
            looks: vec![[0; 16]; rows(Table::MonStats2)],
            skills: vec![SkillRow { anim: 1, charges: false, starts: true }; rows(Table::Skills)],
            objects: vec![0xFF; rows(Table::Objects)],
            item_states: (0..rows(Table::States)).map(|n| n % 2 == 0).collect(),
            max_levels: vec![150; rows(Table::CharStats)],
        };
        engine.skills[NOT_FOR_PLAYERS].anim = PLAYER_MODES;
        engine.skills[NEVER_STARTS] = SkillRow { anim: PLAYER_MODES, charges: false, starts: false };
        engine.skills[CHARGES].charges = true;
        engine.max_levels[1] = 99;
        Tables::new(maps, engine).unwrap()
    }

    #[test]
    fn item_messages_over_252_bytes_and_bad_owners_are_rejected() {
        let tables = test_tables();
        let units = Units::default();

        let mut ok_9c = vec![0u8; 252];
        ok_9c[0] = 0x9C;
        ok_9c[2] = 252;
        ok_9c[4] = 1;
        assert_eq!(wrong(&ok_9c, &tables, &units), None);

        let mut big_9c = vec![0u8; 253];
        big_9c[0] = 0x9C;
        big_9c[2] = 253;
        big_9c[4] = 1;
        assert_eq!(wrong(&big_9c, &tables, &units), Some("scmd.size"));

        let mut ok_9d = vec![0u8; 252];
        ok_9d[0] = 0x9D;
        ok_9d[1] = 0x13;
        ok_9d[2] = 252;
        ok_9d[4] = 1;
        ok_9d[8] = ITEM;
        ok_9d[9] = 2;
        assert_eq!(wrong(&ok_9d, &tables, &units), None);

        let mut big_9d = vec![0u8; 253];
        big_9d[0] = 0x9D;
        big_9d[1] = 0x06;
        big_9d[2] = 253;
        big_9d[4] = 1;
        big_9d[8] = PLAYER;
        assert_eq!(wrong(&big_9d, &tables, &units), Some("scmd.size"));

        let mut self_socket = vec![0u8; 20];
        self_socket[0] = 0x9D;
        self_socket[1] = 0x13;
        self_socket[2] = 20;
        self_socket[4..8].copy_from_slice(&7u32.to_le_bytes());
        self_socket[8] = ITEM;
        self_socket[9..13].copy_from_slice(&7u32.to_le_bytes());
        assert_eq!(wrong(&self_socket, &tables, &units), Some("item.owner"));
    }

    #[test]
    fn state_monster_unused_and_short_sizes_are_rejected() {
        let tables = test_tables();
        let units = Units::default();

        // States on items: even states allowed, odd disallowed; 0xAA disallowed on items; 0xA8 state >= len disallowed.
        assert_eq!(wrong(&[0xA7, ITEM, 1, 0, 0, 0, 0], &tables, &units), None);
        assert_eq!(wrong(&[0xA7, ITEM, 1, 0, 0, 0, 1], &tables, &units), Some("scmd.state"));
        assert_eq!(wrong(&[0xAA, ITEM, 1, 0, 0, 0, 8, 0xFF], &tables, &units), Some("scmd.unit_type"));
        assert_eq!(wrong(&[0xA8, PLAYER, 1, 0, 0, 0, 10, 255, 0xFF, 1], &tables, &units), Some("scmd.state"));
        assert_eq!(wrong(&[0xA8, PLAYER, 1, 0, 0, 0, 9, 0, 0xFF], &tables, &units), Some("scmd.size"));

        // 0xAC monster class, guid, place, size.
        let mut ok_ac = vec![0u8; 14];
        ok_ac[0] = 0xAC;
        ok_ac[1] = 1;
        ok_ac[7] = 10;
        ok_ac[9] = 20;
        ok_ac[12] = 14;
        assert_eq!(wrong(&ok_ac, &tables, &units), None);
        let mut bad_ac_class = ok_ac.clone();
        bad_ac_class[5..7].copy_from_slice(&(tables.engine().monsters.len() as u16).to_le_bytes());
        assert_eq!(wrong(&bad_ac_class, &tables, &units), Some("scmd.monster"));
        let mut bad_ac_place = ok_ac.clone();
        bad_ac_place[7..11].fill(0);
        assert_eq!(wrong(&bad_ac_place, &tables, &units), Some("scmd.place"));

        // 0x3E < 7 bytes rejected.
        assert_eq!(wrong(&[0x3E, 6, 0, 0, 0, 0], &tables, &units), Some("scmd.size"));

        // 0x7B off-by-one skill == nTxtSkillsCount rejected, 0xFFF allowed.
        let count = tables.engine().skills.len() as u16;
        let [lo, hi] = count.to_le_bytes();
        assert_eq!(wrong(&[0x7B, 0, lo, hi, 0, 0, 0, 0], &tables, &units), Some("scmd.hotkey"));
        assert_eq!(wrong(&[0x7B, 0, 0xFF, 0x0F, 0, 0, 0, 0], &tables, &units), None);

        // Unused / forbidden opcodes (including F7: 0x2B, 0xA6, 0xAE).
        assert!(wrong(&[0x2B; 16], &tables, &units).is_some());
        assert_eq!(wrong(&[0x40; 13], &tables, &units), Some("scmd.unused"));
        assert_eq!(wrong(&[0x6E], &tables, &units), Some("scmd.unused"));
        assert_eq!(wrong(&[0x93; 8], &tables, &units), Some("scmd.skill_tab"));
        assert_eq!(wrong(&[0xA6, 0, 6, 0, 0, 0], &tables, &units), Some("scmd.unused"));
        assert_eq!(wrong(&[0xAE, 0, 0], &tables, &units), Some("scmd.unused"));
    }

    /// Zeros with `fields` put in, as long as the engine takes the message to be.
    fn message(fields: &[(usize, &[u8])]) -> Vec<u8> {
        let mut p = vec![0; 512];
        for (at, bytes) in fields {
            p[*at..at + bytes.len()].copy_from_slice(bytes);
        }
        let FrameLen::Complete(length) = s2c_frame_len(&p) else { panic!("no length for {fields:02X?}") };
        p.truncate(length);
        p
    }

    /// Most of these never come this far, for the translation lets none of them out. So each check is asked itself: with
    /// a message that is right, and with the same one after one change.
    #[test]
    fn each_check_stops_its_own_wrong_value_and_nothing_else() {
        const GUID: u32 = 7;
        let tables = test_tables();
        let engine = tables.engine();
        let mut units = Units::default();
        (units.own, units.npc_text_ready) = (Some(GUID), true);
        assert!(units.add_player(GUID, 1));
        let two = |row: usize| (row as u16).to_le_bytes();
        let skills = two(engine.skills.len());
        let [last_skill, picky, never] = [engine.skills.len() - 1, NOT_FOR_PLAYERS, NEVER_STARTS].map(two);
        let (objects, classes) = (two(engine.objects.len()), engine.max_levels.len() as u8);
        let sounds = tables.maps().classic_rows(Table::Sounds);
        let none = [0xFF; 4];

        type Fields<'a> = &'a [(usize, &'a [u8])];
        let cases: &[(Fields<'_>, Fields<'_>, &str)] = &[
            (&[(0, &[0x21]), (7, &last_skill)], &[(7, &skills)], "scmd.skill"),
            (&[(0, &[0x22]), (7, &last_skill)], &[(7, &skills)], "scmd.skill"),
            (&[(0, &[0x23]), (7, &last_skill)], &[(7, &skills)], "scmd.skill"),
            (&[(0, &[0x28, NO_NPC])], &[(1, &[PLAYER])], "scmd.unit_type"),
            (&[(0, &[0x28, MONSTER])], &[(1, &[OBJECT])], "scmd.unit_type"),
            (&[(0, &[0x4C, MONSTER]), (6, &picky)], &[(1, &[PLAYER])], "scmd.skill"),
            (&[(0, &[0x4C, PLAYER]), (6, &last_skill)], &[(6, &skills)], "scmd.skill"),
            (&[(0, &[0x4D, MONSTER]), (6, &picky)], &[(1, &[PLAYER])], "scmd.skill"),
            (&[(0, &[0x4D, PLAYER]), (6, &last_skill)], &[(6, &skills)], "scmd.skill"),
            (&[(0, &[0x4D, PLAYER]), (6, &[1, 0, 0, 0])], &[(6, &[1, 0, 1, 0])], "scmd.skill"),
            (&[(0, &[0x4D, OBJECT]), (6, &none)], &[(1, &[MONSTER])], "scmd.skill"),
            (&[(0, &[0x51, OBJECT]), (8, &[1])], &[(1, &[MONSTER])], "scmd.unit_type"),
            (&[(0, &[0x51, OBJECT]), (8, &[1])], &[(6, &objects)], "scmd.object"),
            (&[(0, &[0x51, OBJECT]), (8, &[1]), (12, &[7])], &[(12, &[8])], "scmd.object"),
            (&[(0, &[0x59, 9]), (5, &[classes - 1])], &[(5, &[classes])], "scmd.class"),
            (&[(0, &[0x59, 9])], &[(1, &none)], "scmd.guid"),
            (&[(0, &[0x59, 9]), (6, &[b'A'; 15])], &[(6, &[b'A'; 16])], "scmd.text"),
            (&[(0, &[0x5A, 6]), (3, &objects), (7, &[MONSTER])], &[(7, &[OBJECT])], "scmd.object"),
            (&[(0, &[0x5A, 2]), (8, &[b'A'; 15])], &[(8, &[b'A'; 16])], "scmd.text"),
            (&[(0, &[0x5A, 2]), (24, &[b'A'; 15])], &[(24, &[b'A'; 16])], "scmd.text"),
            (&[(0, &[0x5A, 12]), (24, &[b'A'; 15])], &[(24, &[b'A'; 16])], "scmd.text"),
            (&[(0, &[0x5B, 36, 0]), (3, &[9])], &[(3, &none)], "scmd.guid"),
            (&[(0, &[0x5B, 36, 0]), (7, &[classes - 1])], &[(7, &[classes])], "scmd.class"),
            (&[(0, &[0x5D, 0x21, 0x10]), (4, &two(sounds - 1))], &[(4, &two(sounds))], "scmd.sound"),
            (&[(0, &[0x5D, 0x21, 0x11]), (4, &two(sounds))], &[(2, &[0x10])], "scmd.sound"),
            (&[(0, &[0x8E, 1])], &[(1, &[2])], "scmd.bodies"),
            (&[(0, &[0x8E, 0])], &[(1, &[0xFF])], "scmd.bodies"),
            (&[(0, &[0x94, 2]), (6, &last_skill), (9, &last_skill)], &[(9, &skills)], "scmd.skill"),
            (&[(0, &[0x99, PLAYER]), (6, &last_skill)], &[(6, &skills)], "scmd.skill"),
            (&[(0, &[0x9A, PLAYER]), (6, &last_skill)], &[(6, &skills)], "scmd.skill"),
            (&[(0, &[0x99, PLAYER]), (6, &never)], &[(6, &picky)], "scmd.skill"),
            (&[(0, &[0x9A, MONSTER]), (6, &picky)], &[(1, &[PLAYER])], "scmd.skill"),
            (&[(0, &[0xA3, 3]), (2, &two(CHARGES))], &[(1, &[4])], "scmd.skill"),
            (&[(0, &[0xA3, 0])], &[(2, &two(CHARGES))], "scmd.skill"),
            (&[(0, &[0x0E, OBJECT]), (6, &[3])], &[(6, &[2])], "scmd.message"),
            (&[(0, &[0x0D, MONSTER]), (6, &[0x14])], &[(6, &[0x15])], "scmd.message"),
            (&[(0, &[0x9C, 0, 20])], &[(4, &none)], "scmd.units"),
            (&[(0, &[0x9D, 6, 20])], &[(4, &none)], "scmd.units"),
            (&[(0, &[0x9D, 6, 20]), (8, &[MONSTER])], &[(8, &[OBJECT])], "item.owner"),
            (&[(0, &[0x9D, 5, 20]), (8, &[ITEM])], &[(1, &[6])], "item.owner"),
            // The own player is of a class that ends at 99, and a player nobody knows counts as of the first one.
            (&[(0, &[0x1D, STAT_LEVEL, 99])], &[(2, &[100])], "scmd.level_stat"),
            (&[(0, &[0x1E, STAT_LEVEL, 99])], &[(3, &[1])], "scmd.level_stat"),
            (&[(0, &[0x1F, STAT_LEVEL, 99])], &[(2, &none)], "scmd.level_stat"),
            (&[(0, &[0x20, 9]), (5, &[STAT_LEVEL, 150])], &[(6, &[151])], "scmd.level_stat"),
            (&[(0, &[0x20, 9]), (5, &[STAT_LEVEL, 150])], &[(1, &[GUID as u8])], "scmd.level_stat"),
            (&[(0, &[0x9E, STAT_LEVEL]), (6, &[150])], &[(6, &[151])], "scmd.level_stat"),
        ];
        for (right, change, why) in cases {
            assert_eq!(wrong(&message(right), &tables, &units), None, "{right:02X?}");
            let changed = message(&[*right, *change].concat());
            assert_eq!(wrong(&changed, &tables, &units), Some(*why), "{right:02X?} with {change:02X?}");
        }

        let talk = message(&[(0, &[0x28, MONSTER])]);
        units.npc_text_ready = false;
        assert_eq!(wrong(&talk, &tables, &units), Some("scmd.npc"));
    }

    fn warlock_tables() -> Tables {
        let maps = Arc::new(MapBundle::median_warlock().unwrap());
        let rows = |table| maps.classic_rows(table);
        let engine = EngineTables {
            stats: (0..rows(Table::ItemStatCost))
                .map(|_| StatRow { send: SendWidth { bits: 8, param_bits: 0, signed: false }, encode: 0 })
                .collect(),
            monsters: vec![0; rows(Table::MonStats)],
            looks: vec![[0; 16]; rows(Table::MonStats2)],
            skills: vec![SkillRow { anim: 1, charges: false, starts: true }; rows(Table::Skills)],
            objects: vec![0xFF; rows(Table::Objects)],
            item_states: (0..rows(Table::States)).map(|n| n % 2 == 0).collect(),
            max_levels: vec![150; rows(Table::CharStats)],
        };
        Tables::new(maps, engine).unwrap()
    }

    #[test]
    fn warlock_channel_checks_ops_sizes_states_and_events() {
        let tables = warlock_tables();

        // Wide state on/off/set: state 255..=313 valid, <255 and >=314 refused, item states checked.
        assert_eq!(wrong_mod(0xA7, &[PLAYER, 1, 0, 0, 0, 255, 0], &tables), None);
        assert_eq!(wrong_mod(0xA9, &[MONSTER, 1, 0, 0, 0, 57, 1], &tables), None);
        assert_eq!(wrong_mod(0xA7, &[ITEM, 1, 0, 0, 0, 0, 1], &tables), None);
        assert_eq!(wrong_mod(0xA7, &[ITEM, 1, 0, 0, 0, 255, 0], &tables), Some("scmd.state"));
        assert_eq!(wrong_mod(0xA7, &[OBJECT, 1, 0, 0, 0, 255, 0], &tables), Some("scmd.unit_type"));
        assert_eq!(wrong_mod(0xA7, &[PLAYER, 1, 0, 0, 0, 254, 0], &tables), Some("scmd.state"));
        assert_eq!(wrong_mod(0xA7, &[PLAYER, 1, 0, 0, 0, 58, 1], &tables), Some("scmd.state"));
        assert_eq!(wrong_mod(0xA7, &[PLAYER, 1, 0, 0, 0, 255], &tables), Some("scmd.size"));

        // 0xA8: 255-byte total payload (254 after op) allowed; 256 refused; <9 after op refused.
        let mut max_a8 = vec![0u8; 254];
        max_a8[0] = PLAYER;
        max_a8[5..7].copy_from_slice(&313u16.to_le_bytes());
        assert_eq!(wrong_mod(0xA8, &max_a8, &tables), None);
        max_a8.push(0);
        assert_eq!(wrong_mod(0xA8, &max_a8, &tables), Some("scmd.size"));
        assert_eq!(wrong_mod(0xA8, &[PLAYER, 1, 0, 0, 0, 255, 0, 0xFF], &tables), Some("scmd.size"));

        // 0xE1: 0 and 24 pets valid; 25, bad flags, bad monster/skill/bound refused.
        assert_eq!(wrong_mod(0xE1, &[1, 0, 0, 0, 0, 1, 1], &tables), None);
        let mut roster_24 = vec![1, 0, 0, 0, 24, 1, 1];
        roster_24.extend(std::iter::repeat_n([1, 0, 0, 0, 1, 0, 1, 0, 5, 1], 24).flatten());
        assert_eq!(wrong_mod(0xE1, &roster_24, &tables), None);
        let mut roster_bad_bound = vec![1, 0, 0, 0, 1, 1, 1, 9, 0, 0, 0, 1, 0, 1, 0, 5, 2];
        assert_eq!(wrong_mod(0xE1, &roster_bad_bound, &tables), Some("scmd.warlock"));
        roster_bad_bound[16] = 0;
        roster_bad_bound[11..13].copy_from_slice(&(tables.engine().monsters.len() as u16).to_le_bytes());
        assert_eq!(wrong_mod(0xE1, &roster_bad_bound, &tables), Some("scmd.monster"));
        roster_bad_bound[11..13].copy_from_slice(&1u16.to_le_bytes());
        roster_bad_bound[13..15].copy_from_slice(&(tables.engine().skills.len() as u16).to_le_bytes());
        assert_eq!(wrong_mod(0xE1, &roster_bad_bound, &tables), Some("scmd.skill"));
        assert_eq!(wrong_mod(0xE1, &[1, 0, 0, 0, 0, 2, 1], &tables), Some("scmd.warlock"));

        // 0xE2: valid skill and non-zero serial pass; zero serial, bad skill, bad size or unknown op refused.
        let mut ok_e2 = [0u8; 14];
        ok_e2[4..6].copy_from_slice(&1044u16.to_le_bytes());
        ok_e2[6..10].copy_from_slice(&1u32.to_le_bytes());
        ok_e2[10..14].copy_from_slice(&u32::MAX.to_le_bytes());
        assert_eq!(wrong_mod(0xE2, &ok_e2, &tables), None);
        let mut zero_serial = ok_e2;
        zero_serial[6..10].fill(0);
        assert_eq!(wrong_mod(0xE2, &zero_serial, &tables), Some("scmd.warlock"));
        let mut bad_skill = ok_e2;
        bad_skill[4..6].copy_from_slice(&(tables.engine().skills.len() as u16).to_le_bytes());
        assert_eq!(wrong_mod(0xE2, &bad_skill, &tables), Some("scmd.skill"));
        assert_eq!(wrong_mod(0xE2, &ok_e2[..13], &tables), Some("scmd.size"));
        assert_eq!(wrong_mod(0xE0, &[], &tables), Some("scmd.warlock"));
    }
}
