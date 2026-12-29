//! Proofs against real D2R and 1.14d tab-separated tables. Reads both folders independently of src/native.rs and compares
//! translated outputs by row names in the tables, consulting median.map only for declared stand-ins.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::Arc;

use common::{JOIN, NoItems};
use d2_gs::d2gs_messages::{ServerMessage as GsServerMessage, s2c};
use d2_gs::item_commands::{ItemGuid, encode_item_stat_for_profile, parse_item_stat_for_profile};
use d2_gs::monsters::{
    AssignBits, AssignStop, AssignTables, MonsterClassId, SuperUniqueId, UniqueInfo, component_bits, decode_assign_bits,
    encode_assign_bits,
};
use d2_gs::unit_states::{SendWidth, StateMessage, StateStat, decode_state_message_for_profile};
use d2_tables::DataProfile;
use xplay_core::maps::{Classic, MapBundle, Table};
use xplay_core::translate::{ModChannel, Output, ServerMessage, Translator};
use xplay_world::tables::{SkillRow, StatRow};
use xplay_world::{EngineTables, Tables, World};

const PARTS: [&str; 16] =
    ["hdv", "trv", "lgv", "rav", "lav", "rhv", "lhv", "shv", "s1v", "s2v", "s3v", "s4v", "s5v", "s6v", "s7v", "s8v"];
const NO_LOOK: u16 = 0xFFFF;

struct Tsv {
    headers: HashMap<String, usize>,
    rows: Vec<Vec<String>>,
}

impl Tsv {
    fn load(dir: &Path, stem: &str) -> Self {
        let target = format!("{stem}.txt");
        let path = fs::read_dir(dir)
            .expect("read tables dir")
            .filter_map(Result::ok)
            .map(|e| e.path())
            .find(|p| p.file_name().and_then(|n| n.to_str()).is_some_and(|n| n.eq_ignore_ascii_case(&target)))
            .unwrap_or_else(|| panic!("missing {target} in {}", dir.display()));
        let raw = fs::read(&path).expect("read table file");
        let text: String = raw.into_iter().map(char::from).collect();
        let mut lines = text.split('\n').map(|l| l.trim_end_matches('\r'));
        let head = lines.next().expect("header line");
        let mut headers = HashMap::new();
        for (i, name) in head.split('\t').enumerate() {
            headers.entry(name.trim().to_ascii_lowercase()).or_insert(i);
        }
        let mut rows = Vec::new();
        for line in lines {
            if line.trim().is_empty() {
                continue;
            }
            let fields: Vec<String> = line.split('\t').map(str::to_owned).collect();
            if fields.first().map(String::as_str) == Some("Expansion") {
                continue;
            }
            rows.push(fields);
        }
        Self { headers, rows }
    }

    fn col(&self, name: &str) -> usize {
        *self.headers.get(&name.to_ascii_lowercase()).unwrap_or_else(|| panic!("missing column {name}"))
    }

    fn cell<'a>(&'a self, row: &'a [String], col: usize) -> &'a str {
        row.get(col).map(String::as_str).unwrap_or("").trim()
    }

    fn int(&self, row: &[String], col: usize) -> i32 {
        let s = self.cell(row, col);
        if s.is_empty() { 0 } else { s.parse::<i32>().unwrap_or(0) }
    }

    fn keys(&self, col_name: &str) -> Vec<String> {
        let col = self.col(col_name);
        self.rows.iter().map(|r| self.cell(r, col).to_owned()).collect()
    }
}

fn parse_components(tsv: &Tsv) -> Vec<[u8; 16]> {
    let cols: [usize; 16] = std::array::from_fn(|i| tsv.col(PARTS[i]));
    tsv.rows
        .iter()
        .map(|row| {
            std::array::from_fn(|c| {
                let s = tsv.cell(row, cols[c]).trim_matches('"');
                let n = s.split(',').map(str::trim).filter(|t| !t.is_empty() && t.len() <= 4).take(12).count();
                n as u8
            })
        })
        .collect()
}

fn link_monsters(monstats: &Tsv, monstats2: &Tsv) -> Vec<u16> {
    let id_col = monstats2.col("id");
    let mut index = HashMap::new();
    for (i, row) in monstats2.rows.iter().enumerate() {
        index.entry(monstats2.cell(row, id_col).to_ascii_lowercase()).or_insert(i as u16);
    }
    let ex_col = monstats.col("monstatsex");
    monstats
        .rows
        .iter()
        .map(|row| index.get(&monstats.cell(row, ex_col).to_ascii_lowercase()).copied().unwrap_or(NO_LOOK))
        .collect()
}

struct RealTables {
    maps: Arc<MapBundle>,
    tables: Arc<Tables>,
    native_stats: Vec<SendWidth>,
    native_monsters: Vec<u16>,
    native_looks: Vec<[u8; 16]>,
    native_keys: HashMap<Table, Vec<String>>,
    classic_keys: HashMap<Table, Vec<String>>,
}

impl RealTables {
    fn load() -> Self {
        let native_dir = PathBuf::from(std::env::var("XPLAY_NATIVE_TABLES").expect("set XPLAY_NATIVE_TABLES"));
        let classic_dir = PathBuf::from(std::env::var("XPLAY_CLASSIC_TABLES").expect("set XPLAY_CLASSIC_TABLES"));

        let c_stats = Tsv::load(&classic_dir, "itemstatcost");
        let c_mon = Tsv::load(&classic_dir, "monstats");
        let c_mon2 = Tsv::load(&classic_dir, "monstats2");
        let c_skills = Tsv::load(&classic_dir, "skills");
        let c_plrmode = Tsv::load(&classic_dir, "plrmode");
        let c_objects = Tsv::load(&classic_dir, "objects");
        let c_states = Tsv::load(&classic_dir, "states");
        let c_chars = Tsv::load(&classic_dir, "charstats");
        let c_exp = Tsv::load(&classic_dir, "experience");

        let sb = c_stats.col("send bits");
        let spb = c_stats.col("send param bits");
        let sgn = c_stats.col("signed");
        let enc = c_stats.col("encode");
        let stats: Vec<StatRow> = c_stats
            .rows
            .iter()
            .map(|r| StatRow {
                send: SendWidth {
                    bits: c_stats.int(r, sb) as u8,
                    param_bits: c_stats.int(r, spb) as u8,
                    signed: c_stats.int(r, sgn) != 0,
                },
                encode: c_stats.int(r, enc) as u8,
            })
            .collect();

        let looks = parse_components(&c_mon2);
        let monsters = link_monsters(&c_mon, &c_mon2);

        let pm_code = c_plrmode.col("code");
        let plrmodes: HashMap<String, u8> =
            c_plrmode.rows.iter().enumerate().map(|(i, r)| (c_plrmode.cell(r, pm_code).to_ascii_lowercase(), i as u8)).collect();
        let sk_anim = c_skills.col("anim");
        let sk_prog = c_skills.col("progressive");
        let sk_start = c_skills.col("itemcltcheckstart");
        let skills: Vec<SkillRow> = c_skills
            .rows
            .iter()
            .map(|r| SkillRow {
                anim: plrmodes.get(&c_skills.cell(r, sk_anim).to_ascii_lowercase()).copied().unwrap_or(0xFF),
                charges: c_skills.int(r, sk_prog) != 0,
                starts: c_skills.int(r, sk_start) != 0,
            })
            .collect();

        let mode_cols: [usize; 8] = std::array::from_fn(|m| c_objects.col(&format!("mode{m}")));
        let objects: Vec<u8> = c_objects
            .rows
            .iter()
            .map(|r| {
                let mut mask = 0u8;
                for (m, &col) in mode_cols.iter().enumerate() {
                    if c_objects.int(r, col) == 1 {
                        mask |= 1 << m;
                    }
                }
                mask
            })
            .collect();

        let st_set = c_states.col("setfunc");
        let st_rem = c_states.col("remfunc");
        let st_xfm = c_states.col("transform");
        let item_states: Vec<bool> = c_states
            .rows
            .iter()
            .map(|r| c_states.int(r, st_set) == 0 && c_states.int(r, st_rem) == 0 && c_states.int(r, st_xfm) == 0)
            .collect();

        let exp_row0 = c_exp.rows.first().expect("experience MaxLvl row");
        let class_col = c_chars.col("class");
        let max_levels: Vec<u8> =
            c_chars.rows.iter().map(|r| c_exp.int(exp_row0, c_exp.col(c_chars.cell(r, class_col))) as u8).collect();

        let engine = EngineTables { stats, monsters, looks, skills, objects, item_states, max_levels };
        let maps = Arc::new(MapBundle::median().expect("load median.map"));
        let tables = Arc::new(Tables::new(maps.clone(), engine).expect("Tables::new with real 1.14d tables"));

        let n_stats = Tsv::load(&native_dir, "itemstatcost");
        let n_sb = n_stats.col("send bits");
        let n_spb = n_stats.col("send param bits");
        let n_sgn = n_stats.col("signed");
        let native_stats: Vec<SendWidth> = n_stats
            .rows
            .iter()
            .map(|r| SendWidth {
                bits: n_stats.int(r, n_sb) as u8,
                param_bits: n_stats.int(r, n_spb) as u8,
                signed: n_stats.int(r, n_sgn) != 0,
            })
            .collect();
        let n_mon = Tsv::load(&native_dir, "monstats");
        let n_mon2 = Tsv::load(&native_dir, "monstats2");
        let native_looks = parse_components(&n_mon2);
        let native_monsters = link_monsters(&n_mon, &n_mon2);

        let key_specs: [(Table, &str, &str); 12] = [
            (Table::ItemStatCost, "itemstatcost", "stat"),
            (Table::States, "states", "state"),
            (Table::MonStats, "monstats", "id"),
            (Table::MonStats2, "monstats2", "id"),
            (Table::Skills, "skills", "skill"),
            (Table::Missiles, "missiles", "missile"),
            (Table::Objects, "objects", "name"),
            (Table::Overlay, "overlay", "overlay"),
            (Table::PetType, "pettype", "pet type"),
            (Table::SuperUniques, "superuniques", "superunique"),
            (Table::Sounds, "sounds", "sound"),
            (Table::CharStats, "charstats", "class"),
        ];
        let mut native_keys = HashMap::new();
        let mut classic_keys = HashMap::new();
        for (table, stem, col) in key_specs {
            native_keys.insert(table, Tsv::load(&native_dir, stem).keys(col));
            classic_keys.insert(table, Tsv::load(&classic_dir, stem).keys(col));
        }

        Self { maps, tables, native_stats, native_monsters, native_looks, native_keys, classic_keys }
    }

    fn same_key(&self, table: Table, native: usize, classic: usize) -> bool {
        let a = self.native_keys[&table][native].trim().to_ascii_lowercase();
        let b = self.classic_keys[&table][classic].trim().to_ascii_lowercase();
        if a == b {
            return true;
        }
        match table {
            Table::Objects => a.split_once(':').is_some_and(|(_, tail)| tail == b),
            Table::ItemStatCost => {
                // D2R truncates stat keys longer than 30 bytes to 24 chars + "_" + 5-hex hash.
                a.len() == 30
                    && b.len() > 24
                    && a.as_bytes()[24] == b'_'
                    && a.as_bytes()[..24] == b.as_bytes()[..24]
                    && a.as_bytes()[25..].iter().all(u8::is_ascii_hexdigit)
            }
            Table::Skills | Table::Missiles => {
                if a.len() == b.len() + 4
                    && a.starts_with(&b)
                    && a.as_bytes()[b.len()] == b'_'
                    && a.as_bytes()[b.len() + 1..].iter().all(u8::is_ascii_alphanumeric)
                {
                    return true;
                }
                if table == Table::Missiles && a.len() == b.len() && a.len() >= 12 {
                    let diffs = a.bytes().zip(b.bytes()).filter(|(x, y)| x != y).count();
                    return diffs <= 2 && a.as_bytes()[a.len() - 6..] == b.as_bytes()[b.len() - 6..];
                }
                false
            }
            _ => false,
        }
    }

    fn assert_mapped(&self, table: Table, native: u32, classic: u16, ctx: &str) {
        let n = native as usize;
        let c = classic as usize;
        assert!(c < self.classic_keys[&table].len(), "{ctx}: classic {c} out of bounds for {}", table.name());
        match self.maps.to_classic(table, native) {
            Classic::StandIn(expected) => assert_eq!(
                classic,
                expected,
                "{ctx}: {} native {n} stand-in mismatch (expected {expected}, got {classic})",
                table.name()
            ),
            Classic::Dropped | Classic::Unknown => panic!(
                "{ctx}: {} native {n} ({:?}) was dropped/unknown in map but emitted classic {c} ({:?})",
                table.name(),
                self.native_keys[&table][n],
                self.classic_keys[&table][c]
            ),
            Classic::Same(_) => assert!(
                self.same_key(table, n, c),
                "{ctx}: {} native {n} ({:?}) mapped to classic {c} ({:?}), names do not match",
                table.name(),
                self.native_keys[&table][n],
                self.classic_keys[&table][c]
            ),
        }
    }

    fn world(&self) -> World<NoItems> {
        World::new(self.tables.clone(), NoItems::default(), JOIN)
    }

    fn native_assign(&self) -> TableAssign<'_> {
        TableAssign { monsters: &self.native_monsters, looks: &self.native_looks, stats: &self.native_stats }
    }

    fn classic_assign(&self) -> ClassicAssign<'_> {
        ClassicAssign { engine: self.tables.engine() }
    }
}

struct TableAssign<'a> {
    monsters: &'a [u16],
    looks: &'a [[u8; 16]],
    stats: &'a [SendWidth],
}

impl AssignTables for TableAssign<'_> {
    fn comp_info(&self, class: MonsterClassId, component: usize) -> Option<u32> {
        let look = *self.monsters.get(usize::from(class.0))?;
        let count = if look == NO_LOOK { 0 } else { *self.looks.get(usize::from(look))?.get(component)? };
        Some(u32::from(count))
    }

    fn stat_send_bits(&self, stat: u16) -> Option<(u8, u8)> {
        let w = self.stats.get(usize::from(stat))?;
        Some((w.param_bits, w.bits))
    }
}

struct ClassicAssign<'a> {
    engine: &'a EngineTables,
}

impl AssignTables for ClassicAssign<'_> {
    fn comp_info(&self, class: MonsterClassId, component: usize) -> Option<u32> {
        let look = *self.engine.monsters.get(usize::from(class.0))?;
        let count = if look == NO_LOOK { 0 } else { *self.engine.looks.get(usize::from(look))?.get(component)? };
        Some(u32::from(count))
    }

    fn stat_send_bits(&self, stat: u16) -> Option<(u8, u8)> {
        let row = self.engine.stats.get(usize::from(stat))?;
        Some((row.send.param_bits, row.send.bits))
    }
}

fn send(world: &mut World<NoItems>, msg: ServerMessage<'_>) -> Vec<Vec<u8>> {
    let mut out = Output::default();
    world.server_message(msg, &mut out).expect("server_message");
    out.to_engine.iter().map(<[u8]>::to_vec).collect()
}

fn skipped_count(world: &World<NoItems>, id: u8) -> u64 {
    world.skipped().iter().filter(|s| s.from_server && s.id == id).map(|s| s.count).sum()
}

fn setup_player(world: &mut World<NoItems>, guid: u32) {
    let mut p = [0u8; 26];
    p[0] = 0x59;
    p[1..5].copy_from_slice(&guid.to_le_bytes());
    p[5] = 0;
    p[6..10].copy_from_slice(b"Hero");
    p[22..24].copy_from_slice(&100u16.to_le_bytes());
    p[24..26].copy_from_slice(&100u16.to_le_bytes());
    let _ = send(world, ServerMessage::Packet(&p));
    let mut hs = [0u8; 6];
    hs[0] = 0x0B;
    hs[1] = 0;
    hs[2..6].copy_from_slice(&guid.to_le_bytes());
    let _ = send(world, ServerMessage::Packet(&hs));
}

#[test]
#[ignore = "needs XPLAY_NATIVE_TABLES and XPLAY_CLASSIC_TABLES"]
fn native_widths_agree_with_real_tables() {
    let rt = RealTables::load();
    for (n, &w) in rt.native_stats.iter().enumerate() {
        let got = rt.tables.native_width(n as u16);
        if w.bits > 0 {
            assert_eq!(got, Some(w), "itemstatcost native width mismatch at stat {n}");
        }
    }
    for (n, &look_idx) in rt.native_monsters.iter().enumerate() {
        assert_ne!(look_idx, NO_LOOK, "native monster {n} unexpectedly missing monstats2");
        let want = rt.native_looks[usize::from(look_idx)];
        let got = rt.tables.native_look(n as u16).unwrap_or_else(|| panic!("missing native_look for monster {n}"));
        let want_bits: [u32; 16] = std::array::from_fn(|c| component_bits(u32::from(want[c])));
        let got_bits: [u32; 16] = std::array::from_fn(|c| component_bits(u32::from(got[c])));
        assert_eq!(got_bits, want_bits, "monstats2 component bit widths mismatch at native monster {n}");
    }
    for n in 0..rt.native_keys[&Table::MonStats2].len() {
        match rt.maps.to_classic(Table::MonStats2, n as u32) {
            Classic::Same(c) => assert!(rt.same_key(Table::MonStats2, n, usize::from(c)), "monstats2 {n} -> {c}"),
            Classic::StandIn(c) => assert!(usize::from(c) < rt.classic_keys[&Table::MonStats2].len()),
            Classic::Dropped => {}
            Classic::Unknown => panic!("monstats2 {n} unknown"),
        }
    }
}

#[test]
#[ignore = "needs XPLAY_NATIVE_TABLES and XPLAY_CLASSIC_TABLES"]
fn every_stat_id_translates_by_name() {
    let rt = RealTables::load();
    let mut world = rt.world();
    setup_player(&mut world, 1);

    let total = rt.native_keys[&Table::ItemStatCost].len();
    for stat in 0..total {
        let before = skipped_count(&world, 0x3E);
        let frame = encode_item_stat_for_profile(ItemGuid(77), false, stat as u16, 1, 0, DataProfile::D2r34Extended)
            .unwrap_or_else(|| panic!("encode 0x3E stat {stat}"));
        let out = send(&mut world, ServerMessage::Packet(&frame));
        if out.is_empty() {
            assert!(skipped_count(&world, 0x3E) > before, "stat {stat} dropped without count in 0x3E");
            assert_eq!(
                rt.maps.to_classic(Table::ItemStatCost, stat as u32),
                Classic::Dropped,
                "stat {stat} ({}) unexpectedly dropped in 0x3E",
                rt.native_keys[&Table::ItemStatCost][stat]
            );
        } else {
            assert_eq!(out.len(), 1, "0x3E stat {stat}");
            let parsed = parse_item_stat_for_profile(&out[0], DataProfile::D2r34Vanilla)
                .unwrap_or_else(|| panic!("parse 1.14d 0x3E for native stat {stat}"));
            rt.assert_mapped(Table::ItemStatCost, stat as u32, parsed.stat, "0x3E");
        }
    }

    for stat in 0..total {
        let before = skipped_count(&world, 0x1D);
        let mut frame = [0u8; 4];
        frame[0] = 0x1D;
        frame[1..3].copy_from_slice(&(stat as u16).to_le_bytes());
        frame[3] = 1;
        let out = send(&mut world, ServerMessage::Packet(&frame));
        if out.is_empty() {
            assert!(skipped_count(&world, 0x1D) > before, "stat {stat} dropped without count in 0x1D");
            let fits_u8 = matches!(rt.maps.to_classic(Table::ItemStatCost, stat as u32), Classic::Same(c) if c < 255);
            assert!(!fits_u8, "stat {stat} fits in 1.14d 0x1D but was dropped");
        } else {
            assert_eq!(out.len(), 1);
            assert_eq!(out[0].len(), 3, "1.14d 0x1D must be 3 bytes");
            rt.assert_mapped(Table::ItemStatCost, stat as u32, u16::from(out[0][1]), "0x1D");
        }
    }
}

#[test]
#[ignore = "needs XPLAY_NATIVE_TABLES and XPLAY_CLASSIC_TABLES"]
fn every_monster_and_superunique_translates_by_name() {
    let rt = RealTables::load();
    let native_assign = rt.native_assign();
    let classic_assign = rt.classic_assign();
    let mut world = rt.world();
    setup_player(&mut world, 1);

    let monster_count = rt.native_keys[&Table::MonStats].len();
    assert_eq!(monster_count, 1839);
    for m in 0..monster_count {
        let look_idx = rt.native_monsters[m];
        let look = rt.native_looks[usize::from(look_idx)];
        let max_comp: [u8; 16] = std::array::from_fn(|c| look[c].saturating_sub(1));
        let bits = AssignBits {
            mode: 1,
            components: Some(max_comp),
            unique: None,
            stored_owner: None,
            stats: Vec::new(),
            padding_bits: 1,
            stop: AssignStop::Complete,
        };
        let encoded = encode_assign_bits(MonsterClassId(m as u16), &bits, Some(&native_assign))
            .unwrap_or_else(|e| panic!("encode 0xAC monster {m}: {e:?}"));
        let frame = GsServerMessage::AssignNpc(s2c::AssignNpc {
            unit_id: 1000 + m as u32,
            class_id: m as u16,
            x: 100,
            y: 100,
            life: 128,
            bits: encoded,
        })
        .encode();
        let before = skipped_count(&world, 0xAC);
        let out = send(&mut world, ServerMessage::Packet(&frame));
        if out.is_empty() {
            assert!(skipped_count(&world, 0xAC) > before, "monster {m} dropped without count");
            let classic = rt.maps.to_classic(Table::MonStats, m as u32);
            let no_classic_look = classic.row().is_some_and(|c| rt.tables.engine().monsters[usize::from(c)] == NO_LOOK);
            assert!(
                classic == Classic::Dropped || no_classic_look,
                "monster {m} ({}) unexpectedly dropped in 0xAC",
                rt.native_keys[&Table::MonStats][m]
            );
        } else {
            assert_eq!(out.len(), 1, "0xAC monster {m}");
            let msg = &out[0];
            assert_eq!(msg[0], 0xAC);
            let c_class = u16::from_le_bytes([msg[5], msg[6]]);
            rt.assert_mapped(Table::MonStats, m as u32, c_class, "0xAC");
            let decoded = decode_assign_bits(MonsterClassId(c_class), &msg[13..], Some(&classic_assign));
            assert_eq!(decoded.stop, AssignStop::Complete, "1.14d 0xAC decode failed for native {m} -> classic {c_class}");
            let c_look_idx = rt.tables.engine().monsters[usize::from(c_class)];
            if rt.maps.to_classic(Table::MonStats, m as u32) == Classic::Same(c_class) && c_look_idx != NO_LOOK {
                rt.assert_mapped(Table::MonStats2, u32::from(look_idx), c_look_idx, "0xAC monstats2");
            }
            if let Some(out_comp) = decoded.components
                && c_look_idx != NO_LOOK
            {
                let c_look = rt.tables.engine().looks[usize::from(c_look_idx)];
                for c in 0..16 {
                    let max_bits = (1u32 << component_bits(u32::from(c_look[c]))) - 1;
                    assert!(u32::from(out_comp[c]) <= max_bits, "monster {m} -> {c_class} comp {c} overflow");
                }
            }
        }
    }

    let su_count = rt.native_keys[&Table::SuperUniques].len();
    for su in 0..su_count {
        let bits = AssignBits {
            mode: 1,
            components: None,
            unique: Some(UniqueInfo {
                superunique: true,
                superunique_id: Some(SuperUniqueId(su as u16)),
                name_seed: 42,
                ..UniqueInfo::default()
            }),
            stored_owner: None,
            stats: Vec::new(),
            padding_bits: 1,
            stop: AssignStop::Complete,
        };
        let encoded = encode_assign_bits(MonsterClassId(0), &bits, Some(&native_assign)).expect("encode superunique");
        let frame = GsServerMessage::AssignNpc(s2c::AssignNpc {
            unit_id: 5000 + su as u32,
            class_id: 0,
            x: 100,
            y: 100,
            life: 128,
            bits: encoded,
        })
        .encode();
        let before = skipped_count(&world, 0xAC);
        let out = send(&mut world, ServerMessage::Packet(&frame));
        if out.is_empty() {
            assert!(skipped_count(&world, 0xAC) > before, "superunique {su} dropped without count");
            assert_eq!(
                rt.maps.to_classic(Table::SuperUniques, su as u32),
                Classic::Dropped,
                "superunique {su} unexpectedly dropped"
            );
        } else {
            assert_eq!(out.len(), 1);
            let decoded = decode_assign_bits(MonsterClassId(0), &out[0][13..], Some(&classic_assign));
            assert_eq!(decoded.stop, AssignStop::Complete, "superunique {su} decode");
            let got = decoded.unique.and_then(|u| u.superunique_id).expect("superunique_id present").0;
            rt.assert_mapped(Table::SuperUniques, su as u32, got, "0xAC superunique");
        }
    }
}

#[test]
#[ignore = "needs XPLAY_NATIVE_TABLES and XPLAY_CLASSIC_TABLES"]
fn every_state_with_all_sendable_stats_translates_by_name() {
    let rt = RealTables::load();
    let mut world = rt.world();
    setup_player(&mut world, 1);

    let native_width = |s: u16| rt.native_stats.get(usize::from(s)).copied();
    let classic_width = |s: u16| rt.tables.engine().stats.get(usize::from(s)).map(|r| r.send);

    let all_sendable: Vec<StateStat> = rt
        .native_stats
        .iter()
        .enumerate()
        .filter(|(_, w)| w.bits > 0)
        .map(|(s, w)| StateStat { stat: s as u16, param: 0, value: if w.bits == 1 && w.signed { 0 } else { 1 } })
        .collect();
    assert!(!all_sendable.is_empty());

    // Chunk sendable stats so every native 0xA8 / wide / 0xAA frame stays within the 255-byte limit.
    let mut chunks: Vec<Vec<StateStat>> = Vec::new();
    let mut cur = Vec::new();
    let mut cur_bits = 0usize;
    for &st in &all_sendable {
        let w = rt.native_stats[usize::from(st.stat)];
        let need = 10 + usize::from(w.param_bits) + usize::from(w.bits);
        if !cur.is_empty() && cur_bits + need + 10 > (255 - 12) * 8 {
            chunks.push(std::mem::take(&mut cur));
            cur_bits = 0;
        }
        cur.push(st);
        cur_bits += need;
    }
    if !cur.is_empty() {
        chunks.push(cur);
    }

    let state_count = rt.native_keys[&Table::States].len();
    for state in 0..state_count {
        let is_wide = state >= 255;
        let mut seen_stats = 0usize;
        for chunk in &chunks {
            let msg = StateMessage::Set { unit_type: 0, unit_id: 1, state: state as u16, stats: chunk.clone() };
            let raw = msg.encode_for_profile(DataProfile::D2r34Extended, native_width).expect("encode state");
            let before = skipped_count(&world, 0xA8);
            let out = if is_wide {
                // 0xEC wire frame: [0xEC, channel:u16, len:u16, payload..].
                send(&mut world, ServerMessage::Mod { channel: ModChannel::WideStates, payload: &raw[5..] })
            } else {
                send(&mut world, ServerMessage::Packet(&raw))
            };
            if out.is_empty() {
                assert!(skipped_count(&world, 0xA8) > before, "state {state} dropped without count");
                assert_eq!(
                    rt.maps.to_classic(Table::States, state as u32),
                    Classic::Dropped,
                    "state {state} unexpectedly dropped"
                );
            } else {
                for frame in &out {
                    let (dec, _) = decode_state_message_for_profile(frame, DataProfile::D2r34Vanilla, classic_width)
                        .unwrap_or_else(|e| panic!("decode 1.14d state {state}: {e:?}"));
                    match dec {
                        StateMessage::On { state: c_st, .. } => rt.assert_mapped(Table::States, state as u32, c_st, "0xA8->0xA7"),
                        StateMessage::Set { state: c_st, stats, .. } => {
                            rt.assert_mapped(Table::States, state as u32, c_st, "0xA8");
                            for st in stats {
                                let src = chunk
                                    .iter()
                                    .find(|orig| rt.same_key(Table::ItemStatCost, usize::from(orig.stat), usize::from(st.stat)));
                                assert!(
                                    src.is_some(),
                                    "state {state}: emitted classic stat {} ({:?}) does not match any input stat in chunk",
                                    st.stat,
                                    rt.classic_keys[&Table::ItemStatCost][usize::from(st.stat)]
                                );
                                seen_stats += 1;
                            }
                        }
                        other => panic!("unexpected state reply for 0xA8 state {state}: {other:?}"),
                    }
                }
            }
        }
        if rt.maps.to_classic(Table::States, state as u32) != Classic::Dropped {
            assert!(seen_stats > 0, "state {state} emitted zero stats across all sendable chunks");
        }
    }

    // 0xAA: all narrow states (0..255), each with all sendable stats across chunks.
    for state in 0..255usize {
        for chunk in &chunks {
            let msg = StateMessage::All { unit_type: 0, unit_id: 1, states: vec![(state as u16, Some(chunk.clone()))] };
            let raw = msg.encode_for_profile(DataProfile::D2r34Extended, native_width).expect("encode 0xAA");
            let before = skipped_count(&world, 0xAA);
            let out = send(&mut world, ServerMessage::Packet(&raw));
            if out.is_empty() {
                assert!(skipped_count(&world, 0xAA) > before, "0xAA state {state} dropped without count");
                assert_eq!(
                    rt.maps.to_classic(Table::States, state as u32),
                    Classic::Dropped,
                    "0xAA state {state} unexpectedly dropped"
                );
            } else {
                for frame in &out {
                    let (dec, _) = decode_state_message_for_profile(frame, DataProfile::D2r34Vanilla, classic_width)
                        .unwrap_or_else(|e| panic!("decode 1.14d 0xAA state {state}: {e:?}"));
                    match dec {
                        StateMessage::All { states, .. } => {
                            for (c_st, st_list) in states {
                                rt.assert_mapped(Table::States, state as u32, c_st, "0xAA");
                                for st in st_list.unwrap_or_default() {
                                    assert!(
                                        chunk.iter().any(|o| rt.same_key(
                                            Table::ItemStatCost,
                                            usize::from(o.stat),
                                            usize::from(st.stat)
                                        )),
                                        "0xAA state {state}: emitted stat {} not in chunk",
                                        st.stat
                                    );
                                }
                            }
                        }
                        StateMessage::Set { state: c_st, stats, .. } => {
                            rt.assert_mapped(Table::States, state as u32, c_st, "0xAA->0xA8");
                            for st in stats {
                                assert!(chunk.iter().any(|o| rt.same_key(
                                    Table::ItemStatCost,
                                    usize::from(o.stat),
                                    usize::from(st.stat)
                                )));
                            }
                        }
                        other => panic!("unexpected reply for 0xAA state {state}: {other:?}"),
                    }
                }
            }
        }
    }
}

#[test]
#[ignore = "needs XPLAY_NATIVE_TABLES and XPLAY_CLASSIC_TABLES"]
fn every_skill_missile_object_overlay_pet_sound_and_class_translates_by_name() {
    let rt = RealTables::load();
    let mut world = rt.world();
    setup_player(&mut world, 1);

    // Skills via 0x21 (ItemOskill: exact match only; StandIn and Dropped are skipped) and 0x4C (cast: exact or StandIn).
    for sk in 0..rt.native_keys[&Table::Skills].len() {
        let mut p = [0u8; 12];
        p[0] = 0x21;
        p[1] = 0;
        p[3..7].copy_from_slice(&1u32.to_le_bytes());
        p[7..9].copy_from_slice(&(sk as u16).to_le_bytes());
        p[9] = 1;
        let before = skipped_count(&world, 0x21);
        let out = send(&mut world, ServerMessage::Packet(&p));
        if out.is_empty() {
            assert!(skipped_count(&world, 0x21) > before, "skill {sk} dropped without count in 0x21");
            assert!(
                matches!(rt.maps.to_classic(Table::Skills, sk as u32), Classic::Dropped | Classic::StandIn(_)),
                "skill {sk} unexpectedly dropped in 0x21"
            );
        } else {
            assert_eq!(out.len(), 1);
            let got = u16::from_le_bytes([out[0][7], out[0][8]]);
            assert!(
                matches!(rt.maps.to_classic(Table::Skills, sk as u32), Classic::Same(_)),
                "0x21 must not emit stand-in/dropped skill {sk} -> {got}"
            );
            rt.assert_mapped(Table::Skills, sk as u32, got, "0x21");
        }

        let mut cast = [0u8; 16];
        cast[0] = 0x4C;
        cast[1] = 1;
        cast[2..6].copy_from_slice(&10u32.to_le_bytes());
        cast[6..8].copy_from_slice(&(sk as u16).to_le_bytes());
        cast[8] = 1;
        cast[9] = 0;
        cast[10..14].copy_from_slice(&1u32.to_le_bytes());
        let before = skipped_count(&world, 0x4C);
        let out = send(&mut world, ServerMessage::Packet(&cast));
        if out.is_empty() {
            assert!(skipped_count(&world, 0x4C) > before, "skill {sk} dropped without count in 0x4C");
            assert_eq!(rt.maps.to_classic(Table::Skills, sk as u32), Classic::Dropped, "skill {sk} unexpectedly dropped in 0x4C");
        } else {
            assert_eq!(out.len(), 1);
            let got = u16::from_le_bytes([out[0][6], out[0][7]]);
            rt.assert_mapped(Table::Skills, sk as u32, got, "0x4C");
        }
    }

    // Missiles via 0x73 (Missile).
    for ms in 0..rt.native_keys[&Table::Missiles].len() {
        let mut p = [0u8; 32];
        p[0] = 0x73;
        p[5..7].copy_from_slice(&(ms as u16).to_le_bytes());
        p[25] = 0;
        p[26..30].copy_from_slice(&1u32.to_le_bytes());
        p[30] = 1;
        let before = skipped_count(&world, 0x73);
        let out = send(&mut world, ServerMessage::Packet(&p));
        if out.is_empty() {
            assert!(skipped_count(&world, 0x73) > before, "missile {ms} dropped without count");
            assert_eq!(rt.maps.to_classic(Table::Missiles, ms as u32), Classic::Dropped, "missile {ms} unexpectedly dropped");
        } else {
            assert_eq!(out.len(), 1);
            let got = u16::from_le_bytes([out[0][5], out[0][6]]);
            rt.assert_mapped(Table::Missiles, ms as u32, got, "0x73");
        }
    }

    // Objects via 0x51 (WorldObject), removing each so the unit table stays small.
    for obj in 0..rt.native_keys[&Table::Objects].len() {
        let mode = rt.tables.engine().objects.get(obj).copied().map(|m| m.trailing_zeros() as u8).filter(|&m| m < 8).unwrap_or(0);
        let guid = 10_000 + obj as u32;
        let mut p = [0u8; 14];
        p[0] = 0x51;
        p[1] = 2;
        p[2..6].copy_from_slice(&guid.to_le_bytes());
        p[6..8].copy_from_slice(&(obj as u16).to_le_bytes());
        p[8..10].copy_from_slice(&100u16.to_le_bytes());
        p[10..12].copy_from_slice(&100u16.to_le_bytes());
        p[12] = mode;
        let before = skipped_count(&world, 0x51);
        let out = send(&mut world, ServerMessage::Packet(&p));
        if out.is_empty() {
            assert!(skipped_count(&world, 0x51) > before, "object {obj} dropped without count");
            let classic = rt.maps.to_classic(Table::Objects, obj as u32);
            let no_mode = classic.row().is_some_and(|c| rt.tables.engine().objects[usize::from(c)] == 0);
            assert!(classic == Classic::Dropped || no_mode, "object {obj} unexpectedly dropped");
        } else {
            assert_eq!(out.len(), 1);
            let got = u16::from_le_bytes([out[0][6], out[0][7]]);
            rt.assert_mapped(Table::Objects, obj as u32, got, "0x51");
        }
        let mut rm = [0u8; 6];
        rm[0] = 0x0A;
        rm[1] = 2;
        rm[2..6].copy_from_slice(&guid.to_le_bytes());
        let _ = send(&mut world, ServerMessage::Packet(&rm));
    }

    // Overlays via 0x11 (UnitOverlay).
    for ov in 0..rt.native_keys[&Table::Overlay].len() {
        let mut p = [0u8; 8];
        p[0] = 0x11;
        p[1] = 0;
        p[2..6].copy_from_slice(&1u32.to_le_bytes());
        p[6..8].copy_from_slice(&(ov as u16).to_le_bytes());
        let before = skipped_count(&world, 0x11);
        let out = send(&mut world, ServerMessage::Packet(&p));
        if out.is_empty() {
            assert!(skipped_count(&world, 0x11) > before, "overlay {ov} dropped without count");
            assert_eq!(rt.maps.to_classic(Table::Overlay, ov as u32), Classic::Dropped, "overlay {ov} unexpectedly dropped");
        } else {
            assert_eq!(out.len(), 1);
            let got = u16::from_le_bytes([out[0][6], out[0][7]]);
            rt.assert_mapped(Table::Overlay, ov as u32, got, "0x11");
        }
    }

    // Pet types via 0x7A (PetUpdate).
    for pt in 0..rt.native_keys[&Table::PetType].len() {
        let mut p = [0u8; 13];
        p[0] = 0x7A;
        p[1] = 1;
        p[2] = pt as u8;
        p[3..5].copy_from_slice(&0u16.to_le_bytes());
        p[5..9].copy_from_slice(&1u32.to_le_bytes());
        p[9..13].copy_from_slice(&(20_000 + pt as u32).to_le_bytes());
        let before = skipped_count(&world, 0x7A);
        let out = send(&mut world, ServerMessage::Packet(&p));
        if out.is_empty() {
            assert!(skipped_count(&world, 0x7A) > before, "pettype {pt} dropped without count");
            assert_eq!(rt.maps.to_classic(Table::PetType, pt as u32), Classic::Dropped, "pettype {pt} unexpectedly dropped");
        } else {
            assert_eq!(out.len(), 1);
            rt.assert_mapped(Table::PetType, pt as u32, u16::from(out[0][2]), "0x7A");
        }
    }

    // Sounds via 0x5D (QuestItemState, quest 0x21, flags 0x10).
    for snd in 0..rt.native_keys[&Table::Sounds].len() {
        let mut p = [0u8; 6];
        p[0] = 0x5D;
        p[1] = 0x21;
        p[2] = 0x10;
        p[3] = 0;
        p[4..6].copy_from_slice(&(snd as u16).to_le_bytes());
        let before = skipped_count(&world, 0x5D);
        let out = send(&mut world, ServerMessage::Packet(&p));
        if out.is_empty() {
            assert!(skipped_count(&world, 0x5D) > before, "sound {snd} dropped without count");
            assert_eq!(rt.maps.to_classic(Table::Sounds, snd as u32), Classic::Dropped, "sound {snd} unexpectedly dropped");
        } else {
            assert_eq!(out.len(), 1);
            let got = u16::from_le_bytes([out[0][4], out[0][5]]);
            rt.assert_mapped(Table::Sounds, snd as u32, got, "0x5D");
        }
    }

    // Classes via 0x59 (CreatePlayer).
    for cls in 0..rt.native_keys[&Table::CharStats].len() {
        let guid = 30_000 + cls as u32;
        let mut p = [0u8; 26];
        p[0] = 0x59;
        p[1..5].copy_from_slice(&guid.to_le_bytes());
        p[5] = cls as u8;
        p[6..10].copy_from_slice(b"Peer");
        p[22..24].copy_from_slice(&100u16.to_le_bytes());
        p[24..26].copy_from_slice(&100u16.to_le_bytes());
        let before = skipped_count(&world, 0x59);
        let out = send(&mut world, ServerMessage::Packet(&p));
        if out.is_empty() {
            assert!(skipped_count(&world, 0x59) > before, "class {cls} dropped without count");
            assert_eq!(rt.maps.to_classic(Table::CharStats, cls as u32), Classic::Dropped, "class {cls} unexpectedly dropped");
        } else {
            assert_eq!(out.len(), 1);
            rt.assert_mapped(Table::CharStats, cls as u32, u16::from(out[0][5]), "0x59");
        }
    }
}
