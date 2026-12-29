// SPDX-License-Identifier: AGPL-3.0-or-later
//! One record from one side's numbers to the other's.
//!
//! Towards 1.14d a loss is an [`Event`] and the item still comes out; an [`Error`] means that 1.14d can't hold or
//! would reject the record. Towards the realm nothing may get lost, so everything without an exact place is an error.

use xplay_core::maps::{Classic, Table};

use crate::codec::{Body, Details, Ear, Full, Item, Lists, Stat, flag, quality};
use crate::error::{Error, Event};
use crate::maps;
use crate::tables::{LegacyTables, Side, StatLayout};

/// The text the 1.14d client itself falls back to when an item has no name part: a blank.
pub const BLANK_NAME: u16 = 0x0F9B;

const MOST_SOCKETS: u32 = 6;
/// The unique row of an item that has none.
const NO_ROW: u32 = 0xFFF;
const LEVEL_BITS: u32 = 6;
/// Skill tabs of a class.
const TABS: u32 = 3;
/// Both engines keep 16 bits of a parameter, whatever the record holds.
const MOST_PARAM: u32 = 0xFFFF;

/// What a stat's parameter counts.
enum Param {
    /// The same number on both sides.
    Same,
    Row(Table),
    /// A row above six bits of skill level.
    Levelled(Table),
    /// Class times 8 plus one of its three tabs.
    Tab,
}

fn param_kind(legacy_stat: u32, encode: u8) -> Param {
    match (encode, legacy_stat) {
        (1, _) | (_, 151) => Param::Row(Table::Skills),
        (2 | 3, _) => Param::Levelled(Table::Skills),
        (_, 98) => Param::Row(Table::States),
        (_, 155) => Param::Row(Table::MonStats),
        (_, 83) => Param::Row(Table::CharStats),
        (_, 188) => Param::Tab,
        _ => Param::Same,
    }
}

fn convert_param(tables: &LegacyTables, kind: Param, param: u32, to: Side) -> Option<u32> {
    let row = |table, id| tables.exact(table, to, id);
    match kind {
        Param::Same => Some(param),
        Param::Row(table) => row(table, param),
        Param::Levelled(table) => Some(row(table, param >> LEVEL_BITS)? << LEVEL_BITS | param & ((1 << LEVEL_BITS) - 1)),
        Param::Tab if param & 7 < TABS => Some(row(Table::CharStats, param >> 3)? << 3 | param & 7),
        Param::Tab => None,
    }
}

/// A stat id and its parameter (the "layer") in the numbers of `to`. This is the one place where they move; the stats
/// of an item record go through it too.
///
/// For a stat outside an item record, such as the one in server message 0x3E, this is all there is to do: its value is
/// the plain one, the same on both sides, without Save Add and without a shift. Save Add belongs to item records only
/// ([`stored_value`]).
///
/// `Error::UnknownStat`: the other side has no such stat. `Error::Parameter`: the skill, monster, state or class in the
/// parameter has no number there, or one of the two parameters needs more than the 16 bits both engines keep.
pub fn stat_and_param(tables: &LegacyTables, to: Side, stat: u32, param: u32) -> Result<(u32, u32), Error> {
    let id = tables.exact(Table::ItemStatCost, to, stat).ok_or(Error::UnknownStat(stat))?;
    let legacy = if to == Side::Legacy { id } else { stat };
    let encode = tables.view(to).stat(id).ok_or(Error::UnknownStat(stat))?.encode;
    // The engine would cut a larger parameter on reading, so the record does not mean what it says.
    let moved = Some(param).filter(|p| *p <= MOST_PARAM).and_then(|p| convert_param(tables, param_kind(legacy, encode), p, to));
    Ok((id, moved.filter(|p| *p <= MOST_PARAM).ok_or(Error::Parameter { stat, param })?))
}

/// The value field of an item record in the other side's Save Add, and whether it had to be cut to the field.
fn stored_value(raw: u32, old: StatLayout, new: StatLayout) -> (u32, bool) {
    let wanted = i64::from(raw) - i64::from(old.save_add) + i64::from(new.save_add);
    let fits = wanted.clamp(0, (1i64 << new.save_bits) - 1);
    (fits as u32, fits != wanted)
}

/// A stat of an item record, and whether its value had to be cut. Grouped values and shifts are the same on both sides.
fn move_stat(stat: Stat, tables: &LegacyTables, from: Side, to: Side) -> Result<(Stat, bool), Error> {
    let old = tables.view(from).stat(stat.id).ok_or(Error::UnknownStat(stat.id))?;
    let (id, param) = stat_and_param(tables, to, stat.id, stat.param)?;
    let new = tables.view(to).stat(id).ok_or(Error::UnknownStat(stat.id))?;
    if u64::from(param) >> new.save_param_bits != 0 {
        return Err(Error::Parameter { stat: stat.id, param: stat.param });
    }
    let (raw, cut) = if old.save_add == new.save_add { (stat.raw, false) } else { stored_value(stat.raw, old, new) };
    Ok((Stat { id, param, raw, ..stat }, cut))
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
fn check_loadable(item: &Item, tables: &LegacyTables) -> Result<(), Error> {
    let Body::Full(f) = &item.body else {
        return if item.flags & flag::RUNEWORD != 0 { Err(Error::RunewordWithoutField) } else { Ok(()) };
    };
    if !(quality::LOW..=quality::TEMPERED).contains(&f.quality) {
        return Err(Error::BadQuality(f.quality));
    }
    if f.quality == quality::SET && f.details.row.is_some_and(|row| row >= tables.sizes().set_items) {
        return Err(Error::NoSetRow);
    }
    for n in [Some(f.n_socketed), f.sockets, f.hidden_sockets].into_iter().flatten() {
        if n > MOST_SOCKETS {
            return Err(Error::TooManySockets(n));
        }
    }
    f.lists.iter().flat_map(Lists::iter).try_for_each(|list| check_strength(list))
}

/// What the 1.14d loader takes, but on which the client ends a realm's game. Both engines make and save a scroll with one
/// row too many when no book has its code, so a save keeps it.
pub(crate) fn check_message(item: &Item, tables: &LegacyTables) -> Result<(), Error> {
    match item.full().and_then(|f| f.details.book).filter(|&row| row >= tables.sizes().books) {
        Some(row) => Err(Error::NoBookRow(row)),
        None => Ok(()),
    }
}

/// The row of a unique item that the 1.14d table does not have. The loader takes such an item and keeps no row.
fn missing_unique(f: &Full, tables: &LegacyTables) -> Option<u32> {
    f.details.row.filter(|&row| f.quality == quality::UNIQUE && row != NO_ROW && row >= tables.sizes().unique_items)
}

fn move_monster(details: &mut Details, tables: &LegacyTables, to: Side) -> Result<(), Error> {
    if let Some(monster) = &mut details.monster {
        *monster = tables.exact(Table::MonStats, to, *monster).filter(|m| *m < 1 << 10).ok_or(Error::Monster(*monster))?;
    }
    Ok(())
}

fn ear_mut(item: &mut Item) -> Option<&mut Ear> {
    match &mut item.body {
        Body::Short { .. } => None,
        Body::Compact(c) => c.ear.as_mut(),
        Body::Full(f) => f.ear.as_mut(),
    }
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
    check_loadable(item, tables)?;
    let mut out = item.clone();
    move_code(&mut out, maps::code_to_legacy);
    if let Some(ear) = ear_mut(&mut out) {
        ear.class = match tables.maps().to_classic(Table::CharStats, ear.class) {
            Classic::Same(class) => class.into(),
            Classic::StandIn(shown) => {
                events.push(Event::ClassReplaced { class: ear.class, shown: shown.into() });
                shown.into()
            }
            Classic::Dropped | Classic::Unknown => return Err(Error::Class(ear.class)),
        };
    }
    if let Body::Full(f) = &mut out.body {
        full_to_legacy(f, tables, runeword, events)?;
    }
    clean_pad(&mut out);
    Ok(out)
}

fn full_to_legacy(f: &mut Full, tables: &LegacyTables, runeword: Option<u16>, events: &mut Vec<Event>) -> Result<(), Error> {
    move_monster(&mut f.details, tables, Side::Legacy)?;
    if let Some(row) = missing_unique(f, tables) {
        events.push(Event::UniqueRowUnknown { row });
        f.details.row = Some(NO_ROW);
    }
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
            match move_stat(stat, tables, Side::Native, Side::Legacy) {
                Ok((s, cut)) => {
                    if cut {
                        events.push(Event::ValueClamped { stat: id, raw, shown: s.raw });
                    }
                    moved.push(s);
                }
                Err(Error::UnknownStat(_)) => events.push(Event::StatDropped { stat: id, param, raw }),
                Err(Error::Parameter { .. }) => events.push(Event::ParameterDropped { stat: id, param, raw }),
                Err(e) => return Err(e),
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
    check_loadable(item, tables)?;
    let mut out = item.clone();
    move_code(&mut out, maps::code_to_native);
    if let Some(ear) = ear_mut(&mut out) {
        ear.class = tables.exact(Table::CharStats, Side::Native, ear.class).ok_or(Error::Class(ear.class))?;
    }
    if let Body::Full(f) = &mut out.body {
        move_monster(&mut f.details, tables, Side::Native)?;
        if missing_unique(f, tables).is_some() {
            return Err(Error::NoUniqueRow);
        }
        for stat in f.lists.iter_mut().flat_map(Lists::iter_mut).flatten() {
            let (moved, cut) = move_stat(*stat, tables, Side::Legacy, Side::Native)?;
            if cut {
                return Err(Error::Value { stat: stat.id, raw: stat.raw });
            }
            *stat = moved;
        }
    }
    clean_pad(&mut out);
    Ok(out)
}

/// The padding belongs to the old length.
fn clean_pad(item: &mut Item) {
    item.pad = 0;
}
