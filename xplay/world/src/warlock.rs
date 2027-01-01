//! Warlock events (0xE1 roster and 0xE2 skill success) on local channel 12.
// SPDX-License-Identifier: AGPL-3.0-or-later

use d2_gs::d2r::{Event, WARLOCK_SKILL_SUCCESS, WARLOCK_STATE, WarlockMinion};
use xplay_core::maps::Table;
use xplay_core::translate::Fault;

use crate::world::Cx;

const WIDE_STATE_MIN: usize = 255;
const MAX_ROSTER_PER_FRAME: usize = 24;
const ROSTER_HEAD_LEN: usize = 7;
const ROSTER_ENTRY_LEN: usize = 10;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct ClassicMinion {
    unit_id: u32,
    monster: u16,
    skill: u16,
    level: u8,
    bound: bool,
}

fn has_warlock(cx: &Cx<'_>) -> bool {
    cx.tables.maps().classic_rows(Table::States) > WIDE_STATE_MIN
}

pub(crate) fn server(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let id = p.first().copied().unwrap_or(0);
    if !has_warlock(cx) {
        cx.skip(id, "no 1.14d form");
        return Ok(());
    }
    let event = Event::decode(p).map_err(|_| Fault::protocol("a warlock event that can't be read"))?;
    match event {
        Event::WarlockState(state) => roster(cx, state.owner_id, &state.minions),
        Event::WarlockSkillSuccess { owner_id, skill_id, serial, target_id } => {
            skill_success(cx, owner_id, skill_id, serial, target_id)
        }
        _ => Err(Fault::protocol("an unexpected warlock event")),
    }
}

fn roster(cx: &mut Cx<'_>, owner_id: u32, minions: &[WarlockMinion]) -> Result<(), Fault> {
    let mut entries = Vec::with_capacity(minions.len());
    for minion in minions {
        let monster = match cx.tables.shown(Table::MonStats, u32::from(minion.class_id)) {
            Ok(row) => row,
            Err(why) => {
                cx.skip(WARLOCK_STATE, why);
                continue;
            }
        };
        let skill = match cx.tables.exact(Table::Skills, u32::from(minion.skill_id)) {
            Ok(row) => row,
            Err(why) => {
                cx.skip(WARLOCK_STATE, why);
                continue;
            }
        };
        entries.push(ClassicMinion {
            unit_id: minion.unit_id,
            monster,
            skill,
            level: minion.skill_level,
            bound: minion.bound,
        });
    }
    for payload in encode_roster_frames(owner_id, &entries) {
        cx.to_engine_mod(WARLOCK_STATE, &payload)?;
    }
    Ok(())
}

fn encode_roster_frames(owner_id: u32, entries: &[ClassicMinion]) -> Vec<Vec<u8>> {
    if entries.is_empty() {
        return vec![roster_payload(owner_id, &[], true, true)];
    }
    let total = entries.len().div_ceil(MAX_ROSTER_PER_FRAME);
    entries
        .chunks(MAX_ROSTER_PER_FRAME)
        .enumerate()
        .map(|(index, chunk)| roster_payload(owner_id, chunk, index == 0, index + 1 == total))
        .collect()
}

fn roster_payload(owner_id: u32, chunk: &[ClassicMinion], first: bool, last: bool) -> Vec<u8> {
    let mut out = Vec::with_capacity(ROSTER_HEAD_LEN + chunk.len() * ROSTER_ENTRY_LEN);
    out.extend_from_slice(&owner_id.to_le_bytes());
    out.push(chunk.len() as u8);
    out.push(u8::from(first));
    out.push(u8::from(last));
    for entry in chunk {
        out.extend_from_slice(&entry.unit_id.to_le_bytes());
        out.extend_from_slice(&entry.monster.to_le_bytes());
        out.extend_from_slice(&entry.skill.to_le_bytes());
        out.push(entry.level);
        out.push(u8::from(entry.bound));
    }
    out
}

fn skill_success(cx: &mut Cx<'_>, owner_id: u32, skill_id: u16, serial: u32, target_id: u32) -> Result<(), Fault> {
    let skill = match cx.tables.exact(Table::Skills, u32::from(skill_id)) {
        Ok(row) => row,
        Err(why) => {
            cx.skip(WARLOCK_SKILL_SUCCESS, why);
            return Ok(());
        }
    };
    let mut payload = Vec::with_capacity(14);
    payload.extend_from_slice(&owner_id.to_le_bytes());
    payload.extend_from_slice(&skill.to_le_bytes());
    payload.extend_from_slice(&serial.to_le_bytes());
    payload.extend_from_slice(&target_id.to_le_bytes());
    cx.to_engine_mod(WARLOCK_SKILL_SUCCESS, &payload)
}

#[cfg(test)]
mod tests {
    #![allow(clippy::unwrap_used, clippy::indexing_slicing)]

    use std::sync::Arc;

    use d2_gs::unit_states::SendWidth;
    use xplay_core::abi::WARLOCK_MAX_PAYLOAD;
    use xplay_core::maps::{MapBundle, Table};

    use super::*;
    use crate::check::wrong_mod;
    use crate::tables::{EngineTables, SkillRow, StatRow, Tables};

    fn warlock_tables() -> Tables {
        let maps = Arc::new(MapBundle::median_warlock().unwrap());
        let rows = |table| maps.classic_rows(table);
        let engine = EngineTables {
            stats: vec![StatRow { send: SendWidth { bits: 8, param_bits: 0, signed: false }, encode: 0 }; rows(Table::ItemStatCost)],
            monsters: vec![0; rows(Table::MonStats)],
            looks: vec![[0; 16]; rows(Table::MonStats2)],
            skills: vec![SkillRow { anim: 1, charges: false, starts: true }; rows(Table::Skills)],
            objects: vec![0xFF; rows(Table::Objects)],
            item_states: vec![true; rows(Table::States)],
            max_levels: vec![150; rows(Table::CharStats)],
        };
        Tables::new(maps, engine).unwrap()
    }

    #[test]
    fn roster_chunking_handles_zero_24_25_and_255_pets() {
        let tables = warlock_tables();
        let owner = 0x1234_5678;
        let make = |n: usize| -> Vec<ClassicMinion> {
            (0..n)
                .map(|i| ClassicMinion {
                    unit_id: 100 + i as u32,
                    monster: 1822 + (i % 3) as u16,
                    skill: 1038 + (i % 4) as u16,
                    level: 1 + (i % 20) as u8,
                    bound: i % 5 == 0,
                })
                .collect()
        };

        for (total, want_frames) in [(0, 1), (24, 1), (25, 2), (255, 11)] {
            let entries = make(total);
            let frames = encode_roster_frames(owner, &entries);
            assert_eq!(frames.len(), want_frames, "total={total}");

            let mut decoded = Vec::new();
            for (idx, payload) in frames.iter().enumerate() {
                assert!(payload.len() < WARLOCK_MAX_PAYLOAD, "total={total} idx={idx}");
                assert_eq!(wrong_mod(WARLOCK_STATE, payload, &tables), None, "total={total} idx={idx}");
                assert_eq!(u32::from_le_bytes(payload[0..4].try_into().unwrap()), owner);
                let count = usize::from(payload[4]);
                assert_eq!(payload[5], u8::from(idx == 0), "first flag total={total} idx={idx}");
                assert_eq!(payload[6], u8::from(idx + 1 == want_frames), "last flag total={total} idx={idx}");
                assert_eq!(payload.len(), ROSTER_HEAD_LEN + count * ROSTER_ENTRY_LEN);
                for j in 0..count {
                    let at = ROSTER_HEAD_LEN + j * ROSTER_ENTRY_LEN;
                    decoded.push(ClassicMinion {
                        unit_id: u32::from_le_bytes(payload[at..at + 4].try_into().unwrap()),
                        monster: u16::from_le_bytes(payload[at + 4..at + 6].try_into().unwrap()),
                        skill: u16::from_le_bytes(payload[at + 6..at + 8].try_into().unwrap()),
                        level: payload[at + 8],
                        bound: payload[at + 9] != 0,
                    });
                }
            }
            assert_eq!(decoded, entries, "total={total}");
        }
    }
}
