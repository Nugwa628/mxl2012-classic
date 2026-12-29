//! Messages of the engine for the server.
// SPDX-License-Identifier: AGPL-3.0-or-later

use d2_gs::d2gs_send::{ChatStart, chat_start};
use xplay_core::maps::Table;
use xplay_core::translate::Fault;

use crate::units::OBJECT;
use crate::wire;
use crate::world::Cx;

const JOIN_VERSION: u32 = 14;
const JOIN_PRODUCT: u32 = 0xED5F_CC50;
const JOIN_CONSTANT: u32 = 0x91A5_19B6;
const AREA_COLOSSAL_SUMMIT: u32 = 137;
const HOTKEY_CLEAR: u16 = 0x7FFF;
const CHAT_SYSTEM: u8 = 0x04;
const CHAT_SUBTYPE_STANDARD: u8 = 0x02;
const CHAT_COLOR_SYSTEM: u8 = 0x04;
const AREA_137_NOTICE: &[u8] = b"This area exists only in Diablo II: Resurrected.";

pub(crate) fn message(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let Some(&id) = p.first() else {
        return Ok(());
    };
    match id {
        0x13 => interact(cx, p),
        0x14 | 0x15 => chat(cx, id, p),
        0x18 => item_to_buffer(cx, p),
        0x30 => {
            cx.units.npc_text_ready = false;
            cx.to_server(p)
        }
        0x32 => npc_buy(cx, p),
        0x3B => remap_u16(cx, id, p, Table::Skills, "no native skill"),
        0x3C => remap_u16(cx, id, p, Table::Skills, "no native skill"),
        0x49 => waypoint(cx, p),
        0x4D => remap_u16(cx, id, p, Table::MonStats, "no native monster"),
        0x4F => ui_button(cx, p),
        0x51 => bind_hotkey(cx, p),
        0x62 => resurrect_merc(cx, p),
        0x68 => join_game(cx, p),
        0x6D => ping(cx, p),
        _ => cx.to_server(p),
    }
}

fn interact(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let (Some(unit_type), Some(unit_id)) = (wire::u32_at(p, 1), wire::u32_at(p, 5)) else {
        cx.skip(0x13, "a short interact message");
        return Ok(());
    };
    if unit_type == u32::from(OBJECT) && cx.units.is_closed_portal(unit_id) {
        cx.skip(0x13, "portal to area 137");
        if let Ok(notice) = system_notice(AREA_137_NOTICE) {
            cx.to_engine(&notice)?;
        }
        return Ok(());
    }
    cx.to_server(p)
}

fn chat(cx: &mut Cx<'_>, id: u8, p: &[u8]) -> Result<(), Fault> {
    let Some(rest) = p.get(3..) else {
        cx.skip(id, "a short chat message");
        return Ok(());
    };
    let Some(msg_end) = rest.iter().position(|&b| b == 0) else {
        cx.skip(id, "unterminated chat text");
        return Ok(());
    };
    let Some(message) = rest.get(..msg_end) else {
        return Ok(());
    };
    let Some(after_msg) = rest.get(msg_end + 1..) else {
        cx.skip(id, "missing chat target");
        return Ok(());
    };
    let Some(target_end) = after_msg.iter().position(|&b| b == 0) else {
        cx.skip(id, "unterminated chat target");
        return Ok(());
    };
    let Some(target) = after_msg.get(..target_end) else {
        return Ok(());
    };
    if message.len() > 255 || target.len() > 255 || message.contains(&0xFF) || target.contains(&0xFF) {
        cx.skip(id, "chat text with 0xFF or over 255 bytes");
        return Ok(());
    }
    if id == 0x15 && target.is_empty() && starts_with_players(message) {
        cx.skip(0x15, "public /players command");
        return Ok(());
    }
    cx.to_server(p)
}

fn starts_with_players(message: &[u8]) -> bool {
    let trimmed = match std::str::from_utf8(message) {
        Ok(text) => text.trim_start().as_bytes(),
        Err(_) => message.trim_ascii_start(),
    };
    trimmed.get(..8).is_some_and(|head| head.eq_ignore_ascii_case(b"/players"))
}

fn item_to_buffer(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    match wire::u32_at(p, 13) {
        Some(0 | 2 | 3 | 4) => cx.to_server(p),
        _ => {
            cx.skip(0x18, "disallowed inventory page");
            Ok(())
        }
    }
}

fn npc_buy(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    match wire::u16_at(p, 9) {
        Some(0 | 2) => cx.to_server(p),
        _ => {
            cx.skip(0x32, "disallowed purchase type");
            Ok(())
        }
    }
}

fn waypoint(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    if wire::u32_at(p, 5) == Some(AREA_COLOSSAL_SUMMIT) {
        cx.skip(0x49, "area 137 waypoint");
        return Ok(());
    }
    cx.to_server(p)
}

fn ui_button(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    match wire::u16_at(p, 1) {
        Some(2 | 3 | 4 | 7 | 8 | 0x12 | 0x13 | 0x14 | 0x17 | 0x18) => cx.to_server(p),
        Some(0x100..=0x107) => {
            cx.skip(0x4F, "offline stash button");
            Ok(())
        }
        _ => {
            cx.skip(0x4F, "unknown button");
            Ok(())
        }
    }
}

fn resurrect_merc(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    if !cx.units.own_merc_dead() {
        cx.skip(0x62, "mercenary is not dead");
        return Ok(());
    }
    if !cx.units.ask_revive() {
        cx.skip(0x62, "asked already");
        return Ok(());
    }
    cx.to_server(p)
}

fn ping(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let Some(out) = wire::with(p, 9, &0u32.to_le_bytes()) else {
        cx.skip(0x6D, "a short ping");
        return Ok(());
    };
    cx.to_server(&out)
}

fn remap_u16(cx: &mut Cx<'_>, id: u8, p: &[u8], table: Table, why: &'static str) -> Result<(), Fault> {
    let Some(classic) = wire::u16_at(p, 1) else {
        cx.skip(id, why);
        return Ok(());
    };
    let Some(native) = cx.tables.native(table, classic.into()) else {
        cx.skip(id, why);
        return Ok(());
    };
    let Some(out) = wire::with(p, 1, &native.to_le_bytes()) else {
        cx.skip(id, why);
        return Ok(());
    };
    cx.to_server(&out)
}

fn bind_hotkey(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let Some(word) = wire::u16_at(p, 1) else {
        cx.skip(0x51, "no native skill");
        return Ok(());
    };
    let skill = word & HOTKEY_CLEAR;
    let hand = word & !HOTKEY_CLEAR;
    if skill == HOTKEY_CLEAR {
        return cx.to_server(p);
    }
    let Some(native) = cx.tables.native(Table::Skills, skill.into()).filter(|&n| n < HOTKEY_CLEAR) else {
        cx.skip(0x51, "no native skill");
        return Ok(());
    };
    let Some(out) = wire::with(p, 1, &(native | hand).to_le_bytes()) else {
        cx.skip(0x51, "no native skill");
        return Ok(());
    };
    cx.to_server(&out)
}

fn join_game(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let Some(locale) = wire::u8_at(p, 20) else {
        cx.skip(0x68, "a short join message");
        return Ok(());
    };
    let mut out = Vec::with_capacity(37);
    out.push(0x68);
    out.extend_from_slice(&cx.join.token.to_le_bytes());
    out.extend_from_slice(&cx.join.game_id.to_le_bytes());
    out.push(cx.join.class_id);
    out.extend_from_slice(&JOIN_VERSION.to_le_bytes());
    out.extend_from_slice(&JOIN_PRODUCT.to_le_bytes());
    out.extend_from_slice(&JOIN_CONSTANT.to_le_bytes());
    out.push(locale);
    out.extend_from_slice(&cx.join.name);
    cx.to_server(&out)
}

fn system_notice(message: &[u8]) -> Result<Vec<u8>, d2_gs::d2gs_send::Halt> {
    chat_start(&ChatStart {
        message_type: CHAT_SYSTEM,
        language: 0,
        sub_type: CHAT_SUBTYPE_STANDARD,
        guid: 0,
        message_color: CHAT_COLOR_SYSTEM,
        color: 0,
        name: b"",
        message,
    })
}
