//! Proofs against the real tables of the realm and of the 1.14d game, read from two folders. Names alone say which rows are
//! the same thing; the id maps have to agree with them, and then every row of every table goes through the translation.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use std::collections::{BTreeMap, HashMap};
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::{Arc, OnceLock};

use common::expect::{Judge, every_monster, every_row, every_stat};
use d2_gs::monsters::component_bits;
use d2_gs::unit_states::SendWidth;
use xplay_core::maps::{Classic, MapBundle, Table};
use xplay_world::tables::{SkillRow, StatRow};
use xplay_world::{EngineTables, Tables};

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

/// What is shown for something that only D2R has: native row, 1.14d row, count of native rows from there on.
const STAND_INS: &[(Table, u16, u16, u16)] = &[
    (Table::Missiles, 686, 620, 3),
    (Table::Missiles, 693, 464, 1),
    (Table::Missiles, 699, 620, 6),
    (Table::Missiles, 705, 464, 1),
    // The three pets.
    (Table::MonStats, 742, 53, 1),
    (Table::MonStats, 743, 11, 1),
    (Table::MonStats, 744, 546, 1),
    (Table::MonStats2, 614, 53, 1),
    (Table::MonStats2, 615, 11, 1),
    (Table::MonStats2, 616, 546, 1),
    (Table::PetType, 20, 20, 1),
    (Table::PetType, 21, 6, 1),
    (Table::Skills, 373, 401, 1),
    (Table::Skills, 375, 429, 1),
    (Table::Skills, 376, 401, 2),
    (Table::Skills, 379, 697, 1),
    (Table::Skills, 380, 429, 1),
    (Table::Skills, 381, 685, 1),
    (Table::Skills, 382, 697, 1),
    (Table::Skills, 384, 447, 7),
    (Table::Skills, 391, 0, 1),
    (Table::Skills, 392, 242, 1),
    (Table::Skills, 393, 697, 1),
    (Table::Skills, 394, 429, 1),
    (Table::Skills, 395, 533, 1),
    (Table::Skills, 396, 812, 1),
    (Table::Skills, 398, 429, 1),
    (Table::Skills, 399, 697, 2),
    (Table::Skills, 401, 812, 1),
    (Table::Skills, 402, 697, 1),
    (Table::Skills, 416, 0, 4),
    (Table::Skills, 421, 239, 2),
];

/// Native rows that have no 1.14d row although one has the same name: that one is another native row's, which D2R names
/// a second time or with an ending of its own.
const TAKEN: &[(Table, u16)] = &[
    (Table::ItemTypes, 1),
    (Table::Missiles, 722),
    (Table::Objects, 583),
    (Table::Objects, 584),
    (Table::Objects, 585),
    (Table::Objects, 586),
    (Table::Skills, 394),
    (Table::Skills, 401),
    (Table::Skills, 402),
    (Table::Sounds, 11917),
];

/// 1.14d rows that are no native row: the second one without a name.
const NOT_NATIVE: &[(Table, u16)] = &[(Table::ItemTypes, 1), (Table::SuperUniques, 42)];

/// Whether D2R's name is the 1.14d one, as D2R changes some.
fn same_name(table: Table, native: &str, classic: &str) -> bool {
    let (a, b) = (native.to_ascii_lowercase(), classic.to_ascii_lowercase());
    let of_the_mod = |end: &str| end.len() == 4 && end.starts_with('_') && end[1..].bytes().all(|b| b.is_ascii_lowercase());
    a == b
        || match table {
            // The mod's name before a colon.
            Table::Objects => a.split_once(':').is_some_and(|(before, tail)| !before.is_empty() && tail == b),
            // Long ones are cut to 24 letters, then a line and five digits.
            Table::ItemStatCost => {
                let hashed = |end: &str| end.strip_prefix('_').is_some_and(|end| end.bytes().all(|b| b.is_ascii_hexdigit()));
                a.len() == 30 && b.len() > 30 && b.starts_with(&a[..24]) && hashed(&a[24..])
            }
            // Three letters of the mod at the end, where D2R has one of that name itself.
            Table::Skills => a.strip_prefix(&b).is_some_and(of_the_mod),
            // Or D2R spells the second and the fifth letter as they should be.
            Table::Missiles => {
                let other: Vec<_> = a.bytes().zip(b.bytes()).enumerate().filter(|(_, (a, b))| a != b).collect();
                a.strip_prefix(&b).is_some_and(of_the_mod)
                    || (a.len() == b.len() && other == [(1, (b'i', b'e')), (4, (b'a', b'i'))])
            }
            // The first row, for no type at all.
            Table::ItemTypes => (a.as_str(), b.as_str()) == ("any", "none"),
            _ => false,
        }
}

struct RealTables {
    tables: Arc<Tables>,
    native_stats: Vec<SendWidth>,
    native_monsters: Vec<u16>,
    native_looks: Vec<[u8; 16]>,
    native_keys: HashMap<Table, Vec<String>>,
    classic_keys: HashMap<Table, Vec<String>>,
}

impl RealTables {
    fn get() -> &'static Self {
        static TABLES: OnceLock<RealTables> = OnceLock::new();
        TABLES.get_or_init(Self::load)
    }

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
        let mut max_levels: Vec<u8> =
            c_chars.rows.iter().map(|r| c_exp.int(exp_row0, c_exp.col(c_chars.cell(r, class_col))) as u8).collect();
        // The client makes the class 7 row at load; it levels like the first class.
        max_levels.extend(max_levels.first().copied());

        let engine = EngineTables { stats, monsters, looks, skills, objects, item_states, max_levels };
        let maps = Arc::new(MapBundle::median().expect("load median.map"));
        let tables = Arc::new(Tables::new(maps, engine).expect("Tables::new with real 1.14d tables"));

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

        let key_specs: [(Table, &str, &str); 14] = [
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
            (Table::ItemTypes, "itemtypes", "itemtype"),
            (Table::Properties, "properties", "code"),
        ];
        let mut native_keys = HashMap::new();
        let mut classic_keys = HashMap::new();
        for (table, stem, col) in key_specs {
            native_keys.insert(table, Tsv::load(&native_dir, stem).keys(col));
            classic_keys.insert(table, Tsv::load(&classic_dir, stem).keys(col));
        }
        classic_keys.entry(Table::CharStats).or_default().push("Warlock".into());

        Self { tables, native_stats, native_monsters, native_looks, native_keys, classic_keys }
    }
}

#[test]
#[ignore = "needs XPLAY_NATIVE_TABLES and XPLAY_CLASSIC_TABLES"]
fn the_id_maps_go_by_the_names() {
    let real = RealTables::get();
    let maps = real.tables.maps();
    let (mut stand_ins, mut taken, mut not_native) = (Vec::new(), Vec::new(), Vec::new());
    for &table in Table::ALL {
        let (native, classic) = (&real.native_keys[&table], &real.classic_keys[&table]);
        assert_eq!((native.len(), classic.len()), (maps.native_rows(table), maps.classic_rows(table)), "{}", table.name());
        // Rows with one name keep their order.
        let mut last = BTreeMap::new();
        let mut free = vec![true; classic.len()];
        for (n, name) in native.iter().enumerate() {
            let what = format!("{} {n} ({name})", table.name());
            let there = classic.iter().any(|other| other.eq_ignore_ascii_case(name));
            match maps.to_classic(table, n as u32) {
                Classic::Same(c) => {
                    let other = &classic[usize::from(c)];
                    assert!(same_name(table, name, other), "{what} is not {c} ({other})");
                    assert!(std::mem::replace(&mut free[usize::from(c)], false), "{what}: {c} is another row's");
                    assert!(
                        last.insert(other.to_ascii_lowercase(), c).is_none_or(|before| before < c),
                        "{what}: {c} is out of order"
                    );
                    assert_eq!(maps.to_native(table, c.into()), Some(n as u16), "{what} does not come back");
                }
                Classic::StandIn(c) => {
                    stand_ins.push((table, n as u16, c));
                    taken.extend(there.then_some((table, n as u16)));
                }
                Classic::Dropped => taken.extend(there.then_some((table, n as u16))),
                Classic::Unknown => panic!("{what} is not in the map"),
            }
        }
        not_native.extend(free.iter().enumerate().filter(|(_, free)| **free).map(|(c, _)| (table, c as u16)));
    }
    let want: Vec<_> =
        STAND_INS.iter().flat_map(|&(table, n, c, count)| (0..count).map(move |step| (table, n + step, c))).collect();
    stand_ins.sort_by_key(|&(table, n, _)| (table.name(), n));
    assert_eq!(stand_ins, want);
    // The engine ends the game on a player with an animation that players don't have.
    let skills = stand_ins.iter().filter(|stand_in| stand_in.0 == Table::Skills);
    assert!(skills.into_iter().all(|&(_, _, c)| real.tables.engine().skills[usize::from(c)].anim < 20));
    assert_eq!(taken, TAKEN);
    assert_eq!(not_native, NOT_NATIVE);
}

#[test]
#[ignore = "needs XPLAY_NATIVE_TABLES and XPLAY_CLASSIC_TABLES"]
fn native_widths_are_those_of_the_real_tables() {
    let real = RealTables::get();
    for (stat, &width) in real.native_stats.iter().enumerate() {
        let got = real.tables.native_width(stat as u16).unwrap_or_default();
        assert_eq!(got.bits, width.bits, "stat {stat}");
        assert!(width.bits == 0 || got == width, "stat {stat}: {got:?}, not {width:?}");
    }
    for (monster, &look) in real.native_monsters.iter().enumerate() {
        let bits = |look: &[u8; 16]| look.map(|choices| component_bits(choices.into()));
        let got = real.tables.native_look(monster as u16).unwrap_or_else(|| panic!("monster {monster} has no look"));
        assert_eq!(bits(got), bits(&real.native_looks[usize::from(look)]), "monster {monster}");
    }
}

#[test]
#[ignore = "needs XPLAY_NATIVE_TABLES and XPLAY_CLASSIC_TABLES"]
fn every_real_row_moves_in_every_message_that_names_it() {
    every_row(&mut Judge::new(RealTables::get().tables.clone()));
}

#[test]
#[ignore = "needs XPLAY_NATIVE_TABLES and XPLAY_CLASSIC_TABLES"]
fn every_real_stat_moves_with_its_width_and_parameter() {
    every_stat(&mut Judge::new(RealTables::get().tables.clone()));
}

#[test]
#[ignore = "needs XPLAY_NATIVE_TABLES and XPLAY_CLASSIC_TABLES"]
fn every_real_monster_moves_with_every_part_and_name() {
    every_monster(&mut Judge::new(RealTables::get().tables.clone()));
}
