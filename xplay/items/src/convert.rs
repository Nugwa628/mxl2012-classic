// SPDX-License-Identifier: AGPL-3.0-or-later
//! One record from one side's numbers to the other's.
//!
//! Towards 1.14d a loss is an [`Event`] and the item still comes out; an [`Error`] means that 1.14d can't hold or
//! would reject the record. Towards the realm nothing may get lost, so everything without an exact place is an error.

use crate::codec::{Body, Details, Full, Item, Lists, Stat, flag, quality};
use crate::error::{Error, Event};
use crate::maps::{self, IdMap};
use crate::tables::{LegacyTables, Side, View};

/// The text the 1.14d client itself falls back to when an item has no name part: a blank.
pub const BLANK_NAME: u16 = 0x0F9B;

const MOST_SOCKETS: u32 = 6;
const LEVEL_BITS: u32 = 6;
/// Both engines keep 16 bits of a parameter, whatever the record holds.
const MOST_PARAM: u32 = 0xFFFF;

/// What a stat's parameter counts.
enum Param {
    /// The same number on both sides.
    Same,
    Row(IdMap),
    /// A row above six bits of skill level.
    Levelled(IdMap),
    Class,
    /// Class times 8 plus tab.
    Tab,
}

fn param_kind(legacy_stat: u32, encode: u8) -> Param {
    match (encode, legacy_stat) {
        (1, _) | (_, 151) => Param::Row(maps::SKILLS),
        (2 | 3, _) => Param::Levelled(maps::SKILLS),
        (_, 98) => Param::Row(maps::STATES),
        (_, 155) => Param::Row(maps::MONSTERS),
        (_, 83) => Param::Class,
        (_, 188) => Param::Tab,
        _ => Param::Same,
    }
}

fn convert_param(kind: Param, param: u32, to: Side) -> Option<u32> {
    let row = |map: IdMap, id| match to {
        Side::Legacy => map.to_legacy(id),
        Side::Native => map.to_native(id),
    };
    match kind {
        Param::Same => Some(param),
        Param::Row(map) => row(map, param),
        Param::Levelled(map) => Some(row(map, param >> LEVEL_BITS)? << LEVEL_BITS | param & ((1 << LEVEL_BITS) - 1)),
        Param::Class => (param < maps::CLASSES).then_some(param),
        Param::Tab => (param >> 3 < maps::CLASSES).then_some(param),
    }
}

enum Moved {
    Stat(Stat),
    /// The value is outside the range; the nearest one that fits.
    Outside(Stat),
    NoStat,
    NoParam,
}

/// One stat in the other side's numbers. Grouped values and shifts are the same on both sides.
fn move_stat(stat: Stat, from: View, to: View) -> Result<Moved, Error> {
    let (legacy, id) = match to.side() {
        Side::Legacy => {
            let Some(legacy) = maps::STATS.to_legacy(stat.id) else { return Ok(Moved::NoStat) };
            (legacy, legacy)
        }
        Side::Native => {
            let Some(native) = maps::STATS.to_native(stat.id) else { return Ok(Moved::NoStat) };
            (stat.id, native)
        }
    };
    let old = from.stat(stat.id).ok_or(Error::UnknownStat(stat.id))?;
    let new = to.stat(id).ok_or(Error::UnknownStat(id))?;
    let mut out = Stat { id, ..stat };
    if old.save_param_bits > 0 {
        let fits = |p: &u32| *p <= MOST_PARAM && u64::from(*p) >> new.save_param_bits == 0;
        let Some(param) = convert_param(param_kind(legacy, new.encode), stat.param, to.side()).filter(fits) else {
            return Ok(Moved::NoParam);
        };
        out.param = param;
    }
    if old.save_add == new.save_add {
        return Ok(Moved::Stat(out));
    }
    let wanted = i64::from(stat.raw) - i64::from(old.save_add) + i64::from(new.save_add);
    let most = (1i64 << new.save_bits) - 1;
    out.raw = u32::try_from(wanted.clamp(0, most)).map_err(|_| Error::Value { stat: stat.id, raw: stat.raw })?;
    Ok(if (0..=most).contains(&wanted) { Moved::Stat(out) } else { Moved::Outside(out) })
}

fn check_strength(list: &[Stat]) -> Result<(), Error> {
    let mut last = None;
    for stat in list {
        if stat.id == 0 && last == Some(0) {
            return Err(Error::StrengthTwice);
        }
        last = Some(stat.id);
    }
    Ok(())
}

/// What the 1.14d loader rejects or cuts, and neither engine makes.
fn check_loadable(item: &Item) -> Result<(), Error> {
    let Body::Full(f) = &item.body else {
        return if item.flags & flag::RUNEWORD != 0 { Err(Error::RunewordWithoutField) } else { Ok(()) };
    };
    if !(quality::LOW..=quality::TEMPERED).contains(&f.quality) {
        return Err(Error::BadQuality(f.quality));
    }
    for n in [Some(f.n_socketed), f.sockets, f.hidden_sockets].into_iter().flatten() {
        if n > MOST_SOCKETS {
            return Err(Error::TooManySockets(n));
        }
    }
    f.lists.iter().flat_map(Lists::iter).try_for_each(|list| check_strength(list))
}

fn move_monster(details: &mut Details, map: impl Fn(u32) -> Option<u32>) -> Result<(), Error> {
    if let Some(monster) = &mut details.monster {
        *monster = map(*monster).filter(|m| *m < 1 << 10).ok_or(Error::Monster(*monster))?;
    }
    Ok(())
}

fn move_code(item: &mut Item, code: fn([u8; 4]) -> [u8; 4]) {
    match &mut item.body {
        Body::Short { code: c } => *c = code(*c),
        Body::Compact(c) => c.code = code(c.code),
        Body::Full(f) => f.code = code(f.code),
    }
}

/// A native item in 1.14d's numbers. `runeword` is the text number for a runeword (see
/// [`LegacyTables::runeword`]); without one the blank text is taken.
pub fn to_legacy(item: &Item, tables: &LegacyTables, runeword: Option<u16>, events: &mut Vec<Event>) -> Result<Item, Error> {
    check_loadable(item)?;
    let (from, to) = (tables.view(Side::Native), tables.view(Side::Legacy));
    let mut out = item.clone();
    move_code(&mut out, maps::code_to_legacy);
    let ear = match &mut out.body {
        Body::Short { .. } => None,
        Body::Compact(c) => c.ear.as_mut(),
        Body::Full(f) => f.ear.as_mut(),
    };
    if let Some(ear) = ear.filter(|e| e.class >= maps::CLASSES) {
        events.push(Event::ClassReplaced { class: ear.class, shown: maps::STAND_IN_CLASS });
        ear.class = maps::STAND_IN_CLASS;
    }
    if let Body::Full(f) = &mut out.body {
        full_to_legacy(f, from, to, runeword, events)?;
    }
    clean_pad(&mut out);
    Ok(out)
}

fn full_to_legacy(f: &mut Full, from: View, to: View, runeword: Option<u16>, events: &mut Vec<Event>) -> Result<(), Error> {
    move_monster(&mut f.details, |m| maps::MONSTERS.to_legacy(m))?;
    if let Some(text) = &mut f.runeword {
        if runeword.is_none() {
            events.push(Event::RunewordUnresolved);
        }
        *text = runeword.unwrap_or(BLANK_NAME).into();
    }
    for list in f.lists.iter_mut().flat_map(Lists::iter_mut) {
        let mut moved = Vec::with_capacity(list.len());
        for &stat in list.iter() {
            let Stat { id, param, raw, .. } = stat;
            match move_stat(stat, from, to)? {
                Moved::Stat(s) => moved.push(s),
                Moved::Outside(s) => {
                    events.push(Event::ValueClamped { stat: id, raw, shown: s.raw });
                    moved.push(s);
                }
                Moved::NoStat => events.push(Event::StatDropped { stat: id, param, raw }),
                Moved::NoParam => events.push(Event::ParameterDropped { stat: id, param, raw }),
            }
        }
        // A stat left out between two strengths would bring them together.
        check_strength(&moved)?;
        *list = moved;
    }
    Ok(())
}

/// A 1.14d item in the realm's numbers. The runeword's text number stays: the realm works its own out.
pub fn to_native(item: &Item, tables: &LegacyTables) -> Result<Item, Error> {
    check_loadable(item)?;
    let (from, to) = (tables.view(Side::Legacy), tables.view(Side::Native));
    let mut out = item.clone();
    move_code(&mut out, maps::code_to_native);
    let ear = match &out.body {
        Body::Short { .. } => None,
        Body::Compact(c) => c.ear.as_ref(),
        Body::Full(f) => f.ear.as_ref(),
    };
    if let Some(ear) = ear.filter(|e| e.class >= maps::CLASSES) {
        return Err(Error::Class(ear.class));
    }
    if let Body::Full(f) = &mut out.body {
        move_monster(&mut f.details, |m| maps::MONSTERS.to_native(m))?;
        for stat in f.lists.iter_mut().flat_map(Lists::iter_mut).flatten() {
            let Stat { id, param, raw, .. } = *stat;
            *stat = match move_stat(*stat, from, to)? {
                Moved::Stat(s) => s,
                Moved::Outside(_) => return Err(Error::Value { stat: id, raw }),
                Moved::NoStat => return Err(Error::UnknownStat(id)),
                Moved::NoParam => return Err(Error::Parameter { stat: id, param }),
            };
        }
    }
    clean_pad(&mut out);
    Ok(out)
}

/// The padding belongs to the old length.
fn clean_pad(item: &mut Item) {
    item.pad = 0;
}
