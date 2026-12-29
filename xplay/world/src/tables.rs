//! The engine's 1.14d tables, handed over as rows, and what follows from them for the realm's side. Nothing of a table is
//! kept in this repository; where the realm's side has other widths, `native.rs` holds those numbers alone.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::fmt;
use std::sync::Arc;

use d2_gs::unit_states::SendWidth;
use xplay_core::maps::{MapBundle, Table};

/// Rows in the order of the loaded tables, all of them.
#[derive(Clone, Debug, Default)]
pub struct EngineTables {
    /// `sendBits`, `sendParamBits` and bit 1 of the flags (signed) of D2ItemStatCostTxt.
    pub stats: Vec<SendWidth>,
    /// `MonStatsEx` of D2MonStatsTxt: the row in `looks`.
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
pub struct SkillRow {
    pub anim: u8,
    /// `aFlagBytes[0] & 4`: 0xA3 holds a number of charges from 1 to 3.
    pub charges: bool,
    /// `aFlagBytes[4] & 4`: an item's skill is cast like the unit's own.
    pub starts: bool,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum TableError {
    /// Not the mod version that the id maps were made for.
    Rows(&'static str),
    /// A number in a row that no engine table can hold.
    Value(&'static str),
}

impl fmt::Display for TableError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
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
        if engine.stats.iter().any(|s| s.bits > 32 || s.param_bits > 32) {
            return Err(TableError::Value("itemstatcost"));
        }
        if engine.monsters.iter().any(|&row| usize::from(row) >= engine.looks.len()) {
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
        self.maps.to_classic(table, native).row()
    }

    pub fn native(&self, table: Table, classic: u32) -> Option<u16> {
        self.maps.to_native(table, classic)
    }
}
