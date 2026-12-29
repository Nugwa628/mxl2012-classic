//! The engine's 1.14d tables, handed over as rows, and what follows from them for the realm's side. Nothing of a table is
//! kept in this repository; where the realm's side has other widths, `native.rs` holds those numbers alone.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::fmt;
use std::sync::Arc;

use d2_gs::unit_states::{SendWidth, StateStat};
use xplay_core::abi::TableKind;
use xplay_core::maps::{Classic, MapBundle, Table};
use xplay_core::rows::RowTables;

use crate::native;

/// `MonStatsEx` of a monster whose look the tables don't have. The engine makes no such monster if its parts are sent.
const NO_LOOK: u16 = 0xFFFF;
/// Both engines keep 16 bits of a stat's parameter.
const MOST_PARAM: u32 = 0xFFFF;
const LEVEL_BITS: u32 = 6;
/// `modifierlist_skill`: the skill that a state comes from.
const MODIFIER_SKILL: u16 = 350;
/// `shortparam1`: in the state `changeclass` the monster that the unit turns into, elsewhere an amount.
const SHORT_PARAM: u16 = 355;
const CHANGE_CLASS: u16 = 142;
/// Skill tabs of a class.
const TABS: u32 = 3;

/// Rows in the order of the loaded tables, all of them.
#[derive(Clone, Debug, Default)]
pub struct EngineTables {
    pub stats: Vec<StatRow>,
    /// `MonStatsEx` of D2MonStatsTxt: the row in `looks`, 0xFFFF for none.
    pub monsters: Vec<u16>,
    /// `aComponents` of D2MonStats2Txt.
    pub looks: Vec<[u8; 16]>,
    pub skills: Vec<SkillRow>,
    /// Bit n is set if `Mode[n]` of D2ObjectsTxt is 1.
    pub objects: Vec<u8>,
    /// Whether an item may have the state: no `setfunc`, no `remfunc`, no transform flag in D2StatesTxt.
    pub item_states: Vec<bool>,
    /// `ExperienceGetMaxLevel` of each class.
    pub max_levels: Vec<u8>,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct StatRow {
    /// `sendBits`, `sendParamBits` and bit 1 of the flags (signed) of D2ItemStatCostTxt.
    pub send: SendWidth,
    pub encode: u8,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct SkillRow {
    pub anim: u8,
    /// `aFlagBytes[0] & 4`: 0xA3 holds a number of charges from 1 to 3.
    pub charges: bool,
    /// `aFlagBytes[4] & 4`: an item's skill is cast like the unit's own.
    pub starts: bool,
}

impl EngineTables {
    /// From the rows that `xp_set_tables` brought; `reports/world-tables.md` has their layouts. A bit or byte that has no
    /// meaning there is an error: whoever wrote the row had another layout in mind.
    pub fn from_rows(tables: &RowTables) -> Result<Self, TableError> {
        Ok(Self {
            stats: read(tables, TableKind::Stats, "itemstatcost", |row| match *row {
                [bits, param_bits, flags @ 0..=1, encode, _, _, _, 0, _, _, _, _] => {
                    Some(StatRow { send: SendWidth { bits, param_bits, signed: flags == 1 }, encode })
                }
                _ => None,
            })?,
            monsters: read(tables, TableKind::Monsters, "monstats", |row| Some(u16::from_le_bytes(row.try_into().ok()?)))?,
            looks: read(tables, TableKind::Looks, "monstats2", |row| row.try_into().ok())?,
            skills: read(tables, TableKind::Skills, "skills", |row| match *row {
                [anim, flags @ 0..=3] => Some(SkillRow { anim, charges: flags & 1 != 0, starts: flags & 2 != 0 }),
                _ => None,
            })?,
            objects: read(tables, TableKind::Objects, "objects", |row| row.first().copied())?,
            item_states: read(tables, TableKind::States, "states", |row| match *row {
                [may @ 0..=1] => Some(may == 1),
                _ => None,
            })?,
            max_levels: read(tables, TableKind::Classes, "charstats", |row| row.first().copied())?,
        })
    }
}

fn read<T>(
    tables: &RowTables,
    kind: TableKind,
    name: &'static str,
    row: impl Fn(&[u8]) -> Option<T>,
) -> Result<Vec<T>, TableError> {
    tables.rows(kind).ok_or(TableError::Missing(name))?.map(|r| row(r).ok_or(TableError::Value(name))).collect()
}

/// Tables that only have to be as long as the id maps say, in the order of `XP_TABLE_COUNTS`. The three counts before them
/// are for the items.
const COUNTED: [(&str, Table); 6] = [
    ("missiles", Table::Missiles),
    ("overlay", Table::Overlay),
    ("sounds", Table::Sounds),
    ("superuniques", Table::SuperUniques),
    ("pettype", Table::PetType),
    ("itemtypes", Table::ItemTypes),
];
const ITEM_COUNTS: usize = 3;

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum TableError {
    /// The engine never handed it over.
    Missing(&'static str),
    /// Not the mod version that the id maps were made for.
    Rows(&'static str),
    /// A number in a row that no engine table can hold.
    Value(&'static str),
}

impl fmt::Display for TableError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Missing(table) => write!(f, "{table}: missing"),
            Self::Rows(table) => write!(f, "{table}: not the number of rows that the id maps are for"),
            Self::Value(table) => write!(f, "{table}: a value out of range"),
        }
    }
}

impl std::error::Error for TableError {}

#[derive(Debug)]
pub struct Tables {
    maps: Arc<MapBundle>,
    engine: EngineTables,
}

impl Tables {
    /// [`Self::new`] with the rows of `xp_set_tables`. Here the lengths of the tables that have no rows of their own are
    /// checked too.
    pub fn from_rows(maps: Arc<MapBundle>, tables: &RowTables) -> Result<Self, TableError> {
        let counts = read(tables, TableKind::Counts, "counts", |row| {
            Some(row.as_chunks().0.iter().copied().map(u32::from_le_bytes).collect::<Vec<_>>())
        })?;
        let [counts] = counts.as_slice() else { return Err(TableError::Rows("counts")) };
        for (&(name, table), &rows) in COUNTED.iter().zip(counts.iter().skip(ITEM_COUNTS)) {
            if usize::try_from(rows) != Ok(maps.classic_rows(table)) {
                return Err(TableError::Rows(name));
            }
        }
        Self::new(maps, EngineTables::from_rows(tables)?)
    }

    pub fn new(maps: Arc<MapBundle>, engine: EngineTables) -> Result<Self, TableError> {
        let sizes = [
            ("itemstatcost", engine.stats.len(), Table::ItemStatCost),
            ("monstats", engine.monsters.len(), Table::MonStats),
            ("monstats2", engine.looks.len(), Table::MonStats2),
            ("skills", engine.skills.len(), Table::Skills),
            ("objects", engine.objects.len(), Table::Objects),
            ("states", engine.item_states.len(), Table::States),
            ("charstats", engine.max_levels.len(), Table::CharStats),
        ];
        if let Some((name, ..)) = sizes.iter().find(|&&(_, rows, table)| rows != maps.classic_rows(table)) {
            return Err(TableError::Rows(name));
        }
        if engine.stats.iter().any(|s| s.send.bits > 32 || s.send.param_bits > 32) {
            return Err(TableError::Value("itemstatcost"));
        }
        if engine.monsters.iter().any(|&row| row != NO_LOOK && usize::from(row) >= engine.looks.len()) {
            return Err(TableError::Value("monstats"));
        }
        Ok(Self { maps, engine })
    }

    pub fn maps(&self) -> &MapBundle {
        &self.maps
    }

    pub fn engine(&self) -> &EngineTables {
        &self.engine
    }

    /// The 1.14d row to show for a native one, a stand-in too.
    pub fn classic(&self, table: Table, native: u32) -> Option<u16> {
        self.shown(table, native).ok()
    }

    /// [`Self::classic`], and why there is none.
    pub fn shown(&self, table: Table, native: u32) -> Result<u16, &'static str> {
        match self.maps.to_classic(table, native) {
            Classic::Same(row) | Classic::StandIn(row) => Ok(row),
            Classic::Dropped => Err("only D2R has it"),
            Classic::Unknown => Err("a number that the realm's table does not have"),
        }
    }

    /// The 1.14d row that is the same thing: for numbers that mean something, not only show it.
    pub fn exact(&self, table: Table, native: u32) -> Result<u16, &'static str> {
        match self.maps.to_classic(table, native) {
            Classic::StandIn(_) => Err("only D2R has it"),
            _ => self.shown(table, native),
        }
    }

    pub fn native(&self, table: Table, classic: u32) -> Option<u16> {
        self.maps.to_native(table, classic)
    }

    /// A stat and its parameter in 1.14d numbers. What the parameter counts (a skill, a level and a skill, a state, a
    /// monster, a class, a tab of a class, a type of item) moves too. The error says why the stat is left out.
    pub fn stat(&self, native: u16, param: u32) -> Result<(u16, u32), &'static str> {
        let stat = self.exact(Table::ItemStatCost, native.into())?;
        let row = self.engine.stats.get(usize::from(stat)).ok_or("no such 1.14d stat")?;
        if param > MOST_PARAM {
            return Err("a stat's parameter out of range");
        }
        let exact = |table, row| self.exact(table, row).ok().map(u32::from);
        let moved = match (row.encode, stat) {
            (1, _) | (_, 151) => exact(Table::Skills, param),
            (2 | 3, _) => exact(Table::Skills, param >> LEVEL_BITS).map(|s| s << LEVEL_BITS | param & ((1 << LEVEL_BITS) - 1)),
            (_, 98) => exact(Table::States, param),
            (_, 155) => exact(Table::MonStats, param),
            (_, 83) => exact(Table::CharStats, param),
            (_, 188) if param & 7 >= TABS => None,
            (_, 188) => exact(Table::CharStats, param >> 3).map(|class| class << 3 | param & 7),
            (_, 342..=348) => exact(Table::ItemTypes, param),
            _ => Some(param),
        };
        moved.filter(|&p| p <= MOST_PARAM).map(|p| (stat, p)).ok_or("a stat about something that 1.14d does not have")
    }

    /// The 1.14d row that the value of a 1.14d stat names, None where a value is only an amount. `state` is the 1.14d
    /// state that the stat belongs to.
    pub fn named(&self, state: Option<u16>, stat: u16, value: i32) -> Option<Result<u16, &'static str>> {
        let row = value as u32;
        match (stat, state) {
            (MODIFIER_SKILL, _) => Some(self.exact(Table::Skills, row)),
            (SHORT_PARAM, Some(CHANGE_CLASS)) => Some(self.shown(Table::MonStats, row)),
            _ => None,
        }
    }

    /// A stat of a state or a monster as a 1.14d server sends it.
    pub fn sent(&self, state: Option<u16>, s: StateStat) -> Result<StateStat, &'static str> {
        let (stat, param) = self.stat(s.stat, s.param)?;
        let new = self.width(stat).filter(|w| w.bits > 0).ok_or("a stat that no 1.14d server sends")?;
        if u64::from(param) >> new.param_bits != 0 {
            return Err("a stat's parameter out of range");
        }
        let value = self.named(state, stat, s.value).transpose()?.map_or(s.value, i32::from);
        let half = 1i64 << (new.bits - 1);
        let fits = match new.signed {
            true => (-half..half).contains(&value.into()),
            false => i64::from(value as u32) < 2 * half,
        };
        if fits { Ok(StateStat { stat, param, value }) } else { Err("a stat's value too large for 1.14d") }
    }

    /// How the realm sends a stat.
    pub fn native_width(&self, stat: u16) -> Option<SendWidth> {
        match native::STATS.iter().find(|row| row.0 == stat) {
            Some(&(_, bits, param_bits, signed)) => Some(SendWidth { bits, param_bits, signed }),
            None => self.width(self.exact(Table::ItemStatCost, stat.into()).ok()?),
        }
    }

    /// How a 1.14d server sends a stat.
    pub fn width(&self, stat: u16) -> Option<SendWidth> {
        self.engine.stats.get(usize::from(stat)).map(|row| row.send)
    }

    /// Number of choices for each part of a monster in the realm's tables.
    pub fn native_look(&self, monster: u16) -> Option<&[u8; 16]> {
        match native::LOOKS.iter().find(|row| row.0 == monster) {
            Some((_, look)) => Some(look),
            None => self.look(self.classic(Table::MonStats, monster.into())?),
        }
    }

    /// Number of choices for each part of a 1.14d monster.
    pub fn look(&self, monster: u16) -> Option<&[u8; 16]> {
        self.engine.looks.get(usize::from(*self.engine.monsters.get(usize::from(monster))?))
    }
}
