//! Single-stat messages from the server: 0x1D..=0x20, 0x3E, 0x9E..=0xA2.
// SPDX-License-Identifier: AGPL-3.0-or-later

use d2_gs::item_commands::{encode_item_stat_for_profile, parse_item_stat_for_profile};
use d2_tables::DataProfile;
use xplay_core::maps::{Classic, Table};
use xplay_core::translate::Fault;

use crate::wire;
use crate::world::Cx;

const STAT_LEVEL: u16 = 12;
const MIN_ITEM_STAT_LEN: usize = 7;

pub(crate) fn server(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let Some(&id) = p.first() else {
        return Ok(());
    };
    match id {
        0x1D..=0x20 => narrow_stat(cx, id, p),
        0x3E => item_stat(cx, p),
        0x9E..=0xA2 => merc_stat(cx, id, p),
        _ => {
            cx.skip(id, "unexpected stat message");
            Ok(())
        }
    }
}

fn narrow_stat(cx: &mut Cx<'_>, id: u8, p: &[u8]) -> Result<(), Fault> {
    let stat_at = if id == 0x20 { 5 } else { 1 };
    let val_at = stat_at + 2;
    let Some(native_stat) = wire::u16_at(p, stat_at) else {
        return Err(Fault::protocol("a short stat message"));
    };
    let classic = match cx.tables.stat(native_stat, 0) {
        Ok((stat, _)) => stat,
        Err(why) => {
            cx.skip(id, why);
            return Ok(());
        }
    };
    if classic > 254 {
        cx.skip(id, "a 1.14d stat above 254");
        return Ok(());
    }
    if classic == STAT_LEVEL {
        let value = match id {
            0x1D => wire::u8_at(p, val_at).map(i64::from),
            0x1E => wire::u16_at(p, val_at).map(i64::from),
            0x1F | 0x20 => wire::u32_at(p, val_at).map(|v| i64::from(v as i32)),
            _ => None,
        };
        let Some(value) = value else {
            return Err(Fault::protocol("a short stat message"));
        };
        let guid = if id == 0x20 { wire::u32_at(p, 1) } else { cx.units.own };
        if !level_in_range(cx, guid, value) {
            cx.skip(id, "level above class maximum");
            return Ok(());
        }
    }
    let Some(prefix) = p.get(..stat_at) else {
        return Err(Fault::protocol("a short stat message"));
    };
    let Some(suffix) = p.get(val_at..) else {
        return Err(Fault::protocol("a short stat message"));
    };
    let mut out = Vec::with_capacity(prefix.len() + 1 + suffix.len());
    out.extend_from_slice(prefix);
    out.push(classic as u8);
    out.extend_from_slice(suffix);
    cx.to_engine(&out)
}

fn item_stat(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let parsed =
        parse_item_stat_for_profile(p, DataProfile::D2r34Extended).ok_or(Fault::protocol("unreadable 0x3E item stat"))?;
    let equipped = read_equipped_bit(p).ok_or(Fault::protocol("unreadable 0x3E item stat"))?;
    let (classic_stat, classic_layer) = match cx.tables.stat(parsed.stat, u32::from(parsed.layer)) {
        Ok(pair) => pair,
        Err(why) => {
            cx.skip(0x3E, why);
            return Ok(());
        }
    };
    let Ok(layer) = u16::try_from(classic_layer) else {
        cx.skip(0x3E, "a stat's parameter out of range");
        return Ok(());
    };
    let Some(mut out) =
        encode_item_stat_for_profile(parsed.item, equipped, classic_stat, parsed.value, layer, DataProfile::Legacy114d)
    else {
        cx.skip(0x3E, "0x3E does not fit in 1.14d");
        return Ok(());
    };
    if out.len() < MIN_ITEM_STAT_LEN {
        out.resize(MIN_ITEM_STAT_LEN, 0);
        if let Some(len) = out.get_mut(1) {
            *len = MIN_ITEM_STAT_LEN as u8;
        }
    }
    cx.to_engine(&out)
}

/// Reads the 1-bit `equipped` flag directly after the item GUID varint in a 0x3E frame.
fn read_equipped_bit(p: &[u8]) -> Option<bool> {
    let size = usize::from(*p.get(1)?);
    let bits = p.get(2..size)?;
    let b0 = *bits.first()?;
    let pos = if b0 & 1 == 0 {
        9
    } else if b0 & 2 == 0 {
        18
    } else {
        34
    };
    let byte = *bits.get(pos / 8)?;
    Some((byte >> (pos % 8)) & 1 != 0)
}

fn merc_stat(cx: &mut Cx<'_>, id: u8, p: &[u8]) -> Result<(), Fault> {
    let Some(stat) = wire::u8_at(p, 1) else {
        return Err(Fault::protocol("a short merc stat message"));
    };
    match cx.tables.maps().to_classic(Table::ItemStatCost, u32::from(stat)) {
        Classic::Same(classic) if classic == u16::from(stat) => {}
        Classic::Same(_) => {
            cx.skip(id, "a stat that moved in 1.14d");
            return Ok(());
        }
        Classic::Dropped | Classic::StandIn(_) => {
            cx.skip(id, "no 1.14d stat");
            return Ok(());
        }
        Classic::Unknown => {
            cx.skip(id, "a stat the realm's table does not have");
            return Ok(());
        }
    }
    if u16::from(stat) == STAT_LEVEL {
        let value = match id {
            0x9E | 0xA1 => wire::u8_at(p, 6).map(i64::from),
            0x9F | 0xA2 => wire::u16_at(p, 6).map(i64::from),
            0xA0 => wire::u32_at(p, 6).map(|v| i64::from(v as i32)),
            _ => None,
        };
        let Some(value) = value else {
            return Err(Fault::protocol("a short merc stat message"));
        };
        let max = cx.tables.engine().max_levels.first().copied().unwrap_or(0);
        if value < 0 || value > i64::from(max) {
            cx.skip(id, "level above class maximum");
            return Ok(());
        }
    }
    cx.to_engine(p)
}

fn level_in_range(cx: &Cx<'_>, guid: Option<u32>, value: i64) -> bool {
    let class = guid
        .and_then(|g| cx.units.player(g))
        .and_then(|native| cx.tables.classic(Table::CharStats, native.into()))
        .map_or(0, usize::from);
    let max = cx.tables.engine().max_levels.get(class).copied().unwrap_or(0);
    value >= 0 && value <= i64::from(max)
}
