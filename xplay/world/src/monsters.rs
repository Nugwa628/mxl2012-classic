//! A monster that comes into view (0xAC) and the messages that name a kind of monster: 0x7A, 0x81, 0x98 and 0xA4.
// SPDX-License-Identifier: AGPL-3.0-or-later

use d2_gs::monsters::{
    ASSIGN_HEADER_LEN, AssignBits, AssignStop, AssignTables, MonsterClassId, SentStat, SuperUniqueId, decode_assign_bits,
    encode_assign_bits,
};
use d2_gs::unit_states::StateStat;
use d2_tables::DataProfile;
use xplay_core::maps::Table;
use xplay_core::translate::Fault;

use crate::states::classic_stats;
use crate::tables::Tables;
use crate::wire::{u8_at, u16_at, with};
use crate::world::Cx;

/// How the realm numbers the stats of 0xAC: 9 bits and 0x1FF at the end, although its states have 10.
const LIST: DataProfile = DataProfile::D2r34Vanilla;
/// The other way, which the realm's own tests expect.
const OTHER_LIST: DataProfile = DataProfile::D2r34Extended;
/// The 1.14d engine knows the modifiers below this one.
const MODIFIERS: u8 = 44;
const NO_MONSTER: u16 = 0xFFFF;
const SHORT: Fault = Fault::protocol("a message about a monster that is too short");

pub(crate) fn server(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let id = u8_at(p, 0).ok_or(SHORT)?;
    let new = match id {
        0xAC => assign(cx, p)?,
        0x7A => pet(cx, p, 2, u8_at(p, 1) == Some(0))?,
        0x81 => pet(cx, p, 1, false)?,
        0x98 if u16_at(p, 5) == Some(NO_MONSTER) => Ok(p.to_vec()),
        0x98 => monster_at(cx, p, 5)?,
        _ => monster_at(cx, p, 1)?,
    };
    match new {
        Ok(new) => cx.to_engine(&new),
        Err(why) => {
            cx.skip(id, why);
            Ok(())
        }
    }
}

/// A 1.14d message, or why there is none.
type Translated = Result<Vec<u8>, &'static str>;

fn monster_at(cx: &Cx<'_>, p: &[u8], at: usize) -> Result<Translated, Fault> {
    let monster = u16_at(p, at).ok_or(SHORT)?;
    match cx.tables.shown(Table::MonStats, monster.into()) {
        Ok(row) => Ok(Ok(with(p, at, &row.to_le_bytes()).ok_or(SHORT)?)),
        Err(why) => Ok(Err(why)),
    }
}

/// The kind of pet stands at `at` and the monster behind it. A pet that goes is known by its unit alone, so that always
/// gets through.
fn pet(cx: &Cx<'_>, p: &[u8], at: usize, goes: bool) -> Result<Translated, Fault> {
    let (kind, monster) = (u8_at(p, at).ok_or(SHORT)?, u16_at(p, at + 1).ok_or(SHORT)?);
    let rows = cx.tables.shown(Table::PetType, kind.into()).and_then(|kind| {
        let kind = u8::try_from(kind).map_err(|_| "a kind of pet out of range")?;
        Ok((kind, cx.tables.shown(Table::MonStats, monster.into())?))
    });
    let (kind, monster) = match rows {
        Ok(rows) => rows,
        Err(_) if goes => (0, 0),
        Err(why) => return Ok(Err(why)),
    };
    let [low, high] = monster.to_le_bytes();
    Ok(Ok(with(p, at, &[kind, low, high]).ok_or(SHORT)?))
}

struct Native<'a>(&'a Tables, DataProfile);

impl AssignTables for Native<'_> {
    fn comp_info(&self, class: MonsterClassId, component: usize) -> Option<u32> {
        self.0.native_look(class.0)?.get(component).map(|&n| n.into())
    }
    fn stat_send_bits(&self, stat: u16) -> Option<(u8, u8)> {
        self.0.native_width(stat).filter(|w| w.bits > 0).map(|w| (w.param_bits, w.bits))
    }
    fn data_profile(&self) -> DataProfile {
        self.1
    }
}

struct Classic<'a>(&'a Tables);

impl AssignTables for Classic<'_> {
    fn comp_info(&self, class: MonsterClassId, component: usize) -> Option<u32> {
        self.0.look(class.0)?.get(component).map(|&n| n.into())
    }
    fn stat_send_bits(&self, stat: u16) -> Option<(u8, u8)> {
        self.0.width(stat).map(|w| (w.param_bits, w.bits))
    }
}

fn is_whole(bits: &AssignBits, raw: &[u8]) -> bool {
    let left = bits.padding_bits;
    let zeros = left < 8 && raw.last().is_none_or(|&last| left == 0 || last >> (8 - left) == 0);
    bits.stop == AssignStop::Complete && zeros
}

/// The right width always reads to the end with less than a byte of zeros left. So where only one of the two does, that
/// is the right one, whatever the server's version; where both do, [`LIST`] decides.
fn read(tables: &Tables, class: MonsterClassId, raw: &[u8]) -> Result<AssignBits, AssignStop> {
    let first = decode_assign_bits(class, raw, Some(&Native(tables, LIST)));
    if is_whole(&first, raw) {
        return Ok(first);
    }
    let second = decode_assign_bits(class, raw, Some(&Native(tables, OTHER_LIST)));
    if is_whole(&second, raw) { Ok(second) } else { Err(first.stop) }
}

fn assign(cx: &mut Cx<'_>, p: &[u8]) -> Result<Translated, Fault> {
    let class = u16_at(p, 5).ok_or(SHORT)?;
    let (head, raw) = p.split_at_checked(ASSIGN_HEADER_LEN).ok_or(SHORT)?;
    let monster = match cx.tables.shown(Table::MonStats, class.into()) {
        Ok(monster) => monster,
        Err(why) => return Ok(Err(why)),
    };
    let mut bits = match read(cx.tables, MonsterClassId(class), raw) {
        Ok(bits) => bits,
        Err(AssignStop::Malformed) => return Ok(Err("a monster with too many modifiers or stats")),
        Err(_) => return Err(Fault::protocol("a monster that can't be read")),
    };
    bits.components = bits.components.zip(cx.tables.look(monster)).map(|(choices, look)| known_choices(choices, look));
    if let Some(unique) = &mut bits.unique {
        if let Some(SuperUniqueId(row)) = unique.superunique_id {
            match cx.tables.exact(Table::SuperUniques, row.into()) {
                Ok(row) => unique.superunique_id = Some(SuperUniqueId(row)),
                Err(why) => return Ok(Err(why)),
            }
        }
        let all = unique.umods.len();
        unique.umods.retain(|&modifier| modifier < MODIFIERS);
        if unique.umods.len() < all {
            cx.skip(0xAC, "a monster's modifier that 1.14d does not have");
        }
    }
    let stats = bits.stats.iter().map(|&s| whole_value(cx.tables, s)).collect();
    bits.stats = classic_stats(cx, 0xAC, stats)
        .into_iter()
        .map(|s| SentStat { stat: s.stat, param: s.param, value: s.value as u32 })
        .collect();
    // Without stats a 0 has to stand for the list.
    bits.padding_bits = bits.stats.is_empty().into();
    let Ok(new) = encode_assign_bits(MonsterClassId(monster), &bits, Some(&Classic(cx.tables))) else {
        return Ok(Err("a monster that 1.14d has no form for"));
    };
    let Ok(length) = u8::try_from(ASSIGN_HEADER_LEN + new.len()) else {
        return Ok(Err("a monster too long for 1.14d"));
    };
    let head = with(head, 5, &monster.to_le_bytes()).and_then(|head| with(&head, 12, &[length])).ok_or(SHORT)?;
    Ok(Ok([head, new].concat()))
}

/// A part the 1.14d monster does not have becomes its first one.
fn known_choices(mut choices: [u8; 16], look: &[u8; 16]) -> [u8; 16] {
    for (choice, &count) in choices.iter_mut().zip(look) {
        if *choice >= count {
            *choice = 0;
        }
    }
    choices
}

/// 0xAC has a stat's bits as they are; this gives a negative value its sign back.
fn whole_value(tables: &Tables, s: SentStat) -> StateStat {
    let spare = tables.native_width(s.stat).filter(|w| w.signed).map_or(0, |w| 32u32.saturating_sub(w.bits.into()));
    let value = (s.value as i32).checked_shl(spare).unwrap_or(0) >> spare.min(31);
    StateStat { stat: s.stat, param: s.param, value }
}
