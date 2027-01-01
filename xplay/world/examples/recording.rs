// SPDX-License-Identifier: AGPL-3.0-or-later

//! Sends made-up realm messages through the translation and writes what comes out, each with what the engine must make of it.

use std::collections::HashMap;
use std::env;
use std::error::Error;
use std::fs;
use std::path::Path;
use std::sync::Arc;

use d2_gs::d2gs_messages::{ServerMessage as GsServerMessage, s2c};
use d2_gs::item_commands::{ItemGuid, encode_item_stat_for_profile};
use d2_gs::monsters::{
    AssignBits, AssignStop, AssignTables, MonsterClassId, SentStat, ServerUnitId, SuperUniqueId, UniqueInfo, encode_assign_bits,
};
use d2_gs::unit_states::{SendWidth, StateMessage, StateStat};
use d2_tables::DataProfile;
use xplay_core::frames::Frames;
use xplay_core::maps::{MapBundle, Table};
use xplay_core::stash::{OwnItem, Show, StashItem, StashItems, StashView};
use xplay_core::translate::{Fault, ItemTranslator, ModChannel, Output, ServerMessage, Translator};
use xplay_world::tables::{SkillRow, StatRow};
use xplay_world::{EngineTables, Join, Tables, World};

type Res<T> = Result<T, Box<dyn Error>>;

const PARTS: [&str; 16] =
    ["hdv", "trv", "lgv", "rav", "lav", "rhv", "lhv", "shv", "s1v", "s2v", "s3v", "s4v", "s5v", "s6v", "s7v", "s8v"];
const NO_LOOK: u16 = 0xFFFF;
const JOIN: Join = Join { token: 0x1122_3344, game_id: 0x5566, class_id: 1, name: *b"Tester\0\0\0\0\0\0\0\0\0\0" };

/// The realm's row and the 1.14d row of the same thing.
type Pair = (u16, u16);
const STAT: Pair = (368, 183);
const STATE: Pair = (260, 206);
const MONSTER: Pair = (1042, 944);
const PARTED: Pair = (648, 648);
const PARTED_B: Pair = (1282, 1207);
const BOSS: Pair = (80, 81);
const SKILL: Pair = (429, 357);
const SKILL_B: Pair = (430, 358);
const MISSILE: Pair = (1017, 959);
const OVERLAY: Pair = (500, 459);
const SOUND: Pair = (11913, 1248);
const LAST_OBJECT: Pair = (572, 572);
/// The realm's row and the other thing that 1.14d shows for it.
const MONSTER_A: Pair = (742, 53);
const MONSTER_B: Pair = (743, 11);
const SKILL_A: Pair = (421, 239);
const MISSILE_A: Pair = (686, 620);
const MISSILE_B: Pair = (693, 464);
const PET_A: Pair = (20, 20);
const PET_B: Pair = (21, 6);
const CLASS: Pair = (7, 7);
/// Rows that only the realm has, without anything to show for them.
const NO_STAT: u16 = 185;
const NO_STATE: u16 = 200;
const NO_MONSTER: u16 = 734;
const NO_SKILL: u16 = 374;
const NO_MISSILE: u16 = 685;
const NO_OVERLAY: u16 = 293;
const NO_SOUND: u16 = 4900;
const NO_OBJECT: u16 = 573;
/// Its parameter is a skill.
const SKILL_STAT: u16 = 97;
/// Their parameters are what they are named after; the one of a level has a skill too.
const CLASS_STAT: u16 = 83;
const STATE_STAT: u16 = 98;
const MONSTER_STAT: u16 = 155;
const TAB_STAT: u16 = 188;
const LEVEL_STAT: u16 = 195;
const TYPE_STAT: u16 = 342;
const NARROW_STATE: Pair = (232, 186);
const ITEM_TYPE: Pair = (109, 103);
/// No player has its animation.
const STILL_SKILL: u16 = 31;
/// Its value is a skill.
const FROM_SKILL: u16 = 350;
/// Its value is a monster in the state 142.
const TURNS_INTO: u16 = 355;

/// The realm's stat, bits of its value and of its parameter, signed.
const WIDTHS: [(u16, u8, u8, bool); 14] = [
    (1, 11, 0, false),
    (2, 11, 0, false),
    (3, 11, 0, false),
    (SKILL_STAT, 15, 11, true),
    (FROM_SKILL, 11, 0, false),
    (TURNS_INTO, 16, 0, false),
    (STAT.0, 12, 0, true),
    (NO_STAT, 12, 0, true),
    (CLASS_STAT, 5, 3, true),
    (STATE_STAT, 1, 8, false),
    (MONSTER_STAT, 7, 11, false),
    (TAB_STAT, 3, 6, true),
    (LEVEL_STAT, 7, 17, true),
    (TYPE_STAT, 11, 8, true),
];
/// The realm's monster and the number of choices of its parts.
const LOOKS: [(u16, [u8; 16]); 3] = [
    (PARTED.0, [5, 3, 0, 3, 3, 0, 1, 1, 3, 3, 3, 3, 1, 0, 0, 0]),
    (PARTED_B.0, [3, 3, 3, 3, 3, 1, 4, 0, 3, 3, 3, 0, 0, 0, 0, 0]),
    (MONSTER_A.0, [0, 1, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]),
];

fn width(stat: u16) -> Option<SendWidth> {
    let &(_, bits, param_bits, signed) = WIDTHS.iter().find(|w| w.0 == stat)?;
    Some(SendWidth { bits, param_bits, signed })
}

struct Native;

impl AssignTables for Native {
    fn comp_info(&self, class: MonsterClassId, component: usize) -> Option<u32> {
        LOOKS.iter().find(|l| l.0 == class.0)?.1.get(component).map(|&n| n.into())
    }
    fn stat_send_bits(&self, stat: u16) -> Option<(u8, u8)> {
        width(stat).map(|w| (w.param_bits, w.bits))
    }
}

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

impl StashItems for NoItems {
    fn own(&self) -> Vec<OwnItem> {
        Vec::new()
    }
    fn read(&self, _: &[u8]) -> Result<StashView, Fault> {
        Ok(StashView::default())
    }
    fn show(&mut self, _: &StashItem, _: u32, _: Show, _: &mut Frames) -> bool {
        false
    }
    fn stacks(&self, _: [u8; 4]) -> bool {
        false
    }
}

/// The same tables as MakeWorldTables() of the harness.
fn made_up_rows(maps: &MapBundle) -> EngineTables {
    let rows = |table| maps.classic_rows(table);
    let send = |n: usize| match n {
        0..=3 => (11, 0, false),
        4 | 12 | 350 => (9, 0, false),
        97 => (15, 11, true),
        183 => (12, 0, true),
        355 => (16, 0, false),
        83 => (5, 3, true),
        98 => (1, 8, false),
        155 => (7, 11, false),
        188 => (3, 6, true),
        195 => (7, 17, true),
        342 => (11, 8, true),
        _ => (1 + (n % 32) as u8, if n.is_multiple_of(5) || n == 151 { 16 } else { 0 }, n.is_multiple_of(3)),
    };
    let parts = |n: usize| match n {
        53 => [0, 1, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
        1207 => [1, 1, 1, 1, 1, 1, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0],
        _ => std::array::from_fn(|c| ((n + c) % 9) as u8),
    };
    EngineTables {
        stats: (0..rows(Table::ItemStatCost))
            .map(|n| {
                let (bits, param_bits, signed) = send(n);
                let encode = match n {
                    97 => 1,
                    195 => 2,
                    _ => 0,
                };
                StatRow { send: SendWidth { bits, param_bits, signed }, encode }
            })
            .collect(),
        monsters: (0..rows(Table::MonStats)).map(|n| (n % rows(Table::MonStats2)) as u16).collect(),
        looks: (0..rows(Table::MonStats2)).map(parts).collect(),
        skills: (0..rows(Table::Skills))
            .map(|n| SkillRow { anim: if n == 31 { 0xFF } else { (n % 20) as u8 }, charges: n % 7 == 0, starts: n % 2 == 0 })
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
    fn load(dir: &Path, stem: &str) -> Res<Self> {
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

    fn col(&self, name: &str) -> Res<usize> {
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

fn load_real_engine(classic_dir: &Path) -> Res<EngineTables> {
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

    let looks = (0..c_mon2.rows.len()).map(|at| parts(&c_mon2, at)).collect::<Res<Vec<_>>>()?;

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

/// Choices of each part in a row of monstats2.
fn parts(looks: &Tsv, at: usize) -> Res<[u8; 16]> {
    let row = looks.rows.get(at).ok_or("no such look")?;
    let mut counts = [0; 16];
    for (count, name) in counts.iter_mut().zip(PARTS) {
        let choices = looks.cell(row, looks.col(name)?).trim_matches('"').split(',').map(str::trim);
        *count = choices.filter(|c| !c.is_empty() && c.len() <= 4).take(12).count() as u8;
    }
    Ok(counts)
}

/// Compares the numbers above with the tables of both games. A complaint has numbers only.
fn check_numbers(native: &Path, classic: &Path) -> Res<()> {
    type Named<'a> = (&'a str, &'a str, &'a [Pair], &'a [u16]);
    let tables: [Named<'_>; 12] = [
        ("itemstatcost", "stat", &[STAT, (1, 1), (SKILL_STAT, SKILL_STAT), (FROM_SKILL, FROM_SKILL)], &[NO_STAT]),
        (
            "itemstatcost",
            "stat",
            &[CLASS_STAT, STATE_STAT, MONSTER_STAT, TAB_STAT, LEVEL_STAT, TYPE_STAT].map(|stat| (stat, stat)),
            &[],
        ),
        ("states", "state", &[STATE, NARROW_STATE, (142, 142)], &[NO_STATE]),
        ("monstats", "id", &[MONSTER, PARTED, PARTED_B, (0, 0)], &[NO_MONSTER, MONSTER_A.0, MONSTER_B.0]),
        ("superuniques", "superunique", &[BOSS], &[]),
        ("skills", "skill", &[SKILL, SKILL_B, (0, 0), (27, 27), (STILL_SKILL, STILL_SKILL)], &[NO_SKILL, SKILL_A.0]),
        ("missiles", "missile", &[MISSILE, (1, 1)], &[NO_MISSILE, MISSILE_A.0, MISSILE_B.0]),
        ("overlay", "overlay", &[OVERLAY, (1, 1)], &[NO_OVERLAY]),
        ("sounds", "sound", &[SOUND, (1, 1)], &[NO_SOUND]),
        ("charstats", "class", &[(0, 0), (2, 2)], &[CLASS.0]),
        ("itemtypes", "itemtype", &[ITEM_TYPE], &[]),
        ("pettype", "pet type", &[(0, 0), (7, 7)], &[PET_A.0, PET_B.0]),
    ];
    for (stem, column, same, only) in tables {
        let (n, c) = (Tsv::load(native, stem)?, Tsv::load(classic, stem)?);
        let (n_col, c_col) = (n.col(column)?, c.col(column)?);
        let name = |t: &Tsv, col, at: u16| t.rows.get(usize::from(at)).map(|r| t.cell(r, col).to_ascii_lowercase());
        for &(from, to) in same {
            if name(&n, n_col, from).is_none() || name(&n, n_col, from) != name(&c, c_col, to) {
                return Err(format!("{stem}: {from} and {to} are not the same thing").into());
            }
        }
        for &row in only {
            let wanted = name(&n, n_col, row).filter(|n| !n.is_empty()).ok_or_else(|| format!("{stem}: no row {row}"))?;
            if c.rows.iter().any(|r| c.cell(r, c_col).eq_ignore_ascii_case(&wanted)) {
                return Err(format!("{stem}: 1.14d has {row} too").into());
            }
        }
    }
    let objects = [Tsv::load(native, "objects")?.rows.len(), Tsv::load(classic, "objects")?.rows.len()];
    if objects.map(|n| n > usize::from(NO_OBJECT)) != [true, false] || objects.iter().any(|&n| n <= usize::from(LAST_OBJECT.1)) {
        return Err(format!("objects: {objects:?} rows").into());
    }
    let stats = Tsv::load(native, "itemstatcost")?;
    let columns = [stats.col("send bits")?, stats.col("send param bits")?, stats.col("signed")?];
    for (stat, bits, param_bits, signed) in WIDTHS {
        let row = stats.rows.get(usize::from(stat)).ok_or("no such stat")?;
        let found = columns.map(|col| stats.int(row, col));
        if found != [bits.into(), param_bits.into(), signed.into()] {
            return Err(format!("itemstatcost: {stat} is sent as {found:?}").into());
        }
    }
    let (monsters, looks) = (Tsv::load(native, "monstats")?, Tsv::load(native, "monstats2")?);
    let (look_of, id) = (monsters.col("monstatsex")?, looks.col("id")?);
    for (monster, counts) in LOOKS {
        let row = monsters.rows.get(usize::from(monster)).ok_or("no such monster")?;
        let look = monsters.cell(row, look_of);
        let at = looks.rows.iter().position(|r| looks.cell(r, id).eq_ignore_ascii_case(look)).ok_or("no such look")?;
        let found = parts(&looks, at)?;
        if found != counts {
            return Err(format!("monstats2: {monster} has parts {found:?}").into());
        }
    }
    println!("the numbers of the recorder agree with both sets of tables");
    Ok(())
}

/// What the harness reads from the engine; the numbers are those of `Is` there.
#[derive(Clone, Copy)]
enum Is {
    Exists = 1,
    Class,
    Stat,
    State,
    StateStats,
    StateStat,
    Level,
    Charges,
    LeftHand,
    RightHand,
    CurrentSkill,
    Target,
    CastX,
    CastY,
    Overlay,
    SpawnClass,
    PortalArea,
    OwnerType,
    Owner,
    PartyArea,
    PartyLife,
    PortalFrom,
    PortalTo,
    PetKind,
    Difficulty,
    Expansion,
    Loaded,
    Left,
    MissileOwnerType,
    MissileOwner,
    LeftItem,
    Name,
    X,
    Y,
    MissileRange,
    MissilePierce,
    Argument = 64,
}

/// The engine's functions whose arguments the harness keeps; the numbers are those of `Call` there.
#[derive(Clone, Copy)]
enum Call {
    CreateMonster = 1,
    ItemStat,
    Hotkey,
    CastOnUnit,
    CastAtPoint,
    Progress,
    StopSound,
    Precache,
    Cursor,
    LoadAct,
    AddRoom,
    RemoveRoom,
    LoadCofs,
    CreateMissile,
    Event,
    PlaySound,
    Talk,
    Send,
    Connection,
}

type Fact = (u8, [u16; 3], i32);
/// Kind and number of a unit. The harness has two kinds of its own.
type Unit = (u8, u32);
const ROSTER: u8 = 6;
const PETS: u8 = 7;
const NOBODY: Unit = (0xFF, 0);
const OWN: Unit = (0, 1);
const PEER: Unit = (0, 2);
/// Its number is a skill that moves.
const THIRD: Unit = (0, SKILL.0 as u32);
const MON: Unit = (1, 10);
const PET: Unit = (1, 15);
const OBJ: Unit = (2, 20);
const ITEM: Unit = (4, 30);
const PORTAL: u32 = 21;
const FAR_PORTAL: u32 = 24;
const LEFT_OUT: u32 = 23;
const MERC: u32 = 43;

/// `at` says which one: a stat and its parameter, a state, a state with a stat and its parameter, a skill.
fn is(what: Is, at: &[u16], value: i32) -> Fact {
    let mut all = [0; 3];
    all.iter_mut().zip(at).for_each(|(to, &from)| *to = from);
    (what as u8, all, value)
}

/// The one call of a function that a message leads to, with its arguments from the first on.
fn call(function: Call, arguments: &[i32]) -> Vec<Fact> {
    let numbered = (0..).zip(arguments);
    numbered.map(|(n, &value)| is(Is::Argument, &[function as u16, n], value)).collect()
}

#[derive(Clone)]
enum V {
    B(u8),
    W(u16),
    D(u32),
    S(&'static [u8]),
}
use V::{B, D, S, W};

/// A message of `length` bytes that are 0 but for the given ones.
fn msg(id: u8, length: usize, fields: &[(usize, V)]) -> Vec<u8> {
    let mut all = vec![0; length];
    for (at, value) in std::iter::once(&(0, B(id))).chain(fields) {
        let bytes = match value {
            B(v) => vec![*v],
            W(v) => v.to_le_bytes().to_vec(),
            D(v) => v.to_le_bytes().to_vec(),
            S(v) => v.to_vec(),
        };
        all.iter_mut().skip(*at).zip(bytes).for_each(|(to, from)| *to = from);
    }
    all
}

/// What has to come of a message; the numbers are those of `Kind` in the harness.
#[derive(Clone, Copy, PartialEq)]
enum Kind {
    Nothing,
    NoFault,
    Facts,
    /// The engine sends this one, and the translation has read it.
    FromEngine,
}

struct Step {
    id: u8,
    kind: Kind,
    unit: Unit,
    stopped: &'static str,
    frames: Vec<Vec<u8>>,
    facts: Vec<Fact>,
}

struct Recorder {
    world: World<NoItems>,
    steps: Vec<Step>,
}

impl Recorder {
    fn step(&mut self, id: u8, message: ServerMessage<'_>, kind: Kind, unit: Unit, facts: Vec<Fact>) {
        let mut out = Output::default();
        let stopped = self.world.server_message(message, &mut out).err().map_or("", |fault| fault.what);
        let frames = out.to_engine.iter().map(<[u8]>::to_vec).collect();
        self.steps.push(Step { id, kind, unit, stopped, frames, facts });
    }

    fn feed(&mut self, raw: &[u8], unit: Unit, facts: impl Into<Vec<Fact>>) {
        let facts = facts.into();
        let kind = if facts.is_empty() { Kind::NoFault } else { Kind::Facts };
        self.step(raw.first().copied().unwrap_or(0), ServerMessage::Packet(raw), kind, unit, facts);
    }

    /// Comes out as another message than it went in.
    fn becomes(&mut self, id: u8, raw: &[u8], unit: Unit, facts: Vec<Fact>) {
        self.step(id, ServerMessage::Packet(raw), Kind::Facts, unit, facts);
    }

    fn nothing(&mut self, raw: &[u8]) {
        self.step(raw.first().copied().unwrap_or(0), ServerMessage::Packet(raw), Kind::Nothing, NOBODY, Vec::new());
    }

    /// A state above the ones a message has room for comes on a channel of its own.
    fn wide(&mut self, frame: &[u8], unit: Unit, facts: impl Into<Vec<Fact>>) {
        let payload = frame.get(5..).unwrap_or_default();
        let message = ServerMessage::Mod { channel: ModChannel::WideStates, payload };
        self.step(payload.first().copied().unwrap_or(0), message, Kind::Facts, unit, facts.into());
    }

    fn engine_sends(&mut self, raw: &[u8], unit: Unit, facts: Vec<Fact>) {
        let mut out = Output::default();
        let stopped = self.world.engine_message(raw, &mut out).err().map_or("", |fault| fault.what);
        let id = raw.first().copied().unwrap_or(0);
        self.steps.push(Step { id, kind: Kind::FromEngine, unit, stopped, frames: vec![raw.to_vec()], facts });
    }
}

struct Monster {
    guid: u32,
    class: Pair,
    parts: Option<([u8; 16], [u8; 16])>,
    /// The kinds of 1.14d as flags.
    flags: i32,
    unique: Option<UniqueInfo>,
    boss: u16,
    stored_owner: Option<u32>,
    stats: Vec<SentStat>,
    facts: Vec<Fact>,
}

const LIFE: u8 = 100;

fn plain_monster(guid: u32, class: Pair) -> Monster {
    let (parts, unique, stored_owner) = (None, None, None);
    Monster { guid, class, parts, flags: 0, unique, boss: 0, stored_owner, stats: Vec::new(), facts: Vec::new() }
}

impl Monster {
    fn message(&self) -> Res<Vec<u8>> {
        let bits = AssignBits {
            mode: 1,
            components: self.parts.map(|(sent, _)| sent),
            unique: self.unique.clone(),
            stored_owner: self.stored_owner,
            stats: self.stats.clone(),
            padding_bits: self.stats.is_empty().into(),
            stop: AssignStop::Complete,
        };
        let class_id = self.class.0;
        let bits = encode_assign_bits(MonsterClassId(class_id), &bits, Some(&Native)).map_err(|e| format!("0xAC: {e:?}"))?;
        let new = s2c::AssignNpc { unit_id: self.guid, class_id, x: self.x(), y: 118, life: LIFE, bits };
        Ok(GsServerMessage::AssignNpc(new).encode())
    }

    fn x(&self) -> u16 {
        100 + self.guid as u16
    }

    /// The call that makes the monster, its life, and the number of its own stats.
    fn expected(&self) -> Vec<Fact> {
        let unique = self.unique.as_ref();
        let owner = unique.and_then(|u| u.hireling_owner).map_or(-1, |owner| owner.0 as i32);
        let seed = unique.map_or(0, |u| u.name_seed.into());
        let (guid, class) = (self.guid as i32, self.class.1.into());
        let mut arguments = vec![guid, class, self.x().into(), 118, 1, self.flags, owner, seed, self.boss.into(), 0];
        arguments.extend([self.parts.is_some(), unique.is_some()].map(i32::from));
        arguments.extend(self.parts.map_or([0; 16], |(_, shown)| shown).map(i32::from));
        let modifiers = unique.map_or(&[][..], |u| &u.umods);
        arguments.extend((0..9).map(|n| modifiers.get(n).map_or(0, |&m| i32::from(m))));
        let mut all = call(Call::CreateMonster, &arguments);
        all.extend([is(Is::Stat, &[6], i32::from(LIFE) << 8), is(Is::Stat, &[7], 0x8000)]);
        all.push(is(Is::StateStats, &[0], self.facts.len() as i32));
        if let Some(owner) = self.stored_owner {
            all.extend([is(Is::OwnerType, &[], 0), is(Is::Owner, &[], owner as i32)]);
        }
        all.extend(&self.facts);
        all
    }
}

fn state(message: StateMessage) -> Res<Vec<u8>> {
    message.encode_for_profile(DataProfile::D2r34Extended, width).map_err(|e| format!("a state: {e:?}").into())
}

/// The state on a unit with exactly these stats, each with its parameter.
fn has_state(state: u16, stats: &[(u16, u16, i32)]) -> Vec<Fact> {
    let mut all = vec![is(Is::State, &[state], 1), is(Is::StateStats, &[state], stats.len() as i32)];
    all.extend(stats.iter().map(|&(stat, param, value)| is(Is::StateStat, &[state, stat, param], value)));
    all
}

fn sent(stats: &[(u16, u16, i32)]) -> Vec<StateStat> {
    stats.iter().map(|&(stat, param, value)| StateStat { stat, param: param.into(), value }).collect()
}

fn game_starts(rec: &mut Recorder) {
    rec.feed(&[0xAF, 1], NOBODY, call(Call::Connection, &[0xAF, 0]));
    rec.nothing(&[0xAF, 1]);
    rec.feed(&[0x00], NOBODY, []);
    let mode = [is(Is::Difficulty, &[], 1), is(Is::Expansion, &[], 1)];
    rec.feed(&msg(0x01, 8, &[(1, B(1)), (6, B(1)), (7, B(1))]), NOBODY, mode);
    let act = msg(0x03, 12, &[(2, D(0x1234_5678)), (6, W(2)), (8, D(0x55))]);
    rec.feed(&act, NOBODY, call(Call::LoadAct, &[0, 0x1234_5678, 0x55, 2]));
    rec.feed(&[0x02], NOBODY, []);
    rec.feed(&msg(0x0B, 6, &[(2, D(OWN.1))]), OWN, []);
    rec.feed(&msg(0x07, 6, &[(1, W(10)), (3, W(11)), (5, B(2))]), NOBODY, call(Call::AddRoom, &[2, 10, 11]));
    rec.feed(&[0x04], NOBODY, []);
    for (guid, class, shown, name) in [(OWN.1, 0, 0, b"Hero"), (PEER.1, CLASS.0, CLASS.1, b"Lock")] {
        let joined = msg(0x5B, 36, &[(1, W(36)), (3, D(guid)), (7, B(class as u8)), (8, S(name)), (24, W(50))]);
        rec.feed(&joined, (ROSTER, guid), [is(Is::Class, &[], shown.into())]);
    }
    let player = msg(0x59, 26, &[(1, D(THIRD.1)), (5, B(CLASS.0 as u8)), (6, S(b"Peer")), (22, W(104)), (24, W(106))]);
    let named = is(Is::Name, &[], i32::from_le_bytes(*b"Peer"));
    rec.feed(&player, THIRD, [is(Is::Class, &[], CLASS.1.into()), named, is(Is::X, &[], 104), is(Is::Y, &[], 106)]);
}

fn monsters(rec: &mut Recorder) -> Res<()> {
    let stat = |stat, param, value| SentStat { stat, param, value };
    let own = |stat, param, value| is(Is::StateStat, &[0, stat, param], value);
    let mut parts = [[0; 16]; 2];
    let [sent_parts, shown_parts] = &mut parts;
    for (part, choice, shown) in [(3, 2, 2), (4, 1, 1), (8, 2, 2), (10, 1, 0)] {
        sent_parts.iter_mut().skip(part).take(1).for_each(|p| *p = choice);
        shown_parts.iter_mut().skip(part).take(1).for_each(|p| *p = shown);
    }
    let [sent_parts, shown_parts] = parts;
    let one_part = std::array::from_fn(|part| if part == 5 { 5 } else { 0 });
    let all = [
        Monster {
            stored_owner: Some(OWN.1),
            stats: vec![stat(1, 0, 7), stat(STAT.0, 0, 0x1000 - 5), stat(SKILL_STAT, SKILL.0.into(), 3)],
            facts: vec![own(1, 0, 7), own(STAT.1, 0, -5), own(SKILL_STAT, SKILL.1, 3)],
            ..plain_monster(11, (0, 0))
        },
        Monster {
            flags: 2 | 8,
            unique: Some(UniqueInfo {
                unique: true,
                superunique: true,
                superunique_id: Some(SuperUniqueId(BOSS.0)),
                umods: vec![5, 8, 17],
                name_seed: 42,
                ..UniqueInfo::default()
            }),
            boss: BOSS.1,
            ..plain_monster(12, MONSTER)
        },
        Monster {
            parts: Some((one_part, one_part)),
            flags: 16,
            unique: Some(UniqueInfo { minion: true, umods: vec![6], name_seed: 7, ..UniqueInfo::default() }),
            ..plain_monster(13, MONSTER_A)
        },
        Monster {
            parts: Some((sent_parts, shown_parts)),
            flags: 8,
            unique: Some(UniqueInfo {
                unique: true,
                umods: vec![9, 25],
                name_seed: 99,
                hireling_owner: Some(ServerUnitId(PEER.1)),
                ..UniqueInfo::default()
            }),
            stats: vec![stat(2, 0, 9), stat(FROM_SKILL, 0, SKILL.0.into())],
            facts: vec![own(2, 0, 9), own(FROM_SKILL, 0, SKILL.1.into())],
            ..plain_monster(17, PARTED)
        },
        Monster {
            parts: Some((std::array::from_fn(|part| if part == 6 { 3 } else { 0 }), [0; 16])),
            stats: vec![stat(1, 0, 8)],
            facts: vec![own(1, 0, 8)],
            ..plain_monster(18, PARTED_B)
        },
    ];
    for monster in &all {
        rec.feed(&monster.message()?, (1, monster.guid), monster.expected());
    }
    rec.nothing(&plain_monster(14, (NO_MONSTER, 0)).message()?);
    // A list without any stat and eight bits of 0 behind it.
    let mut empty = msg(0xAC, 15, &[(1, D(16)), (5, W(MONSTER.0)), (7, W(116)), (9, W(118)), (11, B(LIFE))]);
    empty.truncate(12);
    empty.extend([15, 1, 0]);
    rec.feed(&empty, (1, 16), plain_monster(16, MONSTER).expected());
    Ok(())
}

fn objects_and_pets(rec: &mut Recorder) {
    let object = |guid, class, mode, kind| {
        msg(0x51, 14, &[(1, B(2)), (2, D(guid)), (6, W(class)), (8, W(110)), (10, W(105)), (12, B(mode)), (13, B(kind))])
    };
    for (guid, class, mode, kind, shown) in [(PORTAL, 0x3B, 1, 5, 5), (FAR_PORTAL, 0x3B, 1, 137, 0), (22, LAST_OBJECT.0, 0, 0, 0)]
    {
        let facts = [is(Is::Class, &[], class.into()), is(Is::PortalArea, &[], shown)];
        rec.feed(&object(guid, class, mode, kind), (2, guid), facts);
    }
    rec.nothing(&object(LEFT_OUT, NO_OBJECT, 0, 0));
    rec.nothing(&msg(0x0E, 12, &[(1, B(2)), (2, D(LEFT_OUT)), (6, B(3)), (7, B(1)), (8, D(1))]));
    rec.nothing(&msg(0x60, 7, &[(2, B(2)), (3, D(LEFT_OUT))]));
    let linked = |from, to| msg(0x82, 29, &[(1, D(OWN.1)), (5, S(b"Hero")), (21, D(from)), (25, D(to))]);
    rec.nothing(&linked(LEFT_OUT, PORTAL));
    rec.nothing(&linked(PORTAL, LEFT_OUT));
    let portals = [is(Is::PortalFrom, &[], PORTAL as i32), is(Is::PortalTo, &[], FAR_PORTAL as i32)];
    rec.feed(&linked(PORTAL, FAR_PORTAL), (ROSTER, OWN.1), portals);

    let pet = |id, monster: Pair, kind| {
        let facts = [(Is::Class, monster.1.into()), (Is::PetKind, kind), (Is::Owner, OWN.1 as i32)];
        ((PETS, id), facts.map(|(what, value)| is(what, &[], value)))
    };
    for (id, kind, monster) in [(40, (0, 0), (0, 0)), (41, PET_A, MONSTER_A), (42, PET_B, MONSTER)] {
        let raw = [(1, B(1)), (2, B(kind.0 as u8)), (3, W(monster.0)), (5, D(OWN.1)), (9, D(id))];
        let (unit, facts) = pet(id, monster, kind.1.into());
        rec.feed(&msg(0x7A, 13, &raw), unit, facts);
    }
    for (id, kind) in [(MERC, (7, 7)), (MERC + 1, PET_B)] {
        let (unit, facts) = pet(id, MONSTER, kind.1.into());
        rec.feed(&msg(0x81, 20, &[(1, B(kind.0 as u8)), (2, W(MONSTER.0)), (4, D(OWN.1)), (8, D(id))]), unit, facts);
    }
    for (id, kind, monster) in [(41, PET_A.0, MONSTER_A.0), (42, PET_B.0, NO_MONSTER)] {
        let goes = msg(0x7A, 13, &[(2, B(kind as u8)), (3, W(monster)), (5, D(OWN.1)), (9, D(id))]);
        rec.feed(&goes, (PETS, id), [is(Is::Exists, &[], 0)]);
    }
}

fn units_move(rec: &mut Recorder) {
    let mon = MON.1;
    rec.feed(&msg(0x09, 11, &[(1, B(5)), (2, D(50)), (7, W(102)), (9, W(102))]), (5, 50), [is(Is::Exists, &[], 1)]);
    rec.feed(&msg(0x0C, 9, &[(1, B(1)), (2, D(mon)), (6, B(7)), (8, B(120))]), MON, []);
    let to = [(2, D(PEER.1)), (6, B(1)), (7, W(108)), (9, W(100)), (12, B(120))];
    rec.feed(&msg(0x0D, 13, &to), PEER, []);
    rec.feed(&msg(0x0E, 12, &[(1, B(2)), (2, D(OBJ.1)), (6, B(3)), (7, B(1)), (8, D(1))]), OBJ, []);
    let to = [(2, D(PEER.1)), (6, B(1)), (7, W(109)), (9, W(101)), (12, W(108)), (14, W(100))];
    rec.feed(&msg(0x0F, 16, &to), PEER, []);
    let to = [(2, D(PEER.1)), (6, B(1)), (7, B(1)), (8, D(mon)), (12, W(108)), (14, W(100))];
    rec.feed(&msg(0x10, 16, &to), PEER, []);
    let overlay = |row| msg(0x11, 8, &[(1, B(1)), (2, D(mon)), (6, W(row))]);
    for (row, shown) in [(1, 1), OVERLAY] {
        rec.feed(&overlay(row), MON, [is(Is::Overlay, &[shown], 1)]);
    }
    rec.nothing(&overlay(NO_OVERLAY));
    rec.feed(&msg(0x15, 11, &[(1, B(1)), (2, D(mon)), (6, W(120)), (8, W(120))]), MON, []);
    let to = [(1, W(13)), (3, B(1)), (4, B(1)), (5, D(mon)), (9, W(120)), (11, W(120))];
    rec.feed(&msg(0x16, 13, &to), MON, []);
}

fn stats_and_skills(rec: &mut Recorder) {
    rec.feed(&msg(0x18, 15, &[]), OWN, []);
    let gains: [(&[u8], u16, i32); 4] =
        [(&[0x19, 10], 14, 10), (&[0x1A, 10], 13, 10), (&[0x1B, 10, 0], 13, 20), (&[0x1C, 100, 0, 0, 0], 13, 100)];
    for (raw, stat, value) in gains {
        rec.feed(raw, OWN, [is(Is::Stat, &[stat], value)]);
    }
    for ((stat, shown), sign) in [((1, 1), 1), (STAT, -1)] {
        let has = |value| [is(Is::Stat, &[shown], value)];
        rec.feed(&msg(0x1D, 4, &[(1, W(stat)), (3, B(19))]), OWN, has(19));
        rec.feed(&msg(0x1E, 5, &[(1, W(stat)), (3, W(263))]), OWN, has(263));
        rec.feed(&msg(0x1F, 7, &[(1, W(stat)), (3, D((517 * sign) as u32))]), OWN, has(517 * sign));
        rec.feed(&msg(0x20, 11, &[(1, D(PEER.1)), (5, W(stat)), (7, D((73 * sign) as u32))]), PEER, has(73 * sign));
    }
    for stat in [NO_STAT, FROM_SKILL] {
        rec.nothing(&msg(0x1D, 4, &[(1, W(stat)), (3, B(5))]));
    }

    let level = |skill, level| msg(0x21, 12, &[(3, D(OWN.1)), (7, W(skill)), (9, B(level))]);
    let charges = |skill, count| msg(0x22, 12, &[(3, D(OWN.1)), (7, W(skill)), (9, B(count))]);
    let hand = |skill, left, item| msg(0x23, 13, &[(2, D(OWN.1)), (6, B(left)), (7, W(skill)), (9, D(item))]);
    for ((skill, shown), n, item) in [((0, 0), 3, u32::MAX), (SKILL, 7, ITEM.1)] {
        rec.feed(&level(skill, n), OWN, [is(Is::Level, &[shown], n.into())]);
        rec.feed(&charges(skill, n + 2), OWN, [is(Is::Charges, &[shown], i32::from(n) + 2)]);
        rec.feed(&hand(skill, 1, item), OWN, [is(Is::LeftHand, &[], shown.into()), is(Is::LeftItem, &[], item as i32)]);
    }
    for skill in [NO_SKILL, SKILL_A.0] {
        rec.nothing(&level(skill, 1));
        rec.nothing(&charges(skill, 1));
        rec.feed(&hand(skill, 0, ITEM.1), OWN, [is(Is::RightHand, &[], 0)]);
    }
    rec.feed(&level(SKILL_B.0, 5), OWN, [is(Is::Level, &[SKILL_B.1], 5)]);
    // Byte 2 beside a level of 0 takes the skill away.
    let away = msg(0x21, 12, &[(2, B(1)), (3, D(OWN.1)), (7, W(SKILL_B.0))]);
    rec.feed(&away, OWN, [is(Is::Level, &[SKILL_B.1], -1)]);
}

fn talk_and_items(rec: &mut Recorder) -> Res<()> {
    let mon = MON.1;
    rec.feed(&msg(0x26, 18, &[(1, B(1)), (10, S(b"Hero\0hi"))]), NOBODY, []);
    // Without a list of what the other one says the quests come alone; the engine's own 0x30 takes the list away.
    let quests = |first| msg(0x28, 103, &[(1, B(1)), (2, D(mon)), (6, B(0)), (7, B(first))]);
    let alone = |first| call(Call::Talk, &[6, 0, 0, first]);
    rec.feed(&quests(3), NOBODY, alone(3));
    rec.feed(&msg(0x27, 40, &[(1, B(1)), (2, D(mon)), (6, B(1))]), MON, []);
    rec.feed(&quests(5), MON, call(Call::Talk, &[1, mon as i32, 0, 5]));
    rec.engine_sends(&msg(0x30, 9, &[(1, D(1)), (5, D(mon))]), MON, call(Call::Send, &[0x30, 1, mon as i32]));
    rec.feed(&quests(7), NOBODY, alone(7));
    rec.feed(&msg(0x28, 103, &[(1, B(6)), (7, B(9))]), NOBODY, alone(9));
    rec.feed(&msg(0x29, 97, &[]), NOBODY, []);
    rec.feed(&msg(0x2A, 15, &[]), NOBODY, []);
    rec.feed(&msg(0x2C, 8, &[(1, B(1)), (2, D(mon)), (6, W(1))]), MON, []);

    let item_stat = |stat, param, value: i32, worn| {
        encode_item_stat_for_profile(ItemGuid(ITEM.1), worn, stat, value as u32, param, DataProfile::D2r34Extended)
            .ok_or("0x3E does not hold the stat")
    };
    for ((stat, shown), (param, shown_param), value, worn) in
        [((1, 1), (0, 0), 15, false), (STAT, (0, 0), -23, true), ((SKILL_STAT, SKILL_STAT), SKILL, 5, false)]
    {
        let arguments = [ITEM.1 as i32, worn.into(), shown.into(), value, shown_param.into()];
        rec.feed(&item_stat(stat, param, value, worn)?, ITEM, call(Call::ItemStat, &arguments));
    }
    rec.nothing(&item_stat(NO_STAT, 0, 5, false)?);
    for (slot, skill, shown) in [(0xFF, 0xFFFF, 0xFFFF), (1, SKILL.0, SKILL.1), (2, NO_SKILL, 0)] {
        let raw = msg(0x3F, 8, &[(1, B(slot)), (2, D(ITEM.1)), (6, W(skill))]);
        rec.feed(&raw, ITEM, call(Call::Cursor, &[ITEM.1 as i32, slot.into(), shown.into()]));
    }
    rec.feed(&msg(0x42, 6, &[(2, D(OWN.1))]), OWN, []);
    for id in [0x47, 0x48] {
        rec.feed(&msg(id, 11, &[(3, D(OWN.1))]), OWN, []);
    }
    Ok(())
}

const FLAGS: u16 = 2;

fn on_unit(id: u8, who: Unit, skill: u16, target: Unit) -> Vec<u8> {
    let target = [(9, B(target.0)), (10, D(target.1)), (14, W(if id == 0x99 { FLAGS } else { 0 }))];
    msg(id, 16, &[&[(1, B(who.0)), (2, D(who.1)), (6, W(skill)), (8, B(3))][..], &target].concat())
}

fn at_point(id: u8, who: Unit, skill: u16, x: u16, y: u16) -> Vec<u8> {
    msg(
        id,
        17,
        &[
            (1, B(who.0)),
            (2, D(who.1)),
            (6, D(skill.into())),
            (10, B(4)),
            (11, W(x)),
            (13, W(y)),
            (15, B(if id == 0x9A { FLAGS as u8 } else { 0 })),
        ],
    )
}

/// The harness has a shrine with it.
const SHRINE_SOUND: i32 = 0xA71;

fn casts(rec: &mut Recorder) {
    for (who, target, (skill, shown), x) in [(MON, OWN, (0, 0), 101), (MON, PEER, SKILL, 103), (PET, MON, SKILL_A, 105)] {
        let cast = |level, target, x, y| {
            let current = is(Is::CurrentSkill, &[], shown.into());
            [current, is(Is::Level, &[shown], level), is(Is::Target, &[], target), is(Is::CastX, &[], x), is(Is::CastY, &[], y)]
        };
        let [current, level, at, ..] = cast(3, target.1 as i32, 0, 0);
        rec.feed(&on_unit(0x4C, who, skill, target), who, [current, level, at]);
        rec.feed(&at_point(0x4D, who, skill, x, x + 1), who, cast(4, -1, x.into(), i32::from(x) + 1));
    }
    rec.nothing(&on_unit(0x4C, MON, NO_SKILL, OWN));
    rec.nothing(&at_point(0x4D, MON, NO_SKILL, 100, 100));
    rec.nothing(&on_unit(0x4C, PEER, STILL_SKILL, OWN));
    rec.nothing(&at_point(0x4D, PEER, STILL_SKILL, 100, 100));
    // A shrine names the player who uses it, where others have a skill.
    rec.feed(&at_point(0x4D, OBJ, THIRD.1 as u16, 0, 0), OBJ, call(Call::PlaySound, &[SHRINE_SOUND, THIRD.1 as i32]));
    for (skill, shown) in [SKILL, SKILL_A] {
        let who = MON.1 as i32;
        let on = call(Call::CastOnUnit, &[who, shown.into(), 3, OWN.1 as i32, FLAGS.into()]);
        rec.feed(&on_unit(0x99, MON, skill, OWN), MON, on);
        let at = call(Call::CastAtPoint, &[who, shown.into(), 4, 107, 108, FLAGS.into()]);
        rec.feed(&at_point(0x9A, MON, skill, 107, 108), MON, at);
    }
    rec.nothing(&on_unit(0x99, MON, NO_SKILL, OWN));
    rec.nothing(&at_point(0x9A, MON, NO_SKILL, 100, 100));

    let progress = |skill| {
        let who = [(6, B(1)), (7, D(MON.1)), (11, B(0)), (12, D(OWN.1)), (16, D(111)), (20, D(112))];
        msg(0xA3, 24, &[&[(1, B(2)), (2, W(skill)), (4, W(3))][..], &who].concat())
    };
    rec.feed(&progress(SKILL.0), MON, call(Call::Progress, &[MON.1 as i32, OWN.1 as i32, SKILL.1.into(), 3, 111, 112, 2]));
    let stop = |skill| msg(0xA5, 8, &[(1, B(1)), (2, D(MON.1)), (6, W(skill))]);
    rec.feed(&stop(27), MON, call(Call::StopSound, &[MON.1 as i32, 27]));
    let hotkey = |slot, skill| msg(0x7B, 8, &[(1, B(slot)), (2, W(skill)), (4, D(ITEM.1))]);
    rec.feed(&hotkey(1, SKILL.0), NOBODY, call(Call::Hotkey, &[1, SKILL.1.into(), 0, ITEM.1 as i32]));
    for skill in [NO_SKILL, SKILL_A.0] {
        rec.nothing(&progress(skill));
        rec.nothing(&stop(skill));
        rec.feed(&hotkey(2, skill | 0x8000), NOBODY, call(Call::Hotkey, &[2, -1, 1, ITEM.1 as i32]));
    }
    let row = |at, skill, level| [(at, W(skill)), (at + 2, B(level))];
    let list = |rows: [[(usize, V); 2]; 4]| {
        let head = [(1, B(4)), (2, D(OWN.1))];
        msg(0x94, 18, &head.into_iter().chain(rows.into_iter().flatten()).collect::<Vec<_>>())
    };
    let mixed = list([row(6, 0, 4), row(9, SKILL.0, 9), row(12, NO_SKILL, 2), row(15, SKILL_A.0, 6)]);
    let levels = [(0, 4), (SKILL.1, 9), (SKILL_A.1, -1)].map(|(skill, level)| is(Is::Level, &[skill], level));
    rec.feed(&mixed, OWN, levels);
    let useless = list([row(6, SKILL_A.0, 4), row(9, NO_SKILL, 9), row(12, SKILL_A.0 + 1, 2), row(15, NO_SKILL, 6)]);
    rec.nothing(&useless);
}

fn events(rec: &mut Recorder) {
    rec.feed(&msg(0x4E, 7, &[]), NOBODY, []);
    rec.feed(&[0x4F], NOBODY, []);
    for (id, length) in [(0x50, 15), (0x52, 42), (0x53, 10)] {
        rec.feed(&msg(id, length, &[]), NOBODY, []);
    }
    rec.feed(&msg(0x57, 14, &[(1, D(MON.1)), (5, B(1)), (8, B(1))]), MON, []);
    rec.feed(&msg(0x58, 7, &[]), NOBODY, []);

    // The killer behind a death: the kind of unit, its row, and what the engine gets of both and of the name.
    let named = i32::from_le_bytes(*b"Kill");
    let event = |event, kind, row| {
        let names = [(8, S(b"Hero")), (24, S(b"Kill"))];
        msg(0x5A, 40, &[&[(1, B(event)), (2, B(4)), (3, D(row)), (7, B(kind))][..], &names].concat())
    };
    for (id, kind, row, shown) in [
        (6, 1, MONSTER.0.into(), (i32::from(MONSTER.1), 1, named)),
        (6, 1, MONSTER_A.0.into(), (MONSTER_A.1.into(), 1, named)),
        (6, 1, NO_MONSTER.into(), (0, 0, 0)),
        (6, 1, u32::MAX, (-1, 1, named)),
        (6, 2, LAST_OBJECT.0.into(), (LAST_OBJECT.1.into(), 2, named)),
        (6, 2, NO_OBJECT.into(), (0, 0, 0)),
        (6, 0, CLASS.0.into(), (CLASS.0.into(), 0, named)),
        (15, 1, NO_MONSTER.into(), (NO_MONSTER.into(), 1, named)),
    ] {
        let hero = i32::from_le_bytes(*b"Hero");
        rec.feed(&event(id, kind, row), NOBODY, call(Call::Event, &[id.into(), 4, shown.0, shown.1, hero, shown.2]));
    }
    rec.nothing(&event(0x13, 0, 0));

    let sound = |row| msg(0x5D, 6, &[(1, B(0x21)), (2, B(0x10)), (4, W(row))]);
    for (row, shown) in [(1, 1), SOUND] {
        rec.feed(&sound(row), NOBODY, call(Call::PlaySound, &[shown.into(), -1]));
    }
    rec.nothing(&sound(NO_SOUND));
    rec.feed(&msg(0x5E, 38, &[]), NOBODY, []);
    rec.feed(&msg(0x5F, 5, &[]), NOBODY, []);
    let leads_to = |area| msg(0x60, 7, &[(2, B(area)), (3, D(OBJ.1))]);
    rec.feed(&leads_to(2), OBJ, [is(Is::PortalArea, &[], 2)]);
    rec.nothing(&leads_to(137));
    rec.feed(&[0x61, 0], NOBODY, []);
    rec.feed(&msg(0x62, 7, &[(1, B(1)), (2, D(MON.1))]), MON, []);
    rec.feed(&msg(0x63, 21, &[(1, D(OBJ.1)), (5, W(0x0102))]), NOBODY, []);
    rec.feed(&msg(0x65, 7, &[(1, D(OWN.1))]), (ROSTER, OWN.1), []);
}

fn monsters_act(rec: &mut Recorder) {
    let (mon, own) = (MON.1, OWN.1);
    let place = |x: u16| [(6, W(x)), (8, W(x))];
    let act = |id, length, mode, rest: &[(usize, V)]| {
        let head = [msg(id, length, &[(1, D(mon)), (5, B(mode))]), msg(0, length, rest)];
        let [head, rest] = head;
        head.iter().zip(rest).map(|(a, b)| a | b).collect::<Vec<_>>()
    };
    let [x, y] = place(122);
    rec.feed(&act(0x67, 16, 2, &[x, y, (10, B(120))]), MON, []);
    let [x, y] = place(122);
    rec.feed(&act(0x68, 21, 2, &[x, y, (11, D(own)), (15, B(120))]), MON, []);
    let [x, y] = place(120);
    rec.feed(&act(0x69, 12, 7, &[x, y, (10, B(120))]), MON, []);
    rec.feed(&act(0x6A, 12, 7, &[(7, D(own))]), MON, []);
    let [x, y] = place(120);
    rec.feed(&act(0x6B, 16, 4, &[x, y, (10, B(120)), (12, W(120)), (14, W(120))]), MON, []);
    rec.feed(&act(0x6C, 16, 4, &[(7, D(own)), (11, B(120)), (12, W(120)), (14, W(120))]), MON, []);
    rec.feed(&msg(0x6D, 10, &[(1, D(mon)), (5, W(120)), (7, W(120)), (9, B(120))]), MON, []);

    let missile = |row| {
        let from = [(5, W(row)), (7, D(101)), (11, D(102)), (15, D(121)), (19, D(122)), (23, W(77))];
        msg(0x73, 32, &from.into_iter().chain([(26, D(own)), (30, B(3)), (31, B(5))]).collect::<Vec<_>>())
    };
    for (row, shown) in [(1, 1), MISSILE, MISSILE_A, MISSILE_B] {
        let mut facts = call(Call::CreateMissile, &[shown.into(), 101, 102, 121, 122, 3]);
        facts.extend([is(Is::MissileOwnerType, &[], 0), is(Is::MissileOwner, &[], own as i32)]);
        facts.extend([is(Is::MissileRange, &[], 77), is(Is::MissilePierce, &[], 5)]);
        rec.feed(&missile(row), OWN, facts);
    }
    rec.nothing(&missile(NO_MISSILE));

    let spawns = |monster| msg(0x98, 7, &[(1, D(mon)), (5, W(monster))]);
    for (monster, shown) in [MONSTER, MONSTER_A] {
        rec.feed(&spawns(monster), MON, [is(Is::SpawnClass, &[], shown.into())]);
    }
    rec.feed(&spawns(0xFFFF), MON, [is(Is::SpawnClass, &[], -1)]);
    rec.nothing(&spawns(NO_MONSTER));
    let precache = |monster| msg(0xA4, 3, &[(1, W(monster))]);
    for (monster, shown) in [MONSTER, MONSTER_A] {
        rec.feed(&precache(monster), NOBODY, call(Call::Precache, &[shown.into()]));
    }
    rec.nothing(&precache(NO_MONSTER));

    let stat = |id, length, stat, value| msg(id, length, &[(1, B(stat)), (2, D(mon)), (6, value)]);
    let has = |value| [is(Is::Stat, &[1], value)];
    rec.feed(&stat(0x9E, 7, 1, B(11)), MON, has(11));
    rec.feed(&stat(0x9F, 8, 1, W(300)), MON, has(300));
    rec.feed(&stat(0xA0, 10, 1, D(1000)), MON, has(1000));
    rec.feed(&stat(0xA1, 7, 1, B(25)), MON, has(1025));
    rec.feed(&stat(0xA2, 8, 1, W(75)), MON, has(1100));
    for (id, length, value) in [(0x9E, 7, B(11)), (0x9F, 8, W(300)), (0xA0, 10, D(1000)), (0xA1, 7, B(25)), (0xA2, 8, W(75))] {
        rec.nothing(&stat(id, length, NO_STAT as u8, value));
    }
}

fn players_and_trade(rec: &mut Recorder) {
    let peer = PEER.1;
    let known = (ROSTER, peer);
    rec.feed(&msg(0x74, 10, &[(2, D(peer))]), NOBODY, []);
    rec.feed(&msg(0x75, 13, &[(1, D(peer))]), known, []);
    rec.feed(&msg(0x76, 6, &[(2, D(peer))]), PEER, []);
    rec.feed(&[0x77, 0], NOBODY, []);
    rec.feed(&msg(0x78, 21, &[(1, S(b"Peer")), (17, D(peer))]), NOBODY, []);
    rec.feed(&msg(0x79, 6, &[]), NOBODY, []);
    rec.feed(&msg(0x7C, 6, &[(1, B(4)), (2, D(ITEM.1))]), ITEM, []);
    rec.feed(&msg(0x7D, 18, &[(2, D(OWN.1)), (6, D(ITEM.1))]), OWN, []);
    rec.feed(&msg(0x7E, 5, &[]), NOBODY, call(Call::LoadCofs, &[0]));
    for (life, area, shown) in [(70, 1, 1), (60, 137, 120)] {
        let raw = msg(0x7F, 10, &[(1, B(1)), (2, W(life)), (4, D(peer)), (8, W(area))]);
        rec.feed(&raw, known, [is(Is::PartyLife, &[], life.into()), is(Is::PartyArea, &[], shown)]);
    }
    rec.feed(&[0x89, 1], NOBODY, []);
    rec.feed(&msg(0x8A, 6, &[(1, B(1)), (2, D(MON.1))]), MON, []);
    rec.feed(&msg(0x8B, 6, &[(1, D(peer))]), known, []);
    rec.feed(&msg(0x8C, 11, &[(1, D(OWN.1)), (5, D(peer))]), known, []);
    rec.feed(&msg(0x8D, 7, &[(1, D(peer))]), known, []);
    rec.feed(&msg(0x8E, 10, &[(2, D(peer))]), NOBODY, []);
    rec.feed(&msg(0x8F, 33, &[]), NOBODY, []);
    rec.feed(&msg(0x90, 13, &[(1, D(peer))]), known, []);
    rec.feed(&msg(0x91, 26, &[]), NOBODY, []);
    rec.feed(&msg(0x92, 6, &[(2, D(peer))]), PEER, []);
    rec.feed(&msg(0x95, 13, &[]), OWN, []);
    rec.feed(&msg(0x96, 9, &[]), OWN, []);
    rec.feed(&[0x97], NOBODY, []);
    rec.feed(&msg(0x9B, 7, &[(1, W(0xFFFF))]), NOBODY, []);
}

fn states(rec: &mut Recorder) -> Res<()> {
    let ((unit_type, unit_id), moved) = (MON, STATE.1);
    let on = |state| StateMessage::On { unit_type, unit_id, state };
    let off = |state| StateMessage::Off { unit_type, unit_id, state };
    let set = |(unit_type, unit_id): Unit, state, stats: &[_]| {
        self::state(StateMessage::Set { unit_type, unit_id, state, stats: sent(stats) })
    };
    let gone = |state| [is(Is::State, &[state], 0)];
    rec.feed(&state(on(1))?, MON, [is(Is::State, &[1], 1)]);
    rec.feed(&state(off(1))?, MON, gone(1));
    rec.feed(&set(MON, 2, &[(1, 0, 13)])?, MON, has_state(2, &[(1, 0, 13)]));
    rec.feed(&set(MON, 3, &[(1, 0, 21), (STAT.0, 0, -34)])?, MON, has_state(3, &[(1, 0, 21), (STAT.1, 0, -34)]));
    let (three, shown) = ([(1, 0, 5), (2, 0, 8), (SKILL_STAT, SKILL.0, -12)], [(1, 0, 5), (2, 0, 8), (SKILL_STAT, SKILL.1, -12)]);
    rec.feed(&set(MON, 1, &three)?, MON, has_state(1, &shown));
    rec.wide(&state(on(STATE.0))?, MON, [is(Is::State, &[moved], 1)]);
    let wide = set(MON, STATE.0, &[(2, 0, 17), (STAT.0, 0, 29)])?;
    rec.wide(&wide, MON, has_state(moved, &[(2, 0, 17), (STAT.1, 0, 29)]));
    rec.wide(&state(off(STATE.0))?, MON, gone(moved));
    rec.nothing(&state(on(NO_STATE))?);
    let skill = set(OWN, 3, &[(FROM_SKILL, 0, SKILL.0.into())])?;
    rec.feed(&skill, OWN, has_state(3, &[(FROM_SKILL, 0, SKILL.1.into())]));
    let other = set(MON, 142, &[(TURNS_INTO, 0, MONSTER_B.0.into())])?;
    rec.feed(&other, MON, [is(Is::Class, &[], MONSTER_B.1.into())]);
    rec.becomes(0xA7, &set(MON, 7, &[(NO_STAT, 0, 5)])?, MON, has_state(7, &[]));
    // A class or a tab of one that only the realm has takes its stat along. The engine reads a parameter's highest bit as a sign.
    let tab = |class: u16| class << 3 | 1;
    let level = |skill: u16| skill << 6 | 9;
    let named = [
        (CLASS_STAT, 2, 4),
        (CLASS_STAT, CLASS.0, 5),
        (STATE_STAT, NARROW_STATE.0, 1),
        (MONSTER_STAT, MONSTER.0, 9),
        (TAB_STAT, tab(2), 2),
        (TAB_STAT, tab(CLASS.0), 3),
        (LEVEL_STAT, level(SKILL.0), -6),
        (TYPE_STAT, ITEM_TYPE.0, 30),
    ];
    let shown = [
        (CLASS_STAT, 2, 4),
        (CLASS_STAT, CLASS.1 | 0xFFF8, 5),
        (STATE_STAT, NARROW_STATE.1 | 0xFF00, 1),
        (MONSTER_STAT, MONSTER.1, 9),
        (TAB_STAT, tab(2), 2),
        (TAB_STAT, tab(CLASS.1) | 0xFFC0, 3),
        (LEVEL_STAT, level(SKILL.1), -6),
        (TYPE_STAT, ITEM_TYPE.1, 30),
    ];
    rec.feed(&set(MON, 9, &named)?, MON, has_state(9, &shown));

    // A state behind a list of stats, then two lists. The engine adds them to what the unit has.
    let (unit_type, unit_id) = PEER;
    let all = |states| state(StateMessage::All { unit_type, unit_id, states });
    let mut facts = has_state(4, &[(1, 0, 44), (STAT.1, 0, 55)]);
    facts.push(is(Is::State, &[5], 1));
    facts.extend([gone(6), gone(8)].concat());
    rec.feed(&all(vec![(4, Some(sent(&[(1, 0, 44), (STAT.0, 0, 55)]))), (5, None)])?, PEER, facts);
    let mut facts = has_state(6, &[(1, 0, 61), (SKILL_STAT, SKILL.1, 62)]);
    facts.extend(has_state(8, &[(3, 0, 63), (STAT.1, 0, -64)]));
    let first = sent(&[(1, 0, 61), (SKILL_STAT, SKILL.0, 62)]);
    let second = sent(&[(3, 0, 63), (STAT.0, 0, -64)]);
    rec.feed(&all(vec![(6, Some(first)), (8, Some(second))])?, PEER, facts);
    let mut facts = has_state(7, &[]);
    facts.extend(has_state(9, &[(1, 0, 12)]));
    rec.feed(&all(vec![(7, Some(sent(&[(NO_STAT, 0, 5)]))), (9, Some(sent(&[(1, 0, 12)])))])?, PEER, facts);
    Ok(())
}

fn game_ends(rec: &mut Recorder) {
    rec.feed(&msg(0xAB, 7, &[(1, B(1)), (2, D(MON.1)), (6, B(100))]), MON, []);
    let goes = |(kind, guid): Unit| msg(0x0A, 6, &[(1, B(kind)), (2, D(guid))]);
    let gone = [is(Is::Exists, &[], 0)];
    rec.feed(&goes((1, 12)), (1, 12), gone);
    rec.nothing(&goes((2, LEFT_OUT)));
    rec.feed(&msg(0x5C, 5, &[(1, D(PEER.1))]), (ROSTER, PEER.1), gone);
    rec.feed(&msg(0x08, 6, &[(1, W(10)), (3, W(11)), (5, B(2))]), NOBODY, call(Call::RemoveRoom, &[2, 10, 11]));
    rec.feed(&[0x05], NOBODY, [is(Is::Loaded, &[], 0)]);
    rec.feed(&[0x06], NOBODY, [is(Is::Left, &[], 1)]);
}

/// Puts a bit into a message whose length stands at `length_at` and whose bits start behind it.
fn insert_bit(frame: &mut Vec<u8>, length_at: usize, place: impl Fn(&[bool]) -> Option<usize>) -> Res<()> {
    let mut bits: Vec<bool> = frame.iter().skip(length_at + 1).flat_map(|b| (0..8).map(move |n| b >> n & 1 == 1)).collect();
    let at = place(&bits).ok_or("no place for the bit")?;
    bits.insert(at, true);
    frame.truncate(length_at);
    let bytes = bits.chunks(8).map(|byte| byte.iter().rev().fold(0, |all, &bit| all << 1 | u8::from(bit)));
    let bytes: Vec<u8> = bytes.collect();
    frame.push(u8::try_from(length_at + 1 + bytes.len())?);
    frame.extend(bytes);
    Ok(())
}

/// Spoils the finished recording in one way.
fn spoil(steps: &mut Vec<Step>, how: &str) -> Res<()> {
    let has = |step: &Step, what: Is| step.facts.iter().any(|fact| fact.0 == what as u8);
    let first = |steps: &[Step], id| steps.iter().position(|step| step.id == id && step.kind == Kind::Facts);
    let find = |id| first(steps, id).ok_or("no such message");
    let (stat, unit_class, monster) = (find(0x1D)?, find(0x98)?, find(0xA4)?);
    let (cursor, list, state) = (find(0x3F)?, find(0xAA)?, find(0xA8)? + 1);
    let cast = steps.iter().position(|step| step.id == 0x9A).ok_or("no 0x9A")?;
    let parts =
        steps.iter().rposition(|step| step.id == 0xAC && has(step, Is::Owner) || step.unit == (1, 17)).ok_or("no parts")?;
    let put = |frame: &mut Vec<u8>, at, value: u16| frame.iter_mut().skip(at).zip(value.to_le_bytes()).for_each(|(b, v)| *b = v);
    match how {
        "stat-id-plus-one" => first_frame(steps, stat)?.iter_mut().skip(1).take(1).for_each(|b| *b += 1),
        "stat-val-minus-one" => first_frame(steps, stat)?.iter_mut().skip(2).take(1).for_each(|b| *b -= 1),
        "aa-10bit-end" => {
            insert_bit(first_frame(steps, list)?, 6, |bits| {
                bits.windows(9).position(|nine| !nine.contains(&false)).map(|at| at + 9)
            })?;
        }
        "bad-comp-width" => insert_bit(first_frame(steps, parts)?, 12, |_| Some(5))?,
        "drop-3f" => drop(steps.remove(cursor)),
        "unmapped-9a" => put(first_frame(steps, cast)?, 6, SKILL.0),
        "unmapped-98-a4" => {
            put(first_frame(steps, unit_class)?, 5, MONSTER.0);
            put(first_frame(steps, monster)?, 1, MONSTER.0);
        }
        "drop-state-stats" => {
            let frame = first_frame(steps, state)?;
            frame.remove(6);
            frame.truncate(7);
            put_id(frame, 0xA7);
        }
        "truncate-4" => steps.truncate(4),
        "no-expectations" => steps.iter_mut().filter(|step| step.kind == Kind::Facts).for_each(|step| {
            step.kind = Kind::NoFault;
            step.facts.clear();
        }),
        "weaker" => drop(steps.get_mut(list).ok_or("no 0xAA")?.facts.pop()),
        "other-unit" => steps.get_mut(stat).ok_or("no 0x1D")?.unit = PEER,
        "swap" => steps.swap(stat, stat + 4),
        other => return Err(format!("unknown way to spoil: {other}").into()),
    }
    Ok(())
}

fn first_frame(steps: &mut [Step], at: usize) -> Res<&mut Vec<u8>> {
    Ok(steps.get_mut(at).and_then(|step| step.frames.first_mut()).ok_or("no message to spoil")?)
}

fn put_id(frame: &mut [u8], id: u8) {
    frame.iter_mut().take(1).for_each(|b| *b = id);
}

fn write(steps: &[Step], path: &str) -> Res<()> {
    let mut all = b"XWR3".to_vec();
    all.extend(u32::try_from(steps.len())?.to_le_bytes());
    for step in steps {
        all.extend([step.id, step.kind as u8, step.unit.0]);
        all.extend(step.unit.1.to_le_bytes());
        all.push(u8::try_from(step.stopped.len())?);
        all.extend(step.stopped.bytes());
        all.push(u8::try_from(step.frames.len())?);
        for frame in &step.frames {
            all.extend(u16::try_from(frame.len())?.to_le_bytes());
            all.extend(frame);
        }
        all.push(u8::try_from(step.facts.len())?);
        for (what, at, value) in &step.facts {
            all.push(*what);
            all.extend(at.iter().flat_map(|n| n.to_le_bytes()));
            all.extend(value.to_le_bytes());
        }
    }
    Ok(fs::write(path, all)?)
}

fn main() -> Res<()> {
    const USAGE: &str = "recording OUT [--real NATIVE-TABLES 1.14D-TABLES] [--break HOW]";
    let args: Vec<String> = env::args().skip(1).collect();
    let mut args = args.iter().map(String::as_str);
    let out = args.next().ok_or(USAGE)?;
    let maps = Arc::new(MapBundle::median()?);
    let (mut engine, mut how) = (made_up_rows(&maps), None);
    while let Some(option) = args.next() {
        let value = args.next().ok_or(USAGE)?;
        match option {
            "--real" => {
                let classic = Path::new(args.next().ok_or(USAGE)?);
                check_numbers(Path::new(value), classic)?;
                engine = load_real_engine(classic)?;
            }
            "--break" => how = Some(value),
            _ => return Err(USAGE.into()),
        }
    }
    let mut rec = Recorder { world: World::new(Arc::new(Tables::new(maps, engine)?), NoItems, JOIN), steps: Vec::new() };
    game_starts(&mut rec);
    monsters(&mut rec)?;
    objects_and_pets(&mut rec);
    units_move(&mut rec);
    stats_and_skills(&mut rec);
    talk_and_items(&mut rec)?;
    casts(&mut rec);
    events(&mut rec);
    monsters_act(&mut rec);
    players_and_trade(&mut rec);
    states(&mut rec)?;
    game_ends(&mut rec);
    if let Some(how) = how {
        spoil(&mut rec.steps, how)?;
    }
    write(&rec.steps, out)?;
    println!("wrote {} messages", rec.steps.len());
    Ok(())
}
