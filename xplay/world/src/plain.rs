//! Server-to-client messages outside items, states, monsters, skills and single stats.
// SPDX-License-Identifier: AGPL-3.0-or-later

use xplay_core::abi::Reason;
use xplay_core::maps::{Classic, Table};
use xplay_core::translate::Fault;

use crate::units::{MONSTER, OBJECT};
use crate::wire;
use crate::world::Cx;

const AREA_COLOSSAL_SUMMIT: u16 = 137;
const AREA_ARREAT_SUMMIT: u16 = 120;
const PORTAL_BLUE: u16 = 0x3B;
const PORTAL_RED: u16 = 0x3C;
const NO_NPC: u8 = 6;
const GUILD_TAG_MAX: usize = 3;
const GUILD_NAME_MAX: usize = 27;

pub(crate) fn server(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let Some(&id) = p.first() else {
        return Ok(());
    };
    match id {
        0x03 => load_act(cx, p),
        0x07 => room_add(cx, p),
        0x0A => remove_unit(cx, p),
        0x0E => object_state(cx, p),
        0x11 => overlay(cx, p),
        0x27 => npc_info(cx, p),
        0x28 => quest_info(cx, p),
        0x3F => use_stackable(cx, p),
        0x51 => world_object(cx, p),
        0x59 => create_player(cx, p),
        0x5A => game_event(cx, p),
        0x5B => player_joined(cx, p),
        0x5C => player_left(cx, p),
        0x5D => quest_item_state(cx, p),
        0x60 => town_portal_state(cx, p),
        0x7F => ally_party_info(cx, p),
        0x82 => portal_owner(cx, p),
        _ => cx.to_engine(p),
    }
}

fn load_act(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    if wire::u16_at(p, 6) == Some(AREA_COLOSSAL_SUMMIT) {
        return Err(Fault { reason: Reason::Area, what: "area 137 in 0x03" });
    }
    cx.to_engine(p)
}

fn room_add(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    if wire::u8_at(p, 5).map(u16::from) == Some(AREA_COLOSSAL_SUMMIT) {
        return Err(Fault { reason: Reason::Area, what: "area 137 in 0x07" });
    }
    cx.to_engine(p)
}

fn remove_unit(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    if let (Some(kind), Some(guid)) = (wire::u8_at(p, 1), wire::u32_at(p, 2))
        && cx.units.remove(kind, guid)
    {
        cx.skip(0x0A, "remove for a dropped object");
        return Ok(());
    }
    cx.to_engine(p)
}

fn object_state(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    if wire::u8_at(p, 1) == Some(OBJECT)
        && let Some(guid) = wire::u32_at(p, 2)
        && cx.units.is_dropped_object(guid)
    {
        cx.skip(0x0E, "state for a dropped object");
        return Ok(());
    }
    cx.to_engine(p)
}

fn overlay(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let Some(native) = wire::u16_at(p, 6) else {
        return Err(Fault::protocol("a short 0x11 message"));
    };
    let classic = match cx.tables.maps().to_classic(Table::Overlay, native.into()) {
        Classic::Same(row) | Classic::StandIn(row) => row,
        Classic::Dropped => {
            cx.skip(0x11, "no 1.14d overlay");
            return Ok(());
        }
        Classic::Unknown => {
            cx.skip(0x11, "an overlay the realm's table does not have");
            return Ok(());
        }
    };
    let Some(out) = wire::with(p, 6, &classic.to_le_bytes()) else {
        return Err(Fault::protocol("a short 0x11 message"));
    };
    cx.to_engine(&out)
}

fn npc_info(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    cx.to_engine(p)?;
    let (Some(kind), Some(count)) = (wire::u8_at(p, 1), wire::u8_at(p, 6)) else {
        return Ok(());
    };
    // Monster 0x27 allocates gpOverHeadStrc unless it is a single hover entry (menu 3, e.g. merc level-up).
    if kind == MONSTER && count < 8 && !(count == 1 && wire::u8_at(p, 8) == Some(3)) {
        cx.units.npc_text_ready = true;
    } else if kind != MONSTER && kind != OBJECT {
        cx.units.npc_text_ready = false;
    }
    Ok(())
}

fn quest_info(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    if wire::u8_at(p, 1) == Some(MONSTER) && (!cx.units.npc_text_ready || cx.units.own.is_none()) {
        cx.skip(0x28, "npc quest record without menu");
        let Some(out) = wire::with(p, 1, &[NO_NPC, 0, 0, 0, 0, 0]) else {
            return Err(Fault::protocol("a short 0x28 message"));
        };
        return cx.to_engine(&out);
    }
    cx.to_engine(p)
}

fn use_stackable(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let Some(skill) = wire::u16_at(p, 6) else {
        return Err(Fault::protocol("a short 0x3F message"));
    };
    if skill == u16::MAX {
        return cx.to_engine(p);
    }
    let classic = cx.tables.classic(Table::Skills, skill.into()).unwrap_or(0);
    let Some(out) = wire::with(p, 6, &classic.to_le_bytes()) else {
        return Err(Fault::protocol("a short 0x3F message"));
    };
    cx.to_engine(&out)
}

fn world_object(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let (Some(kind), Some(guid), Some(native_obj), Some(x), Some(y), Some(mode), Some(interact)) = (
        wire::u8_at(p, 1),
        wire::u32_at(p, 2),
        wire::u16_at(p, 6),
        wire::u16_at(p, 8),
        wire::u16_at(p, 10),
        wire::u8_at(p, 12),
        wire::u8_at(p, 13),
    ) else {
        return Err(Fault::protocol("a short 0x51 message"));
    };
    if kind != OBJECT {
        cx.skip(0x51, "scmd.unit_type");
        return Ok(());
    }
    let classic = match cx.tables.maps().to_classic(Table::Objects, native_obj.into()) {
        Classic::Same(row) | Classic::StandIn(row) => row,
        Classic::Dropped => {
            if guid != u32::MAX && !cx.units.drop_object(guid) {
                return Err(Fault::protocol("too many objects"));
            }
            cx.skip(0x51, "no 1.14d object");
            return Ok(());
        }
        Classic::Unknown => {
            if guid != u32::MAX && !cx.units.drop_object(guid) {
                return Err(Fault::protocol("too many objects"));
            }
            cx.skip(0x51, "an object the realm's table does not have");
            return Ok(());
        }
    };
    if !object_has_mode(cx, classic, mode) {
        cx.skip(0x51, "an object mode 1.14d does not have");
        return Ok(());
    }
    if guid == u32::MAX || (x == 0 && y == 0) {
        return cx.to_engine(p);
    }
    if !cx.units.add_object(guid, classic) {
        return Err(Fault::protocol("too many objects"));
    }
    let mut out = p.to_vec();
    let Some(dst) = out.get_mut(6..8) else {
        return Err(Fault::protocol("a short 0x51 message"));
    };
    dst.copy_from_slice(&classic.to_le_bytes());
    if is_portal(classic) {
        if u16::from(interact) == AREA_COLOSSAL_SUMMIT {
            if !cx.units.close_portal(guid) {
                return Err(Fault::protocol("too many portals"));
            }
            if let Some(slot) = out.get_mut(13) {
                *slot = 0;
            }
        } else {
            cx.units.open_portal(guid);
        }
    }
    cx.to_engine(&out)
}

fn create_player(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let (Some(guid), Some(native_class)) = (wire::u32_at(p, 1), wire::u8_at(p, 5)) else {
        return Err(Fault::protocol("a short 0x59 message"));
    };
    if !wire::player_name_ends(p) {
        cx.skip(0x59, "scmd.text");
        return Ok(());
    }
    let classic = match cx.tables.maps().to_classic(Table::CharStats, native_class.into()) {
        Classic::Same(row) | Classic::StandIn(row) => row,
        Classic::Dropped => {
            cx.skip(0x59, "no 1.14d class");
            return Ok(());
        }
        Classic::Unknown => {
            cx.skip(0x59, "a class the realm's table does not have");
            return Ok(());
        }
    };
    let Ok(class_byte) = u8::try_from(classic) else {
        cx.skip(0x59, "no 1.14d class");
        return Ok(());
    };
    let Some(out) = wire::with(p, 5, &[class_byte]) else {
        return Err(Fault::protocol("a short 0x59 message"));
    };
    if guid != u32::MAX && cx.units.own != Some(guid) && !cx.units.add_player(guid, native_class) {
        return Err(Fault::protocol("too many players"));
    }
    cx.to_engine(&out)
}

fn game_event(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let Some(event_type) = wire::u8_at(p, 1) else {
        return Err(Fault::protocol("a short 0x5A message"));
    };
    if event_type >= 0x13 {
        cx.skip(0x5A, "event type 0x13 or above");
        return Ok(());
    }
    if !wire::event_names_end(p) {
        cx.skip(0x5A, "scmd.text");
        return Ok(());
    }
    if event_type != 6 {
        return cx.to_engine(p);
    }
    let (Some(param), Some(param_byte)) = (wire::u32_at(p, 3), wire::u8_at(p, 7)) else {
        return Err(Fault::protocol("a short 0x5A message"));
    };
    match param_byte {
        MONSTER => {
            if param == u32::MAX {
                return cx.to_engine(p);
            }
            match cx.tables.maps().to_classic(Table::MonStats, param) {
                Classic::Same(row) | Classic::StandIn(row) => {
                    let Some(out) = wire::with(p, 3, &u32::from(row).to_le_bytes()) else {
                        return Err(Fault::protocol("a short 0x5A message"));
                    };
                    cx.to_engine(&out)
                }
                Classic::Dropped | Classic::Unknown => {
                    cx.skip(0x5A, "unmapped killer monster");
                    let out = clear_slain_killer(p)?;
                    cx.to_engine(&out)
                }
            }
        }
        OBJECT => match cx.tables.maps().to_classic(Table::Objects, param) {
            Classic::Same(row) | Classic::StandIn(row) => {
                let Some(out) = wire::with(p, 3, &u32::from(row).to_le_bytes()) else {
                    return Err(Fault::protocol("a short 0x5A message"));
                };
                cx.to_engine(&out)
            }
            Classic::Dropped | Classic::Unknown => {
                cx.skip(0x5A, "unmapped killer object");
                let out = clear_slain_killer(p)?;
                cx.to_engine(&out)
            }
        },
        _ => cx.to_engine(p),
    }
}

/// Turns an unmapped slain killer into param_byte 0 with an empty killer name ("was slain").
fn clear_slain_killer(p: &[u8]) -> Result<Vec<u8>, Fault> {
    let mut out = p.to_vec();
    out.get_mut(3..7).ok_or(Fault::protocol("a short 0x5A message"))?.copy_from_slice(&0u32.to_le_bytes());
    *out.get_mut(7).ok_or(Fault::protocol("a short 0x5A message"))? = 0;
    out.get_mut(24..40).ok_or(Fault::protocol("a short 0x5A message"))?.fill(0);
    Ok(out)
}

fn player_joined(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    if !valid_0x5b_texts(p) {
        cx.skip(0x5B, "scmd.size");
        return Ok(());
    }
    let (Some(guid), Some(native_class)) = (wire::u32_at(p, 3), wire::u8_at(p, 7)) else {
        return Err(Fault::protocol("a short 0x5B message"));
    };
    let classic = match cx.tables.maps().to_classic(Table::CharStats, native_class.into()) {
        Classic::Same(row) | Classic::StandIn(row) => row,
        Classic::Dropped => {
            cx.skip(0x5B, "no 1.14d class");
            return Ok(());
        }
        Classic::Unknown => {
            cx.skip(0x5B, "a class the realm's table does not have");
            return Ok(());
        }
    };
    let Ok(class_byte) = u8::try_from(classic) else {
        cx.skip(0x5B, "no 1.14d class");
        return Ok(());
    };
    let Some(out) = wire::with(p, 7, &[class_byte]) else {
        return Err(Fault::protocol("a short 0x5B message"));
    };
    if guid != u32::MAX && !cx.units.add_player(guid, native_class) {
        return Err(Fault::protocol("too many players"));
    }
    cx.to_engine(&out)
}

fn valid_0x5b_texts(p: &[u8]) -> bool {
    let Some(size) = wire::u16_at(p, 1).map(usize::from) else {
        return false;
    };
    if size < 36 || size != p.len() {
        return false;
    }
    let Some(name) = p.get(8..24) else {
        return false;
    };
    if !name.contains(&0) {
        return false;
    }
    let Some(texts) = p.get(34..size) else {
        return false;
    };
    let Some(tag_len) = texts.iter().position(|&b| b == 0) else {
        return false;
    };
    let Some(after_tag) = texts.get(tag_len + 1..) else {
        return false;
    };
    let Some(guild_len) = after_tag.iter().position(|&b| b == 0) else {
        return false;
    };
    tag_len <= GUILD_TAG_MAX && guild_len <= GUILD_NAME_MAX
}

fn player_left(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    if let Some(guid) = wire::u32_at(p, 1) {
        cx.units.left(guid);
    }
    cx.to_engine(p)
}

fn quest_item_state(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    if wire::u8_at(p, 1) == Some(0x21) && wire::u8_at(p, 2) == Some(0x10) {
        let Some(sound) = wire::u16_at(p, 4) else {
            return Err(Fault::protocol("a short 0x5D message"));
        };
        let classic = match cx.tables.maps().to_classic(Table::Sounds, sound.into()) {
            Classic::Same(row) | Classic::StandIn(row) => row,
            Classic::Dropped => {
                cx.skip(0x5D, "no 1.14d sound");
                return Ok(());
            }
            Classic::Unknown => {
                cx.skip(0x5D, "a sound the realm's table does not have");
                return Ok(());
            }
        };
        let Some(out) = wire::with(p, 4, &classic.to_le_bytes()) else {
            return Err(Fault::protocol("a short 0x5D message"));
        };
        return cx.to_engine(&out);
    }
    cx.to_engine(p)
}

fn town_portal_state(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let (Some(area), Some(guid)) = (wire::u8_at(p, 2), wire::u32_at(p, 3)) else {
        return Err(Fault::protocol("a short 0x60 message"));
    };
    if cx.units.is_dropped_object(guid) {
        cx.skip(0x60, "portal for a dropped object");
        return Ok(());
    }
    if u16::from(area) == AREA_COLOSSAL_SUMMIT {
        if !cx.units.close_portal(guid) {
            return Err(Fault::protocol("too many portals"));
        }
        cx.skip(0x60, "portal to area 137");
        return Ok(());
    }
    if let Some(class) = cx.units.object(guid)
        && !is_portal(class)
    {
        cx.skip(0x60, "scmd.portal");
        return Ok(());
    }
    cx.units.open_portal(guid);
    cx.to_engine(p)
}

fn ally_party_info(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    if wire::u16_at(p, 8) == Some(AREA_COLOSSAL_SUMMIT) {
        let Some(out) = wire::with(p, 8, &AREA_ARREAT_SUMMIT.to_le_bytes()) else {
            return Err(Fault::protocol("a short 0x7F message"));
        };
        return cx.to_engine(&out);
    }
    cx.to_engine(p)
}

fn portal_owner(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let (Some(portal), Some(target)) = (wire::u32_at(p, 21), wire::u32_at(p, 25)) else {
        return Err(Fault::protocol("a short 0x82 message"));
    };
    if cx.units.is_dropped_object(portal) || cx.units.is_dropped_object(target) {
        cx.skip(0x82, "portal owner for a dropped object");
        return Ok(());
    }
    cx.to_engine(p)
}

fn object_has_mode(cx: &Cx<'_>, class: u16, mode: u8) -> bool {
    mode < 8 && cx.tables.engine().objects.get(usize::from(class)).is_some_and(|&mask| (mask >> mode) & 1 != 0)
}

const fn is_portal(class: u16) -> bool {
    class == PORTAL_BLUE || class == PORTAL_RED
}
