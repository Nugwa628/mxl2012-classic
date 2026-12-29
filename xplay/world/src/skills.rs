//! What names a skill or a missile. A cast of a skill that only D2R has is shown as its stand-in; a level, a hotkey or a
//! charge of one is nothing here.
// SPDX-License-Identifier: AGPL-3.0-or-later

use xplay_core::abi::MAX_GAME_FRAME;
use xplay_core::maps::{Classic, Table};
use xplay_core::translate::Fault;

use crate::tables::{SkillRow, Tables};
use crate::units::{OBJECT, PLAYER};
use crate::wire::{u8_at, u16_at, u32_at, with};
use crate::world::Cx;

/// Players have 20 animations; the engine ends the game on a skill that has another one.
const PLAYER_ANIMATIONS: u8 = 20;
const NO_HOTKEY: u16 = 0xFFF;
const ATTACK: u16 = 0;
const NO_ITEM: u32 = u32::MAX;
/// Bytes of 0x94 before its list, and of each skill in it.
const LEVELS_HEAD: usize = 6;
const LEVEL: usize = 3;
const SHORT: Fault = Fault::protocol("a message about a skill that is too short");

/// A 1.14d message, or why there is none.
type Translated = Result<Vec<u8>, &'static str>;

pub(crate) fn server(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let id = u8_at(p, 0).ok_or(SHORT)?;
    let new = match id {
        0x21 | 0x22 => same(cx.tables, p, 7),
        0x23 => selected(cx, p),
        0x4D if u8_at(p, 1) == Some(OBJECT) => Some(Ok(p.to_vec())),
        0x4C | 0x4D | 0x99 | 0x9A => cast(cx.tables, id, p),
        0x73 => missile(cx.tables, p),
        0x7B => hotkey(cx, p),
        0x94 => return levels(cx, p),
        0xA3 => progress(cx.tables, p),
        _ => same(cx.tables, p, 6),
    };
    match new.ok_or(SHORT)? {
        Ok(new) => cx.to_engine(&new),
        Err(why) => {
            cx.skip(id, why);
            Ok(())
        }
    }
}

/// A skill as u16 at `at` that has to be the very same one.
fn same(tables: &Tables, p: &[u8], at: usize) -> Option<Translated> {
    match tables.exact(Table::Skills, u16_at(p, at)?.into()) {
        Ok(skill) => with(p, at, &skill.to_le_bytes()).map(Ok),
        Err(why) => Some(Err(why)),
    }
}

/// 0x23: a skill in a hand. With one that only D2R has the unit holds the plain attack, not the skill from before.
fn selected(cx: &mut Cx<'_>, p: &[u8]) -> Option<Translated> {
    match cx.tables.maps().to_classic(Table::Skills, u16_at(p, 7)?.into()) {
        Classic::Dropped | Classic::StandIn(_) => {
            cx.skip(0x23, "a hand's skill that only D2R has, now the attack");
            with(p, 7, &ATTACK.to_le_bytes()).and_then(|p| with(&p, 9, &NO_ITEM.to_le_bytes())).map(Ok)
        }
        Classic::Same(_) | Classic::Unknown => same(cx.tables, p, 7),
    }
}

fn row(tables: &Tables, skill: u16) -> SkillRow {
    tables.engine().skills.get(usize::from(skill)).copied().unwrap_or_default()
}

fn cast(tables: &Tables, id: u8, p: &[u8]) -> Option<Translated> {
    let at_point = matches!(id, 0x4D | 0x9A);
    let native = if at_point { u32_at(p, 6)? } else { u16_at(p, 6)?.into() };
    let skill = match tables.shown(Table::Skills, native) {
        Ok(skill) => skill,
        Err(why) => return Some(Err(why)),
    };
    let row = row(tables, skill);
    let animates = matches!(id, 0x4C | 0x4D) || row.starts;
    if u8_at(p, 1)? == PLAYER && animates && row.anim >= PLAYER_ANIMATIONS {
        return Some(Err("a skill whose animation no player has"));
    }
    if at_point { with(p, 6, &u32::from(skill).to_le_bytes()).map(Ok) } else { with(p, 6, &skill.to_le_bytes()).map(Ok) }
}

fn missile(tables: &Tables, p: &[u8]) -> Option<Translated> {
    match tables.shown(Table::Missiles, u16_at(p, 5)?.into()) {
        Ok(missile) => with(p, 5, &missile.to_le_bytes()).map(Ok),
        Err(why) => Some(Err(why)),
    }
}

/// 0x7B: a hotkey without a 1.14d skill is an empty one.
fn hotkey(cx: &mut Cx<'_>, p: &[u8]) -> Option<Translated> {
    let old = u16_at(p, 2)?;
    let skill = match old & NO_HOTKEY {
        NO_HOTKEY => NO_HOTKEY,
        skill => cx.tables.exact(Table::Skills, skill.into()).unwrap_or_else(|why| {
            cx.skip(0x7B, why);
            NO_HOTKEY
        }),
    };
    with(p, 2, &(old & 0xF000 | skill).to_le_bytes()).map(Ok)
}

fn progress(tables: &Tables, p: &[u8]) -> Option<Translated> {
    let skill = match tables.exact(Table::Skills, u16_at(p, 2)?.into()) {
        Ok(skill) => skill,
        Err(why) => return Some(Err(why)),
    };
    if row(tables, skill).charges && !matches!(u8_at(p, 1)?, 1..=3) {
        return Some(Err("a number of charges out of range"));
    }
    with(p, 2, &skill.to_le_bytes()).map(Ok)
}

/// 0x94: the level of each skill. The engine's side waits for ever on one without any, and takes no longer message than
/// [`MAX_GAME_FRAME`]; as it only adds what it gets, the rest can come in a second one.
fn levels(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let unit = p.get(2..LEVELS_HEAD).ok_or(SHORT)?;
    let mut list = Vec::new();
    for one in p.get(LEVELS_HEAD..).ok_or(SHORT)?.as_chunks::<LEVEL>().0 {
        match same(cx.tables, one, 0).ok_or(SHORT)? {
            Ok(one) => list.push(one),
            Err(why) => cx.skip(0x94, why),
        }
    }
    if list.is_empty() {
        cx.skip(0x94, "a list without any skill");
    }
    for part in list.chunks((MAX_GAME_FRAME - LEVELS_HEAD) / LEVEL) {
        let count = u8::try_from(part.len()).map_err(|_| Fault::protocol("too many skills"))?;
        cx.to_engine(&[&[0x94, count], unit, &part.concat()].concat())?;
    }
    Ok(())
}
