//! Writes a recording of translated 1.14d server messages (u16 length + bytes) for the C++ engine harness.
//! Usage: recording <out-file> [--real <native-tables-dir> <classic-tables-dir>]
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::HashMap;
use std::env;
use std::error::Error;
use std::fs::{self, File};
use std::io::{BufWriter, Write};
use std::path::Path;
use std::sync::Arc;

use d2_gs::d2gs_messages::{ServerMessage as GsServerMessage, s2c};
use d2_gs::item_commands::{ItemGuid, encode_item_stat_for_profile};
use d2_gs::monsters::{
    AssignBits, AssignStop, AssignTables, MonsterClassId, SentStat, SuperUniqueId, UniqueInfo, encode_assign_bits,
};
use d2_gs::unit_states::{SendWidth, StateMessage, StateStat};
use d2_tables::DataProfile;
use xplay_core::maps::{Classic, MapBundle, Table};
use xplay_core::translate::{Fault, ItemTranslator, ModChannel, Output, ServerMessage, Translator};
use xplay_world::tables::{SkillRow, StatRow};
use xplay_world::{EngineTables, Join, Tables, World};

const WITH_PARAM: [usize; 4] = [83, 98, 151, 188];
const PARTS: [&str; 16] =
    ["hdv", "trv", "lgv", "rav", "lav", "rhv", "lhv", "shv", "s1v", "s2v", "s3v", "s4v", "s5v", "s6v", "s7v", "s8v"];
const NO_LOOK: u16 = 0xFFFF;
const JOIN: Join = Join { token: 0x1122_3344, game_id: 0x5566, class_id: 1, name: *b"Tester\0\0\0\0\0\0\0\0\0\0" };

#[derive(Default)]
struct NoItems;

impl ItemTranslator for NoItems {
    fn item_message(&mut self, message: &[u8], out: &mut Output) -> Result<(), Fault> {
        Ok(out.to_engine.push(message)?)
    }
    fn may_pass(&mut self, _: &mut Output) -> Result<bool, Fault> {
        Ok(true)
    }
    fn item_removed(&mut self, _: u32) {}
    fn code_to_native(&self, code: [u8; 4]) -> [u8; 4] {
        code
    }
    fn code_to_classic(&self, code: [u8; 4]) -> [u8; 4] {
        code
    }
    fn idle(&mut self, _: u64, _: &mut Output) -> Result<(), Fault> {
        Ok(())
    }
    fn reset(&mut self) {}
}

fn made_up_rows(maps: &MapBundle) -> EngineTables {
    let rows = |table| maps.classic_rows(table);
    EngineTables {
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
    }
}

struct Tsv {
    headers: HashMap<String, usize>,
    rows: Vec<Vec<String>>,
}

impl Tsv {
    fn load(dir: &Path, stem: &str) -> Result<Self, Box<dyn Error>> {
        let target = format!("{stem}.txt");
        let path = fs::read_dir(dir)?
            .filter_map(Result::ok)
            .map(|e| e.path())
            .find(|p| p.file_name().and_then(|n| n.to_str()).is_some_and(|n| n.eq_ignore_ascii_case(&target)))
            .ok_or_else(|| format!("missing {target}"))?;
        let raw = fs::read(&path)?;
        let text: String = raw.into_iter().map(char::from).collect();
        let mut lines = text.split('\n').map(|l| l.trim_end_matches('\r'));
        let head = lines.next().ok_or("empty tsv")?;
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
        Ok(Self { headers, rows })
    }

    fn col(&self, name: &str) -> Result<usize, Box<dyn Error>> {
        self.headers.get(&name.to_ascii_lowercase()).copied().ok_or_else(|| format!("missing column {name}").into())
    }

    fn cell<'a>(&'a self, row: &'a [String], col: usize) -> &'a str {
        row.get(col).map(String::as_str).unwrap_or("").trim()
    }

    fn int(&self, row: &[String], col: usize) -> i32 {
        let s = self.cell(row, col);
        if s.is_empty() { 0 } else { s.parse::<i32>().unwrap_or(0) }
    }
}

fn load_real_engine(classic_dir: &Path) -> Result<EngineTables, Box<dyn Error>> {
    let c_stats = Tsv::load(classic_dir, "itemstatcost")?;
    let c_mon = Tsv::load(classic_dir, "monstats")?;
    let c_mon2 = Tsv::load(classic_dir, "monstats2")?;
    let c_skills = Tsv::load(classic_dir, "skills")?;
    let c_plrmode = Tsv::load(classic_dir, "plrmode")?;
    let c_objects = Tsv::load(classic_dir, "objects")?;
    let c_states = Tsv::load(classic_dir, "states")?;
    let c_chars = Tsv::load(classic_dir, "charstats")?;
    let c_exp = Tsv::load(classic_dir, "experience")?;

    let (sb, spb, sgn, enc) =
        (c_stats.col("send bits")?, c_stats.col("send param bits")?, c_stats.col("signed")?, c_stats.col("encode")?);
    let stats = c_stats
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

    let mut part_cols = [0usize; 16];
    for (dst, name) in part_cols.iter_mut().zip(PARTS.iter()) {
        *dst = c_mon2.col(name)?;
    }
    let looks: Vec<[u8; 16]> = c_mon2
        .rows
        .iter()
        .map(|row| {
            let mut arr = [0u8; 16];
            for (dst, &col) in arr.iter_mut().zip(part_cols.iter()) {
                let s = c_mon2.cell(row, col).trim_matches('"');
                *dst = s.split(',').map(str::trim).filter(|t| !t.is_empty() && t.len() <= 4).take(12).count() as u8;
            }
            arr
        })
        .collect();

    let id_col = c_mon2.col("id")?;
    let mut m2_idx = HashMap::new();
    for (i, row) in c_mon2.rows.iter().enumerate() {
        m2_idx.entry(c_mon2.cell(row, id_col).to_ascii_lowercase()).or_insert(i as u16);
    }
    let ex_col = c_mon.col("monstatsex")?;
    let monsters = c_mon
        .rows
        .iter()
        .map(|row| m2_idx.get(&c_mon.cell(row, ex_col).to_ascii_lowercase()).copied().unwrap_or(NO_LOOK))
        .collect();

    let pm_code = c_plrmode.col("code")?;
    let plrmodes: HashMap<String, u8> =
        c_plrmode.rows.iter().enumerate().map(|(i, r)| (c_plrmode.cell(r, pm_code).to_ascii_lowercase(), i as u8)).collect();
    let (sk_anim, sk_prog, sk_start) = (c_skills.col("anim")?, c_skills.col("progressive")?, c_skills.col("itemcltcheckstart")?);
    let skills = c_skills
        .rows
        .iter()
        .map(|r| SkillRow {
            anim: plrmodes.get(&c_skills.cell(r, sk_anim).to_ascii_lowercase()).copied().unwrap_or(0xFF),
            charges: c_skills.int(r, sk_prog) != 0,
            starts: c_skills.int(r, sk_start) != 0,
        })
        .collect();

    let mut mode_cols = [0usize; 8];
    for (m, dst) in mode_cols.iter_mut().enumerate() {
        *dst = c_objects.col(&format!("mode{m}"))?;
    }
    let objects = c_objects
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

    let (st_set, st_rem, st_xfm) = (c_states.col("setfunc")?, c_states.col("remfunc")?, c_states.col("transform")?);
    let item_states = c_states
        .rows
        .iter()
        .map(|r| c_states.int(r, st_set) == 0 && c_states.int(r, st_rem) == 0 && c_states.int(r, st_xfm) == 0)
        .collect();

    let exp_row0 = c_exp.rows.first().ok_or("missing experience row 0")?;
    let class_col = c_chars.col("class")?;
    let mut max_levels = Vec::with_capacity(c_chars.rows.len());
    for r in &c_chars.rows {
        let col = c_exp.col(c_chars.cell(r, class_col))?;
        max_levels.push(c_exp.int(exp_row0, col) as u8);
    }

    Ok(EngineTables { stats, monsters, looks, skills, objects, item_states, max_levels })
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

fn find_highest_mapped(maps: &MapBundle, table: Table) -> u16 {
    (0..maps.native_rows(table) as u32).rev().find(|&n| matches!(maps.to_classic(table, n), Classic::Same(_))).unwrap_or(0) as u16
}

fn find_dropped(maps: &MapBundle, table: Table) -> u16 {
    (0..maps.native_rows(table) as u32).find(|&n| maps.to_classic(table, n) == Classic::Dropped).unwrap_or(0) as u16
}

struct Recorder {
    world: World<NoItems>,
    frames: Vec<Vec<u8>>,
    native_sent: usize,
}

impl Recorder {
    fn feed(&mut self, raw: &[u8]) {
        self.native_sent += 1;
        let mut out = Output::default();
        if self.world.server_message(ServerMessage::Packet(raw), &mut out).is_ok() {
            for frame in out.to_engine.iter() {
                self.frames.push(frame.to_vec());
            }
        }
    }

    fn feed_engine(&mut self, raw: &[u8]) {
        let mut out = Output::default();
        let _ = self.world.engine_message(raw, &mut out);
    }

    fn feed_wide(&mut self, payload: &[u8]) {
        self.native_sent += 1;
        let mut out = Output::default();
        if self.world.server_message(ServerMessage::Mod { channel: ModChannel::WideStates, payload }, &mut out).is_ok() {
            for frame in out.to_engine.iter() {
                self.frames.push(frame.to_vec());
            }
        }
    }
}

fn put_u16(buf: &mut [u8], at: usize, v: u16) {
    if let Some(dst) = buf.get_mut(at..at + 2) {
        dst.copy_from_slice(&v.to_le_bytes());
    }
}

fn put_u32(buf: &mut [u8], at: usize, v: u32) {
    if let Some(dst) = buf.get_mut(at..at + 4) {
        dst.copy_from_slice(&v.to_le_bytes());
    }
}

fn main() -> Result<(), Box<dyn Error>> {
    let args: Vec<String> = env::args().collect();
    let out_path = args.get(1).ok_or("usage: recording <out-file> [--real <native-dir> <classic-dir>]")?;
    let maps = Arc::new(MapBundle::median()?);
    let engine = match args.get(2).map(String::as_str) {
        Some("--real") => {
            let classic = args.get(4).ok_or("--real needs <native-dir> <classic-dir>")?;
            load_real_engine(Path::new(classic))?
        }
        None => made_up_rows(&maps),
        Some(other) => return Err(format!("unknown option {other}").into()),
    };
    let tables = Arc::new(Tables::new(maps.clone(), engine)?);
    let mut rec = Recorder { world: World::new(tables.clone(), NoItems, JOIN), frames: Vec::new(), native_sent: 0 };

    // Units: own player (guid 1), peer Warlock (guid 2 -> class 2), monster (guid 10), portal object (guid 20), pet/merc (40/41).
    let (own, peer, mon, obj, item, pet, merc) = (1u32, 2u32, 10u32, 20u32, 30u32, 40u32, 41u32);

    // 0xAF connection start, 0x00/0x02/0x04 handshake & lifecycle (0x01/0x03 skipped because test harness pre-allocs act/room).
    rec.feed(&[0xAF, 1]);
    rec.feed(&[0x00]);
    rec.feed(&[0x02]);

    // 0x0B handshake sets pre-registered player unit 1 as own player.
    let mut p0b = [0u8; 6];
    p0b[0] = 0x0B;
    put_u32(&mut p0b, 2, own);
    rec.feed(&p0b);

    // 0x5B roster entries for own (class 0) and peer Warlock (class 7 -> stand-in 2).
    for (guid, cls, name) in [(own, 0u8, b"Hero"), (peer, 7u8, b"Lock")] {
        let mut p5b = [0u8; 36];
        p5b[0] = 0x5B;
        put_u16(&mut p5b, 1, 36);
        put_u32(&mut p5b, 3, guid);
        p5b[7] = cls;
        p5b[8..12].copy_from_slice(name);
        put_u16(&mut p5b, 24, 50);
        rec.feed(&p5b);
    }

    // 0x59 create peer player (guid 3, Warlock class 7 -> stand-in 2).
    let mut p59 = [0u8; 26];
    p59[0] = 0x59;
    put_u32(&mut p59, 1, 3);
    p59[5] = 7;
    p59[6..10].copy_from_slice(b"Peer");
    put_u16(&mut p59, 22, 100);
    put_u16(&mut p59, 24, 100);
    rec.feed(&p59);

    // 0xAC monster assign: valid (0), highest mapped, Warlock stand-in (742), D2R-only dropped, and highest superunique.
    let assign_tables = NativeAssign { tables: &tables };
    let hi_mon = find_highest_mapped(&maps, Table::MonStats);
    let drop_mon = find_dropped(&maps, Table::MonStats);
    let hi_su = find_highest_mapped(&maps, Table::SuperUniques);
    for (idx, (guid, class, su)) in
        [(11u32, 0u16, None), (12, hi_mon, Some(hi_su)), (13, 742, None), (14, drop_mon, None)].into_iter().enumerate()
    {
        let comp = tables.native_look(class).map(|l| l.map(|v| v.saturating_sub(1)));
        let unique = su.map(|s| UniqueInfo {
            superunique: true,
            superunique_id: Some(SuperUniqueId(s)),
            name_seed: 17,
            ..UniqueInfo::default()
        });
        let stats = if idx == 0 { vec![SentStat { stat: 0, param: 0, value: 1 }] } else { Vec::new() };
        let padding_bits = u32::from(stats.is_empty());
        let bits =
            AssignBits { mode: 1, components: comp, unique, stored_owner: None, stats, padding_bits, stop: AssignStop::Complete };
        if let Ok(encoded) = encode_assign_bits(MonsterClassId(class), &bits, Some(&assign_tables)) {
            let pkt = GsServerMessage::AssignNpc(s2c::AssignNpc {
                unit_id: guid,
                class_id: class,
                x: 100,
                y: 100,
                life: 128,
                bits: encoded,
            })
            .encode();
            rec.feed(&pkt);
        }
    }
    // 0xAC with an empty stat list and 8 bits of padding (class 1042).
    rec.feed(&[0xAC, 0x01, 0x00, 0x00, 0x00, 0x12, 0x04, 0x64, 0x00, 0xC8, 0x00, 0x80, 0x0F, 0x01, 0x00]);

    // 0x51 objects: valid portal (0x3B), highest mapped, and D2R-only dropped.
    let hi_obj = find_highest_mapped(&maps, Table::Objects);
    let drop_obj = find_dropped(&maps, Table::Objects);
    for (guid, class) in [(21u32, 0x3Bu16), (22, hi_obj), (23, drop_obj)] {
        let mut p = [0u8; 14];
        p[0] = 0x51;
        p[1] = 2;
        put_u32(&mut p, 2, guid);
        put_u16(&mut p, 6, class);
        put_u16(&mut p, 8, 100);
        put_u16(&mut p, 10, 100);
        rec.feed(&p);
    }

    // 0x7A pet updates (valid, highest mapped, stand-in 20/21) and 0x81 merc assign.
    let hi_pet = find_highest_mapped(&maps, Table::PetType);
    for (id, pt, mc) in [(pet, 0u8, 0u16), (pet + 1, hi_pet as u8, hi_mon), (pet + 2, 20, 742)] {
        let mut p = [0u8; 13];
        p[0] = 0x7A;
        p[1] = 1;
        p[2] = pt;
        put_u16(&mut p, 3, mc);
        put_u32(&mut p, 5, own);
        put_u32(&mut p, 9, id);
        rec.feed(&p);
    }
    let mut p81 = [0u8; 20];
    p81[0] = 0x81;
    p81[1] = 7;
    put_u16(&mut p81, 2, hi_mon);
    put_u32(&mut p81, 4, own);
    put_u32(&mut p81, 8, merc);
    rec.feed(&p81);

    // 0x04 load complete (after own player has a room), 0x09 warp, 0x0C..0x11 unit updates & overlays.
    rec.feed(&[0x04]);
    let mut p09 = [0u8; 11];
    p09[0] = 0x09;
    p09[1] = 5;
    put_u32(&mut p09, 2, 50);
    put_u16(&mut p09, 7, 100);
    put_u16(&mut p09, 9, 100);
    rec.feed(&p09);

    let mut p0c = [0u8; 9];
    p0c[0] = 0x0C;
    p0c[1] = 1;
    put_u32(&mut p0c, 2, mon);
    p0c[6] = 7;
    p0c[8] = 120;
    rec.feed(&p0c);

    let mut p0d = [0u8; 13];
    p0d[0] = 0x0D;
    p0d[1] = 0;
    put_u32(&mut p0d, 2, peer);
    p0d[6] = 1;
    put_u16(&mut p0d, 7, 100);
    put_u16(&mut p0d, 9, 100);
    p0d[12] = 120;
    rec.feed(&p0d);

    let mut p0e = [0u8; 12];
    p0e[0] = 0x0E;
    p0e[1] = 2;
    put_u32(&mut p0e, 2, obj);
    p0e[6] = 3;
    p0e[7] = 1;
    put_u32(&mut p0e, 8, 1);
    rec.feed(&p0e);

    let mut p0f = [0u8; 16];
    p0f[0] = 0x0F;
    p0f[1] = 0;
    put_u32(&mut p0f, 2, peer);
    p0f[6] = 1;
    put_u16(&mut p0f, 7, 102);
    put_u16(&mut p0f, 9, 102);
    put_u16(&mut p0f, 12, 100);
    put_u16(&mut p0f, 14, 100);
    rec.feed(&p0f);

    let mut p10 = [0u8; 16];
    p10[0] = 0x10;
    p10[1] = 0;
    put_u32(&mut p10, 2, peer);
    p10[6] = 1;
    p10[7] = 1;
    put_u32(&mut p10, 8, mon);
    put_u16(&mut p10, 12, 100);
    put_u16(&mut p10, 14, 100);
    rec.feed(&p10);

    let hi_ov = find_highest_mapped(&maps, Table::Overlay);
    let drop_ov = find_dropped(&maps, Table::Overlay);
    for ov in [1u16, hi_ov, drop_ov] {
        let mut p11 = [0u8; 8];
        p11[0] = 0x11;
        p11[1] = 1;
        put_u32(&mut p11, 2, mon);
        put_u16(&mut p11, 6, ov);
        rec.feed(&p11);
    }

    // 0x15 reassign, 0x16 unit positions, 0x18..0x1C vitals/gold/exp.
    let mut p15 = [0u8; 11];
    p15[0] = 0x15;
    p15[1] = 1;
    put_u32(&mut p15, 2, mon);
    put_u16(&mut p15, 6, 101);
    put_u16(&mut p15, 8, 101);
    rec.feed(&p15);

    let mut p16 = [0u8; 13];
    p16[0] = 0x16;
    put_u16(&mut p16, 1, 13);
    p16[3] = 1;
    p16[4] = 1;
    put_u32(&mut p16, 5, mon);
    put_u16(&mut p16, 9, 101);
    put_u16(&mut p16, 11, 101);
    rec.feed(&p16);

    let mut p18 = [0u8; 15];
    p18[0] = 0x18;
    rec.feed(&p18);
    rec.feed(&[0x19, 10]);
    rec.feed(&[0x1A, 10]);
    rec.feed(&[0x1B, 10, 0]);
    rec.feed(&[0x1C, 100, 0, 0, 0]);

    // 0x1D..0x20 wide native stats (valid, moved <255, moved >=255 dropped, D2R-only dropped).
    let drop_stat = find_dropped(&maps, Table::ItemStatCost);
    let hi_stat = find_highest_mapped(&maps, Table::ItemStatCost);
    for st in [0u16, 378, hi_stat, drop_stat] {
        let mut p1d = [0u8; 4];
        p1d[0] = 0x1D;
        put_u16(&mut p1d, 1, st);
        p1d[3] = 5;
        rec.feed(&p1d);

        let mut p1e = [0u8; 5];
        p1e[0] = 0x1E;
        put_u16(&mut p1e, 1, st);
        put_u16(&mut p1e, 3, 50);
        rec.feed(&p1e);

        let mut p1f = [0u8; 7];
        p1f[0] = 0x1F;
        put_u16(&mut p1f, 1, st);
        put_u32(&mut p1f, 3, 500);
        rec.feed(&p1f);

        let mut p20 = [0u8; 11];
        p20[0] = 0x20;
        put_u32(&mut p20, 1, peer);
        put_u16(&mut p20, 5, st);
        put_u32(&mut p20, 7, 50);
        rec.feed(&p20);
    }

    // 0x21..0x23 skills (valid, highest mapped, D2R-only).
    let hi_skill = find_highest_mapped(&maps, Table::Skills);
    let drop_skill = find_dropped(&maps, Table::Skills);
    for sk in [0u16, hi_skill, drop_skill] {
        let mut p21 = [0u8; 12];
        p21[0] = 0x21;
        p21[1] = 0;
        put_u32(&mut p21, 3, own);
        put_u16(&mut p21, 7, sk);
        p21[9] = 1;
        rec.feed(&p21);

        let mut p22 = [0u8; 12];
        p22[0] = 0x22;
        p22[1] = 0;
        put_u32(&mut p22, 3, own);
        put_u16(&mut p22, 7, sk);
        p22[9] = 1;
        p22[11] = 1;
        rec.feed(&p22);

        let mut p23 = [0u8; 13];
        p23[0] = 0x23;
        p23[1] = 0;
        put_u32(&mut p23, 2, own);
        put_u16(&mut p23, 7, sk);
        rec.feed(&p23);
    }

    // 0x26..0x2C chat, npc info, quest info, transaction, sound event.
    let mut p26 = vec![0x26, 1, 0, 0, 0, 0, 0, 0, 0, 0];
    p26.extend_from_slice(b"Hero\0hi\0");
    rec.feed(&p26);

    // 0x28 type 1 before 0x27 (rewritten to type 6), then 0x27, then 0x28 type 1 after 0x27, then engine 0x30 and 0x28 type 1 again.
    let mut p28_npc = [0u8; 103];
    p28_npc[0] = 0x28;
    p28_npc[1] = 1;
    put_u32(&mut p28_npc, 2, mon);
    rec.feed(&p28_npc);

    let mut p27 = [0u8; 40];
    p27[0] = 0x27;
    p27[1] = 1;
    put_u32(&mut p27, 2, mon);
    p27[6] = 1;
    rec.feed(&p27);

    rec.feed(&p28_npc);

    let mut c30 = [0u8; 9];
    c30[0] = 0x30;
    put_u32(&mut c30, 1, 1);
    put_u32(&mut c30, 5, mon);
    rec.feed_engine(&c30);

    rec.feed(&p28_npc);

    let mut p28 = [0u8; 103];
    p28[0] = 0x28;
    p28[1] = 6;
    rec.feed(&p28);

    let mut p29 = [0u8; 97];
    p29[0] = 0x29;
    rec.feed(&p29);

    let mut p2a = [0u8; 15];
    p2a[0] = 0x2A;
    rec.feed(&p2a);

    let mut p2c = [0u8; 8];
    p2c[0] = 0x2C;
    p2c[1] = 1;
    put_u32(&mut p2c, 2, mon);
    put_u16(&mut p2c, 6, 1);
    rec.feed(&p2c);

    // 0x3E item stat update (valid, highest mapped, D2R-only) and 0x3F cursor clear.
    for st in [0u16, hi_stat, drop_stat] {
        if let Some(p3e) = encode_item_stat_for_profile(ItemGuid(item), false, st, 5, 0, DataProfile::D2r34Extended) {
            rec.feed(&p3e);
        }
    }
    let mut p3f = [0u8; 8];
    p3f[0] = 0x3F;
    p3f[1] = 0xFF;
    put_u32(&mut p3f, 2, item);
    put_u16(&mut p3f, 6, 0xFFFF);
    rec.feed(&p3f);

    // 0x42, 0x47, 0x48, 0x4C, 0x4D, 0x4E, 0x4F, 0x50.
    let mut p42 = [0u8; 6];
    p42[0] = 0x42;
    p42[1] = 0;
    put_u32(&mut p42, 2, own);
    rec.feed(&p42);

    for op in [0x47u8, 0x48] {
        let mut p = [0u8; 11];
        p[0] = op;
        p[1] = 0;
        put_u32(&mut p, 3, own);
        rec.feed(&p);
    }
    for sk in [0u16, hi_skill, drop_skill] {
        let mut p4c = [0u8; 16];
        p4c[0] = 0x4C;
        p4c[1] = 1;
        put_u32(&mut p4c, 2, mon);
        put_u16(&mut p4c, 6, sk);
        p4c[8] = 1;
        p4c[9] = 0;
        put_u32(&mut p4c, 10, own);
        rec.feed(&p4c);

        let mut p4d = [0u8; 17];
        p4d[0] = 0x4D;
        p4d[1] = 1;
        put_u32(&mut p4d, 2, mon);
        put_u32(&mut p4d, 6, u32::from(sk));
        p4d[10] = 1;
        put_u16(&mut p4d, 11, 100);
        put_u16(&mut p4d, 13, 100);
        rec.feed(&p4d);
    }
    // Pet monster 11 (guid 15) casting native skill 421 -> stand-in 239.
    {
        let mut p4c = [0u8; 16];
        p4c[0] = 0x4C;
        p4c[1] = 1;
        put_u32(&mut p4c, 2, 15);
        put_u16(&mut p4c, 6, 421);
        p4c[8] = 1;
        p4c[9] = 0;
        put_u32(&mut p4c, 10, own);
        rec.feed(&p4c);
    }

    let mut p4e = [0u8; 7];
    p4e[0] = 0x4E;
    rec.feed(&p4e);
    rec.feed(&[0x4F]);
    let mut p50 = [0u8; 15];
    p50[0] = 0x50;
    rec.feed(&p50);

    // 0x52, 0x53, 0x57, 0x58, 0x5A, 0x5D, 0x5E, 0x5F, 0x60, 0x61, 0x62, 0x63, 0x65.
    let mut p52 = [0u8; 42];
    p52[0] = 0x52;
    rec.feed(&p52);

    let mut p53 = [0u8; 10];
    p53[0] = 0x53;
    rec.feed(&p53);

    let mut p57 = [0u8; 14];
    p57[0] = 0x57;
    put_u32(&mut p57, 1, mon);
    p57[5] = 1;
    p57[8] = 1;
    rec.feed(&p57);

    let mut p58 = [0u8; 7];
    p58[0] = 0x58;
    p58[5] = 0;
    rec.feed(&p58);

    for (killer_type, killer_id) in [(1u8, u32::from(hi_mon)), (1, u32::from(drop_mon)), (2, u32::from(drop_obj))] {
        let mut p5a = [0u8; 40];
        p5a[0] = 0x5A;
        p5a[1] = 6;
        put_u32(&mut p5a, 3, killer_id);
        p5a[7] = killer_type;
        rec.feed(&p5a);
    }

    let hi_snd = find_highest_mapped(&maps, Table::Sounds);
    let drop_snd = find_dropped(&maps, Table::Sounds);
    for snd in [1u16, hi_snd, drop_snd] {
        let mut p5d = [0u8; 6];
        p5d[0] = 0x5D;
        p5d[1] = 0x21;
        p5d[2] = 0x10;
        put_u16(&mut p5d, 4, snd);
        rec.feed(&p5d);
    }

    let mut p5e = [0u8; 38];
    p5e[0] = 0x5E;
    rec.feed(&p5e);

    let mut p5f = [0u8; 5];
    p5f[0] = 0x5F;
    rec.feed(&p5f);

    for area in [1u8, 137] {
        let mut p60 = [0u8; 7];
        p60[0] = 0x60;
        p60[2] = area;
        put_u32(&mut p60, 3, obj);
        rec.feed(&p60);
    }

    rec.feed(&[0x61, 0]);
    let mut p62 = [0u8; 7];
    p62[0] = 0x62;
    p62[1] = 1;
    put_u32(&mut p62, 2, mon);
    rec.feed(&p62);

    let mut p63 = [0u8; 21];
    p63[0] = 0x63;
    put_u32(&mut p63, 1, obj);
    put_u16(&mut p63, 5, 0x0102);
    rec.feed(&p63);

    let mut p65 = [0u8; 7];
    p65[0] = 0x65;
    put_u32(&mut p65, 1, own);
    rec.feed(&p65);

    // 0x67..0x6D monster movement/action updates targeting existing monster guid 10.
    let mut p67 = [0u8; 16];
    p67[0] = 0x67;
    put_u32(&mut p67, 1, mon);
    p67[5] = 2;
    put_u16(&mut p67, 6, 102);
    put_u16(&mut p67, 8, 102);
    p67[10] = 120;
    rec.feed(&p67);

    let mut p68 = [0u8; 21];
    p68[0] = 0x68;
    put_u32(&mut p68, 1, mon);
    p68[5] = 2;
    put_u16(&mut p68, 6, 102);
    put_u16(&mut p68, 8, 102);
    p68[10] = 0;
    put_u32(&mut p68, 11, own);
    p68[15] = 120;
    rec.feed(&p68);

    let mut p69 = [0u8; 12];
    p69[0] = 0x69;
    put_u32(&mut p69, 1, mon);
    p69[5] = 7;
    put_u16(&mut p69, 6, 100);
    put_u16(&mut p69, 8, 100);
    p69[10] = 120;
    rec.feed(&p69);

    let mut p6a = [0u8; 12];
    p6a[0] = 0x6A;
    put_u32(&mut p6a, 1, mon);
    p6a[5] = 7;
    p6a[6] = 0;
    put_u32(&mut p6a, 7, own);
    rec.feed(&p6a);

    let mut p6b = [0u8; 16];
    p6b[0] = 0x6B;
    put_u32(&mut p6b, 1, mon);
    p6b[5] = 4;
    put_u16(&mut p6b, 6, 100);
    put_u16(&mut p6b, 8, 100);
    p6b[10] = 120;
    put_u16(&mut p6b, 12, 100);
    put_u16(&mut p6b, 14, 100);
    rec.feed(&p6b);

    let mut p6c = [0u8; 16];
    p6c[0] = 0x6C;
    put_u32(&mut p6c, 1, mon);
    p6c[5] = 4;
    p6c[6] = 0;
    put_u32(&mut p6c, 7, own);
    p6c[11] = 120;
    put_u16(&mut p6c, 12, 100);
    put_u16(&mut p6c, 14, 100);
    rec.feed(&p6c);

    let mut p6d = [0u8; 10];
    p6d[0] = 0x6D;
    put_u32(&mut p6d, 1, mon);
    put_u16(&mut p6d, 5, 100);
    put_u16(&mut p6d, 7, 100);
    p6d[9] = 120;
    rec.feed(&p6d);

    // 0x73 missiles (valid, highest mapped, stand-ins 686/693, D2R-only).
    let hi_msl = find_highest_mapped(&maps, Table::Missiles);
    let drop_msl = find_dropped(&maps, Table::Missiles);
    for msl in [1u16, hi_msl, 686, 693, drop_msl] {
        let mut p73 = [0u8; 32];
        p73[0] = 0x73;
        put_u16(&mut p73, 5, msl);
        put_u32(&mut p73, 7, 100);
        put_u32(&mut p73, 11, 100);
        put_u32(&mut p73, 15, 100);
        put_u32(&mut p73, 19, 100);
        p73[25] = 0;
        put_u32(&mut p73, 26, own);
        p73[30] = 1;
        rec.feed(&p73);
    }

    // 0x74..0x7F, 0x82, 0x89..0x92, 0x94..0x9B.
    let mut p74 = [0u8; 10];
    p74[0] = 0x74;
    put_u32(&mut p74, 2, peer);
    rec.feed(&p74);

    let mut p75 = [0u8; 13];
    p75[0] = 0x75;
    put_u32(&mut p75, 1, peer);
    rec.feed(&p75);

    let mut p76 = [0u8; 6];
    p76[0] = 0x76;
    p76[1] = 0;
    put_u32(&mut p76, 2, peer);
    rec.feed(&p76);

    rec.feed(&[0x77, 0]);
    let mut p78 = [0u8; 21];
    p78[0] = 0x78;
    p78[1..5].copy_from_slice(b"Peer");
    put_u32(&mut p78, 17, peer);
    rec.feed(&p78);

    let mut p79 = [0u8; 6];
    p79[0] = 0x79;
    rec.feed(&p79);

    for sk in [0u16, hi_skill, drop_skill] {
        let mut p7b = [0u8; 8];
        p7b[0] = 0x7B;
        p7b[1] = 1;
        put_u16(&mut p7b, 2, sk);
        put_u32(&mut p7b, 4, u32::MAX);
        rec.feed(&p7b);
    }

    let mut p7c = [0u8; 6];
    p7c[0] = 0x7C;
    p7c[1] = 4;
    put_u32(&mut p7c, 2, item);
    rec.feed(&p7c);

    let mut p7d = [0u8; 18];
    p7d[0] = 0x7D;
    p7d[1] = 0;
    put_u32(&mut p7d, 2, own);
    put_u32(&mut p7d, 6, item);
    rec.feed(&p7d);

    for area in [1u16, 137] {
        let mut p7f = [0u8; 10];
        p7f[0] = 0x7F;
        p7f[1] = 1;
        put_u16(&mut p7f, 2, 100);
        put_u32(&mut p7f, 4, peer);
        put_u16(&mut p7f, 8, area);
        rec.feed(&p7f);
    }

    let mut p82 = [0u8; 29];
    p82[0] = 0x82;
    put_u32(&mut p82, 1, own);
    p82[5..9].copy_from_slice(b"Hero");
    put_u32(&mut p82, 21, obj);
    put_u32(&mut p82, 25, obj);
    rec.feed(&p82);

    rec.feed(&[0x89, 1]);
    let mut p8a = [0u8; 6];
    p8a[0] = 0x8A;
    p8a[1] = 1;
    put_u32(&mut p8a, 2, mon);
    rec.feed(&p8a);

    let mut p8b = [0u8; 6];
    p8b[0] = 0x8B;
    put_u32(&mut p8b, 1, peer);
    rec.feed(&p8b);

    let mut p8c = [0u8; 11];
    p8c[0] = 0x8C;
    put_u32(&mut p8c, 1, own);
    put_u32(&mut p8c, 5, peer);
    rec.feed(&p8c);

    let mut p8d = [0u8; 7];
    p8d[0] = 0x8D;
    put_u32(&mut p8d, 1, peer);
    rec.feed(&p8d);

    let mut p8e = [0u8; 10];
    p8e[0] = 0x8E;
    put_u32(&mut p8e, 2, peer);
    rec.feed(&p8e);

    let mut p8f = [0u8; 33];
    p8f[0] = 0x8F;
    rec.feed(&p8f);

    let mut p90 = [0u8; 13];
    p90[0] = 0x90;
    put_u32(&mut p90, 1, peer);
    rec.feed(&p90);

    let mut p91 = [0u8; 26];
    p91[0] = 0x91;
    rec.feed(&p91);

    let mut p92 = [0u8; 6];
    p92[0] = 0x92;
    p92[1] = 0;
    put_u32(&mut p92, 2, peer);
    rec.feed(&p92);

    // 0x94 base skills (valid + highest + dropped mixed).
    let mut p94 = [0u8; 15];
    p94[0] = 0x94;
    p94[1] = 3;
    put_u32(&mut p94, 2, own);
    put_u16(&mut p94, 6, 0);
    p94[8] = 1;
    put_u16(&mut p94, 9, hi_skill);
    p94[11] = 1;
    put_u16(&mut p94, 12, drop_skill);
    p94[14] = 1;
    rec.feed(&p94);

    let mut p95 = [0u8; 13];
    p95[0] = 0x95;
    rec.feed(&p95);

    let mut p96 = [0u8; 9];
    p96[0] = 0x96;
    rec.feed(&p96);

    rec.feed(&[0x97]);

    for mc in [0xFFFFu16, hi_mon, drop_mon] {
        let mut p98 = [0u8; 7];
        p98[0] = 0x98;
        put_u32(&mut p98, 1, mon);
        put_u16(&mut p98, 5, mc);
        rec.feed(&p98);
    }

    for sk in [0u16, hi_skill, drop_skill] {
        let mut p99 = [0u8; 16];
        p99[0] = 0x99;
        p99[1] = 1;
        put_u32(&mut p99, 2, mon);
        put_u16(&mut p99, 6, sk);
        p99[8] = 1;
        p99[9] = 0;
        put_u32(&mut p99, 10, own);
        rec.feed(&p99);

        let mut p9a = [0u8; 17];
        p9a[0] = 0x9A;
        p9a[1] = 1;
        put_u32(&mut p9a, 2, mon);
        put_u32(&mut p9a, 6, u32::from(sk));
        p9a[10] = 1;
        put_u16(&mut p9a, 11, 100);
        put_u16(&mut p9a, 13, 100);
        rec.feed(&p9a);
    }

    let mut p9b = [0u8; 7];
    p9b[0] = 0x9B;
    put_u16(&mut p9b, 1, 0xFFFF);
    rec.feed(&p9b);

    // 0x9E..0xA2 monster stats (valid and D2R-only dropped).
    for st in [0u8, 183] {
        let mut p9e = [0u8; 7];
        p9e[0] = 0x9E;
        p9e[1] = st;
        put_u32(&mut p9e, 2, mon);
        p9e[6] = 5;
        rec.feed(&p9e);

        let mut p9f = [0u8; 8];
        p9f[0] = 0x9F;
        p9f[1] = st;
        put_u32(&mut p9f, 2, mon);
        put_u16(&mut p9f, 6, 5);
        rec.feed(&p9f);

        let mut pa0 = [0u8; 10];
        pa0[0] = 0xA0;
        pa0[1] = st;
        put_u32(&mut pa0, 2, mon);
        put_u32(&mut pa0, 6, 5);
        rec.feed(&pa0);

        let mut pa1 = [0u8; 7];
        pa1[0] = 0xA1;
        pa1[1] = st;
        put_u32(&mut pa1, 2, mon);
        pa1[6] = 1;
        rec.feed(&pa1);

        let mut pa2 = [0u8; 8];
        pa2[0] = 0xA2;
        pa2[1] = st;
        put_u32(&mut pa2, 2, mon);
        put_u16(&mut pa2, 6, 1);
        rec.feed(&pa2);
    }

    // 0xA3..0xA5 progressive skill, monster precache, force stop skill.
    for sk in [0u16, hi_skill, drop_skill] {
        let mut pa3 = [0u8; 24];
        pa3[0] = 0xA3;
        pa3[1] = 1;
        put_u16(&mut pa3, 2, sk);
        put_u16(&mut pa3, 4, 1);
        pa3[6] = 1;
        put_u32(&mut pa3, 7, mon);
        pa3[11] = 0;
        put_u32(&mut pa3, 12, own);
        rec.feed(&pa3);

        let mut pa5 = [0u8; 8];
        pa5[0] = 0xA5;
        pa5[1] = 1;
        put_u32(&mut pa5, 2, mon);
        put_u16(&mut pa5, 6, sk);
        rec.feed(&pa5);
    }
    for mc in [0u16, hi_mon, 742, drop_mon] {
        let mut pa4 = [0u8; 3];
        pa4[0] = 0xA4;
        put_u16(&mut pa4, 1, mc);
        rec.feed(&pa4);
    }

    // 0xA7..0xAA and wide states (0xEC ch 65535) targeting existing monster guid 10.
    let native_width = |s: u16| tables.native_width(s);
    let hi_state = find_highest_mapped(&maps, Table::States);
    let drop_state = find_dropped(&maps, Table::States);
    let stat_list = vec![
        StateStat { stat: 0, param: 0, value: 0 },
        StateStat { stat: hi_stat, param: 0, value: 0 },
        StateStat { stat: 200, param: 0, value: 1 },
    ];
    for st in [1u16, 200, hi_state, drop_state] {
        for msg in [
            StateMessage::On { unit_type: 1, unit_id: mon, state: st },
            StateMessage::Set { unit_type: 1, unit_id: mon, state: st, stats: stat_list.clone() },
            StateMessage::Off { unit_type: 1, unit_id: mon, state: st },
        ] {
            if let Ok(raw) = msg.encode_for_profile(DataProfile::D2r34Extended, native_width) {
                if st >= 255 {
                    if let Some(payload) = raw.get(5..) {
                        rec.feed_wide(payload);
                    }
                } else {
                    rec.feed(&raw);
                }
            }
        }
    }
    let all_msg = StateMessage::All { unit_type: 1, unit_id: mon, states: vec![(1, None), (2, Some(stat_list))] };
    if let Ok(raw) = all_msg.encode_for_profile(DataProfile::D2r34Extended, native_width) {
        rec.feed(&raw);
    }
    // Stat 350 (skill id value) in 0xA8 and stat 355 (monster class value) in state 142.
    for msg in [
        StateMessage::Set { unit_type: 0, unit_id: own, state: 3, stats: vec![StateStat { stat: 350, param: 0, value: 429 }] },
        StateMessage::Set { unit_type: 1, unit_id: mon, state: 142, stats: vec![StateStat { stat: 355, param: 0, value: 743 }] },
    ] {
        if let Ok(raw) = msg.encode_for_profile(DataProfile::D2r34Extended, native_width) {
            rec.feed(&raw);
        }
    }

    // 0xAB unit heal, 0x0A remove temp unit, 0x5C peer left.
    let mut pab = [0u8; 7];
    pab[0] = 0xAB;
    pab[1] = 1;
    put_u32(&mut pab, 2, mon);
    pab[6] = 100;
    rec.feed(&pab);

    let mut p0a = [0u8; 6];
    p0a[0] = 0x0A;
    p0a[1] = 1;
    put_u32(&mut p0a, 2, 99);
    rec.feed(&p0a);

    let mut p5c = [0u8; 5];
    p5c[0] = 0x5C;
    put_u32(&mut p5c, 1, 3);
    rec.feed(&p5c);

    let mut writer = BufWriter::new(File::create(out_path)?);
    for frame in &rec.frames {
        let len = u16::try_from(frame.len())?;
        writer.write_all(&len.to_le_bytes())?;
        writer.write_all(frame)?;
    }
    writer.flush()?;
    println!("wrote {} translated frames from {} native messages to {out_path}", rec.frames.len(), rec.native_sent);
    Ok(())
}
