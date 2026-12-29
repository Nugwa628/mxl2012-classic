//! A monster that comes into view (0xAC) and the messages that name a kind of monster: 0x7A, 0x81, 0x98 and 0xA4.
// SPDX-License-Identifier: AGPL-3.0-or-later

use d2_gs::monsters::{
    ASSIGN_HEADER_LEN, AssignBits, AssignStop, AssignTables, MonsterClassId, SentStat, SuperUniqueId, component_bits,
    decode_assign_bits, encode_assign_bits,
};
use d2_gs::unit_states::StateStat;
use d2_tables::DataProfile;
use xplay_core::maps::Table;
use xplay_core::translate::Fault;

use crate::states::classic_stats;
use crate::tables::Tables;
use crate::wire::{u8_at, u16_at, with};
use crate::world::Cx;

/// How the realm numbers the stats of 0xAC: 9 bits and 0x1FF at the end, although its states have 10. A server that
/// changes this needs the other one here in the same release.
const LIST: DataProfile = DataProfile::D2r34Vanilla;
/// The other way, which the realm's own tests expect.
const OTHER_LIST: DataProfile = DataProfile::D2r34Extended;
/// The 1.14d engine knows the modifiers below this one.
const MODIFIERS: u8 = 44;
/// The most modifiers that a monster has.
const MOST_MODIFIERS: usize = 9;
const NO_MONSTER: u16 = 0xFFFF;
const SHORT: Fault = Fault::protocol("a message about a monster that is too short");
const UNREADABLE: Fault = Fault::protocol("a monster that can't be read");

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

/// Read to the end, with no more than the zeros that the server writes behind it: up to the next byte, and one more for
/// a list without any stat to send.
fn is_whole(bits: &AssignBits, raw: &[u8]) -> bool {
    let left = bits.padding_bits;
    let most = if bits.stats.is_empty() { 8 } else { 7 };
    let zeros = left <= most && raw.last().is_none_or(|&last| u16::from(last) >> (8 - left) == 0);
    bits.stop == AssignStop::Complete && zeros
}

/// The width of [`LIST`] counts wherever it reads to the end. The other one is tried after it and can't replace it: a
/// list in that width may read to the end in this one too, as something else.
fn read(cx: &mut Cx<'_>, class: MonsterClassId, raw: &[u8]) -> Result<AssignBits, Fault> {
    let [mut bits, other] = [LIST, OTHER_LIST].map(|list| decode_assign_bits(class, raw, Some(&Native(cx.tables, list))));
    if is_whole(&bits, raw) {
        return Ok(bits);
    }
    if is_whole(&other, raw) {
        cx.skip(0xAC, "a monster whose stats have numbers of the other width");
        return Ok(other);
    }
    if bits.stop != AssignStop::Malformed {
        return Err(UNREADABLE);
    }
    if bits.stats.is_empty() {
        let fewer = first_modifiers(cx.tables, class, bits.components.is_some(), raw).ok_or(UNREADABLE)?;
        for _ in fewer.len()..raw.len() {
            cx.skip(0xAC, "a monster's modifier after the ninth");
        }
        return read(cx, class, &fewer);
    }
    cx.skip(0xAC, "the stats of a monster with too many");
    bits.stats.clear();
    bits.stop = AssignStop::Complete;
    Ok(bits)
}

/// The bits of a monster without its modifiers after the ninth.
fn first_modifiers(tables: &Tables, class: MonsterClassId, has_parts: bool, raw: &[u8]) -> Option<Vec<u8>> {
    let mut bits: Vec<bool> = raw.iter().flat_map(|byte| (0..8).map(move |bit| byte >> bit & 1 == 1)).collect();
    let parts: u32 = match tables.native_look(class.0) {
        Some(look) if has_parts => look.iter().map(|&choices| component_bits(choices.into())).sum(),
        _ => 0,
    };
    // Mode, two flags, the parts between them and five flags; the third of those says whether a boss follows.
    let flags = 6 + usize::try_from(parts).ok()?;
    let boss = if *bits.get(flags + 2)? { 16 } else { 0 };
    let tenth = flags + 5 + boss + 8 * MOST_MODIFIERS;
    let more = bits.get(tenth..)?.as_chunks::<8>().0.iter().position(|modifier| !modifier.contains(&true))?;
    bits.drain(tenth..tenth + 8 * more);
    Some(bits.chunks(8).map(|byte| byte.iter().rev().fold(0, |all, &bit| all << 1 | u8::from(bit))).collect())
}

fn assign(cx: &mut Cx<'_>, p: &[u8]) -> Result<Translated, Fault> {
    let class = u16_at(p, 5).ok_or(SHORT)?;
    let (head, raw) = p.split_at_checked(ASSIGN_HEADER_LEN).ok_or(SHORT)?;
    let monster = match cx.tables.shown(Table::MonStats, class.into()) {
        Ok(monster) => monster,
        Err(why) => return Ok(Err(why)),
    };
    let mut bits = read(cx, MonsterClassId(class), raw)?;
    bits.components = bits.components.and_then(|choices| known_choices(cx, choices, monster));
    if let Some(unique) = &mut bits.unique {
        if let Some(SuperUniqueId(row)) = unique.superunique_id {
            unique.superunique_id = cx.tables.exact(Table::SuperUniques, row.into()).ok().map(SuperUniqueId);
            if unique.superunique_id.is_none() {
                (unique.superunique, unique.unique) = (false, true);
                cx.skip(0xAC, "the name of a boss that 1.14d does not have");
            }
        }
        unique.umods.retain(|&modifier| {
            let known = modifier < MODIFIERS;
            if !known {
                cx.skip(0xAC, "a monster's modifier that 1.14d does not have");
            }
            known
        });
    }
    let stats = bits.stats.iter().map(|&s| whole_value(cx.tables, s)).collect();
    bits.stats = classic_stats(cx, 0xAC, None, stats)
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

/// A part the 1.14d monster does not have becomes its first one. Without a look it gets none at all.
fn known_choices(cx: &mut Cx<'_>, mut choices: [u8; 16], monster: u16) -> Option<[u8; 16]> {
    let Some(look) = cx.tables.look(monster) else {
        cx.skip(0xAC, "the parts of a monster that has no look in 1.14d");
        return None;
    };
    for (choice, &count) in choices.iter_mut().zip(look) {
        if *choice != 0 && *choice >= count {
            *choice = 0;
            cx.skip(0xAC, "a monster's part that 1.14d does not have");
        }
    }
    Some(choices)
}

/// 0xAC has a stat's bits as they are; this gives a negative value its sign back.
fn whole_value(tables: &Tables, s: SentStat) -> StateStat {
    let spare = tables.native_width(s.stat).filter(|w| w.signed).map_or(0, |w| 32u32.saturating_sub(w.bits.into()));
    let value = (s.value as i32).checked_shl(spare).unwrap_or(0) >> spare.min(31);
    StateStat { stat: s.stat, param: s.param, value }
}
