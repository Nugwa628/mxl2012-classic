//! Generates seed corpus files for fuzz target `stream` using d2-gs encoders, outside the repo.
//! Usage: fuzz_seeds <out-dir>
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::env;
use std::error::Error;
use std::fs;
use std::path::Path;
use std::sync::Arc;

use d2_gs::d2gs_messages::{ClientMessage as GsClientMessage, ServerMessage as GsServerMessage, c2s, s2c};
use d2_gs::item_commands::{ItemGuid, encode_item_stat_for_profile};
use d2_gs::monsters::{
    AssignBits, AssignStop, AssignTables, MonsterClassId, SentStat, SuperUniqueId, UniqueInfo, encode_assign_bits,
};
use d2_gs::unit_states::{SendWidth, StateMessage, StateStat};
use d2_tables::DataProfile;
use xplay_core::maps::{MapBundle, Table};
use xplay_world::tables::{SkillRow, StatRow};
use xplay_world::{EngineTables, Tables};

const WITH_PARAM: [usize; 4] = [83, 98, 151, 188];

struct Seed(Vec<u8>);

impl Seed {
    fn new() -> Self {
        Self(Vec::new())
    }

    fn push(&mut self, tag: u8, payload: &[u8]) {
        if let Ok(len) = u8::try_from(payload.len()) {
            self.0.push(tag);
            self.0.push(len);
            self.0.extend_from_slice(payload);
        }
    }

    fn server(&mut self, raw: &[u8]) {
        self.push(0, raw);
    }

    fn wide(&mut self, payload: &[u8]) {
        self.push(2, payload);
    }

    fn client(&mut self, raw: &[u8]) {
        self.push(3, raw);
    }

    fn write(self, dir: &Path, name: &str) -> Result<(), Box<dyn Error>> {
        fs::write(dir.join(name), self.0)?;
        Ok(())
    }
}

struct NativeAssign<'a> {
    tables: &'a Tables,
}

impl AssignTables for NativeAssign<'_> {
    fn comp_info(&self, class: MonsterClassId, component: usize) -> Option<u32> {
        let look = self.tables.native_look(class.0)?;
        Some(u32::from(*look.get(component)?))
    }

    fn stat_send_bits(&self, stat: u16) -> Option<(u8, u8)> {
        let w = self.tables.native_width(stat)?;
        Some((w.param_bits, w.bits))
    }
}

fn made_up_tables() -> Result<Tables, Box<dyn Error>> {
    let maps = Arc::new(MapBundle::median()?);
    let rows = |table| maps.classic_rows(table);
    let engine = EngineTables {
        stats: (0..rows(Table::ItemStatCost))
            .map(|n| StatRow {
                send: match n {
                    350 => SendWidth { bits: 10, param_bits: 0, signed: false },
                    355 => SendWidth { bits: 16, param_bits: 0, signed: false },
                    _ => SendWidth {
                        bits: 1 + (n % 32) as u8,
                        param_bits: if n % 5 == 0 || WITH_PARAM.contains(&n) { 16 } else { 0 },
                        signed: n % 3 == 0,
                    },
                },
                encode: [20, 25, 30].iter().position(|&stat| stat == n).map_or(0, |at| at as u8 + 1),
            })
            .collect(),
        monsters: (0..rows(Table::MonStats)).map(|n| (n % rows(Table::MonStats2)) as u16).collect(),
        looks: (0..rows(Table::MonStats2)).map(|n| std::array::from_fn(|c| ((n + c) % 9) as u8)).collect(),
        skills: (0..rows(Table::Skills))
            .map(|n| SkillRow { anim: (n % 20) as u8, charges: n % 7 == 0, starts: n % 2 == 0 })
            .collect(),
        objects: vec![0xFF; rows(Table::Objects)],
        item_states: (0..rows(Table::States)).map(|n| n % 2 == 0).collect(),
        max_levels: vec![150; rows(Table::CharStats)],
    };
    Ok(Tables::new(maps, engine)?)
}

fn main() -> Result<(), Box<dyn Error>> {
    let args: Vec<String> = env::args().collect();
    let out_dir = Path::new(args.get(1).ok_or("usage: fuzz_seeds <out-dir>")?);
    fs::create_dir_all(out_dir)?;
    let tables = made_up_tables()?;
    let assign = NativeAssign { tables: &tables };
    let native_width = |s: u16| tables.native_width(s);

    // Seed 1: handshake, player lifecycle, portals, and reset.
    let mut s1 = Seed::new();
    s1.server(&[0xAF, 1]);
    s1.server(&GsServerMessage::GameLoading(s2c::GameLoading {}).encode());
    s1.server(&GsServerMessage::GameHandshake(s2c::GameHandshake { unit_type: 0, unit_id: 1 }).encode());
    s1.server(&GsServerMessage::LoadComplete(s2c::LoadComplete {}).encode());
    s1.server(
        &GsServerMessage::WorldObject(s2c::WorldObject {
            unit_type: 2,
            unit_id: 20,
            object: 0x3B,
            x: 100,
            y: 100,
            object_param: 1,
            interact_type: 137,
        })
        .encode(),
    );
    s1.client(&GsClientMessage::Interact(c2s::Interact { unit_type: 2, unit_id: 20 }).encode());
    s1.server(&GsServerMessage::RemoveUnit(s2c::RemoveUnit { unit_type: 2, unit_id: 20 }).encode());
    s1.server(&[0xB0]);
    s1.write(out_dir, "01_lifecycle.bin")?;

    // Seed 2: monsters via encode_assign_bits (plain, superunique, Warlock pet stand-in, empty stats with padding).
    let mut s2 = Seed::new();
    s2.server(&GsServerMessage::GameHandshake(s2c::GameHandshake { unit_type: 0, unit_id: 1 }).encode());
    for (guid, class, su, stats) in [
        (10u32, 0u16, None, vec![SentStat { stat: 0, param: 0, value: 1 }]),
        (11, 743, Some(SuperUniqueId(0)), Vec::new()),
        (12, 1042, None, Vec::new()),
    ] {
        let comp = tables.native_look(class).map(|l| l.map(|v| v.saturating_sub(1)));
        let unique =
            su.map(|id| UniqueInfo { superunique: true, superunique_id: Some(id), name_seed: 7, ..UniqueInfo::default() });
        let bits = AssignBits {
            mode: 1,
            components: comp,
            unique,
            stored_owner: None,
            padding_bits: u32::from(stats.is_empty()),
            stats,
            stop: AssignStop::Complete,
        };
        if let Ok(encoded) = encode_assign_bits(MonsterClassId(class), &bits, Some(&assign)) {
            let pkt = GsServerMessage::AssignNpc(s2c::AssignNpc {
                unit_id: guid,
                class_id: class,
                x: 100,
                y: 100,
                life: 128,
                bits: encoded,
            })
            .encode();
            s2.server(&pkt);
        }
    }
    s2.server(&[0xAC, 0x01, 0x00, 0x00, 0x00, 0x12, 0x04, 0x64, 0x00, 0xC8, 0x00, 0x80, 0x0F, 0x01, 0x00]);
    s2.write(out_dir, "02_monsters.bin")?;

    // Seed 3: states (0xA7..0xAA) and wide states (0xEC ch 65535), including stats 350 and 355.
    let mut s3 = Seed::new();
    s3.server(&GsServerMessage::GameHandshake(s2c::GameHandshake { unit_type: 0, unit_id: 1 }).encode());
    for msg in [
        StateMessage::On { unit_type: 1, unit_id: 10, state: 2 },
        StateMessage::Set {
            unit_type: 0,
            unit_id: 1,
            state: 3,
            stats: vec![StateStat { stat: 350, param: 0, value: 429 }, StateStat { stat: 0, param: 0, value: 5 }],
        },
        StateMessage::Set { unit_type: 1, unit_id: 10, state: 142, stats: vec![StateStat { stat: 355, param: 0, value: 743 }] },
        StateMessage::Off { unit_type: 1, unit_id: 10, state: 2 },
        StateMessage::All {
            unit_type: 1,
            unit_id: 10,
            states: vec![(1, None), (2, Some(vec![StateStat { stat: 0, param: 0, value: 1 }]))],
        },
        StateMessage::On { unit_type: 1, unit_id: 10, state: 260 },
        StateMessage::Set { unit_type: 1, unit_id: 10, state: 260, stats: vec![StateStat { stat: 350, param: 0, value: 421 }] },
        StateMessage::Off { unit_type: 1, unit_id: 10, state: 260 },
    ] {
        if let Ok(raw) = msg.encode_for_profile(DataProfile::D2r34Extended, native_width) {
            if raw.first() == Some(&0xEC) {
                if let Some(payload) = raw.get(5..) {
                    s3.wide(payload);
                }
            } else {
                s3.server(&raw);
            }
        }
    }
    s3.write(out_dir, "03_states.bin")?;

    // Seed 4: stats (0x1D..0x20, 0x3E), skills & stand-in casts, missiles, and C2S commands.
    let mut s4 = Seed::new();
    s4.server(&GsServerMessage::GameHandshake(s2c::GameHandshake { unit_type: 0, unit_id: 1 }).encode());
    s4.server(&[0x1D, 0x00, 0x00, 0x05]);
    s4.server(&[0x1E, 0x7A, 0x01, 0x10, 0x00]);
    s4.server(&[0x1F, 0x0C, 0x00, 0x32, 0x00, 0x00, 0x00]);
    s4.server(&[0x20, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00]);
    if let Some(p3e) = encode_item_stat_for_profile(ItemGuid(30), true, 0, 12, 0, DataProfile::D2r34Extended) {
        s4.server(&p3e);
    }
    let mut cast = [0u8; 16];
    cast[0] = 0x4C;
    cast[1] = 1;
    cast[2..6].copy_from_slice(&15u32.to_le_bytes());
    cast[6..8].copy_from_slice(&421u16.to_le_bytes());
    cast[8] = 1;
    cast[10..14].copy_from_slice(&1u32.to_le_bytes());
    s4.server(&cast);
    let mut msl = [0u8; 32];
    msl[0] = 0x73;
    msl[5..7].copy_from_slice(&686u16.to_le_bytes());
    msl[26..30].copy_from_slice(&1u32.to_le_bytes());
    msl[30] = 1;
    s4.server(&msl);
    s4.client(&GsClientMessage::NpcCancel(c2s::NpcCancel { unit_type: 1, unit_id: 10 }).encode());
    s4.client(&[0x3B, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF]);
    s4.client(&[0x3C, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF]);
    s4.write(out_dir, "04_stats_skills_client.bin")?;

    println!("wrote 4 fuzz seed files to {}", out_dir.display());
    Ok(())
}
