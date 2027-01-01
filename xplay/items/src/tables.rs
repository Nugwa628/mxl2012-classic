// SPDX-License-Identifier: AGPL-3.0-or-later
//! The 1.14d tables as the engine holds them, and the native layout worked out from them.
//!
//! The crate has no table contents: the caller hands over plain rows. From C++ they come from
//! `sgptDataTable` after the tables are loaded:
//!
//! | Row | Field | Engine |
//! | --- | --- | --- |
//! | [`StatRow`] | `id` | index in `pTxtItemStatCost` |
//! | | `save_bits`, `save_add` | `saveBits[0]`, `saveAdd[0]` (index 0 is save version 0x60) |
//! | | `save_param_bits` | `saveParamBits`, which the loader reads as `saveAdd[2]` |
//! | | `val_shift`, `encode` | `valshift`, `encode` |
//! | [`ItemRow`] | `class_id` | item class id (weapons, armor, misc in one row of numbers) |
//! | | `code` | the four bytes of the code in memory order, space filled |
//! | | `component` | `nComponent` |
//! | | `flags` | [`item_flag`] bits; the type bits as `ITEMSIsA` answers for the class |
//! | | `types` | every item type for which `ITEMSIsA` is true, itself included |
//! | | `size` | `nInvWidth`, `nInvHeight` |
//! | [`RuneRow`] | `row` | index in the runes table; all rows, in order |
//! | | `string_id` | the string number of the row's name, 0 if the loader found none |
//! | | `itypes`, `etypes` | included and excluded types, 0 for none |
//! | | `runes` | the code of each rune item, `None` for an empty column |
//! | | `complete` | the `complete` column |
//! | [`TableSizes`] | `set_items` | `nTxtSetItemsSize` |
//! | | `unique_items` | `nTxtUniqueItemsSize` |
//! | | `books` | the rows of the books table, which `BooksGetLine` compares with |

use std::collections::HashMap;
use std::sync::Arc;

use d2_tables::DataProfile;
use xplay_core::maps::{Edition, MapBundle, Table};

use crate::error::TableError;
use crate::maps;

/// Bits of [`ItemRow::flags`].
pub mod item_flag {
    pub const ARMOR: u16 = 1 << 0;
    pub const WEAPON: u16 = 1 << 1;
    pub const GOLD: u16 = 1 << 2;
    pub const STACKABLE: u16 = 1 << 3;
    pub const COMPACT: u16 = 1 << 4;
    /// Both `quest` and `questdiffcheck`.
    pub const QUEST_DIFFICULTY: u16 = 1 << 5;
    pub const BODY_PART: u16 = 1 << 6;
    pub const PLAYER_BODY_PART: u16 = 1 << 7;
    pub const SCROLL: u16 = 1 << 8;
    pub const BOOK: u16 = 1 << 9;
    pub const CHARM: u16 = 1 << 10;
    /// `varinvgfx` of the type is not 0.
    pub const PICTURES: u16 = 1 << 11;
    /// `hasinv`: the item can hold socketed items.
    pub const HAS_INVENTORY: u16 = 1 << 12;
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct StatRow {
    pub id: u16,
    pub save_bits: u8,
    pub save_add: i32,
    pub save_param_bits: u8,
    pub val_shift: u8,
    pub encode: u8,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ItemRow {
    pub class_id: u16,
    pub code: [u8; 4],
    pub component: u8,
    pub flags: u16,
    pub types: Vec<u16>,
    /// Width and height in cells; (0, 0) fits no grid.
    pub size: (u8, u8),
}

impl ItemRow {
    pub fn is(&self, flag: u16) -> bool {
        self.flags & flag != 0
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct RuneRow {
    pub row: u16,
    pub string_id: u16,
    pub itypes: [u16; 6],
    pub etypes: [u16; 3],
    pub runes: [Option<[u8; 4]>; 6],
    pub complete: bool,
}

/// How many rows the tables have whose rows an item names. The loader compares with exactly these numbers.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct TableSizes {
    pub set_items: u32,
    pub unique_items: u32,
    pub books: u32,
}

/// Whose numbers and widths a record uses.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Side {
    /// 1.14d: 9-bit stat ids.
    Legacy,
    /// The realm ([`DataProfile::D2r34Extended`]): 10-bit stat ids.
    Native,
}

impl Side {
    pub(crate) fn profile(self) -> DataProfile {
        match self {
            Self::Legacy => DataProfile::Legacy114d,
            Self::Native => DataProfile::D2r34Extended,
        }
    }
}

/// How a stat is stored.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct StatLayout {
    pub save_bits: u32,
    pub save_add: i32,
    pub save_param_bits: u32,
    pub encode: u8,
}

/// Item stats that are stored without an id behind their leader.
pub(crate) fn followers(stat: u32) -> u32 {
    match stat {
        17 | 48 | 50 | 52 => 1,
        54 | 57 => 2,
        _ => 0,
    }
}

/// The loaded 1.14d tables and the native layout that follows from them.
#[derive(Clone, Debug)]
pub struct LegacyTables {
    maps: Arc<MapBundle>,
    edition: Edition,
    legacy_stats: Vec<Option<StatLayout>>,
    native_stats: Vec<Option<StatLayout>>,
    items: Vec<ItemRow>,
    by_code: HashMap<[u8; 4], usize>,
    /// Complete recipes by their runes, in table order.
    recipes: HashMap<Vec<[u8; 4]>, Vec<RuneRow>>,
    stat_rows: usize,
    sizes: TableSizes,
}

fn put(stats: &mut Vec<Option<StatLayout>>, id: u32, layout: StatLayout) -> bool {
    let at = id as usize;
    if stats.len() <= at {
        stats.resize(at + 1, None);
    }
    stats.get_mut(at).is_some_and(|slot| slot.replace(layout).is_none())
}

impl LegacyTables {
    /// Takes the rows as the module documentation lists them. Checks only what the record format needs;
    /// [`Self::check_realm`] tells whether they are the tables the id maps belong to.
    pub fn from_rows(
        maps: Arc<MapBundle>,
        stats: &[StatRow],
        items: &[ItemRow],
        runes: &[RuneRow],
        sizes: TableSizes,
    ) -> Result<Self, TableError> {
        let edition = maps::edition(&maps).ok_or(TableError::NotTheRealmsTables("the id maps"))?;
        let mut t = Self {
            maps,
            edition,
            legacy_stats: Vec::new(),
            native_stats: Vec::new(),
            items: Vec::new(),
            by_code: HashMap::new(),
            recipes: HashMap::new(),
            stat_rows: stats.len(),
            sizes,
        };
        for row in stats {
            let id = u32::from(row.id);
            let plain = id <= 3 || followers(id) > 0;
            if row.id > Side::Legacy.profile().max_stat_id()
                || row.save_bits > 32
                || row.save_param_bits > 32
                || (plain && row.save_param_bits != 0)
            {
                return Err(TableError::StatWidth(row.id));
            }
            let layout = StatLayout {
                save_bits: row.save_bits.into(),
                save_add: row.save_add,
                save_param_bits: row.save_param_bits.into(),
                encode: row.encode,
            };
            if !put(&mut t.legacy_stats, id, layout) {
                return Err(TableError::DuplicateStat(row.id));
            }
            if let Some(native) = t.exact(Table::ItemStatCost, Side::Native, id) {
                let add = maps::save_adds().iter().find(|a| a.0 == row.id).map_or(row.save_add, |a| a.2);
                put(&mut t.native_stats, native, StatLayout { save_add: add, ..layout });
            }
        }
        for &(id, bits, param_bits) in maps::native_only_stats(edition) {
            let layout = StatLayout { save_bits: bits.into(), save_param_bits: param_bits.into(), ..StatLayout::default() };
            put(&mut t.native_stats, id.into(), layout);
        }
        for row in items {
            let mut row = row.clone();
            row.types.sort_unstable();
            if t.by_code.insert(row.code, t.items.len()).is_some() {
                return Err(TableError::DuplicateCode(row.code));
            }
            t.items.push(row);
        }
        for row in runes.iter().filter(|r| r.complete) {
            let runes: Vec<_> = row.runes.iter().map_while(|r| *r).collect();
            t.recipes.entry(runes).or_default().push(*row);
        }
        Ok(t)
    }

    /// Whether the rows are those of the mod version the id maps were made for. With other tables every
    /// translation would be wrong, so a client calls this once after [`Self::from_rows`].
    pub fn check_realm(&self) -> Result<(), TableError> {
        let wrong = |what| Err(TableError::NotTheRealmsTables(what));
        let stats = (self.maps.classic_rows(Table::ItemStatCost), self.maps.native_rows(Table::ItemStatCost));
        let native_only = maps::native_only_stats(self.edition);
        if stats.1 != stats.0 + native_only.len() {
            return wrong("the id maps");
        }
        // Neither may a map give a native-only stat a legacy row, nor leave a native stat without a layout.
        let mapped = native_only.iter().any(|s| self.exact(Table::ItemStatCost, Side::Legacy, s.0.into()).is_some());
        if mapped || self.native_stats.len() != stats.1 || self.native_stats.iter().any(Option::is_none) {
            return wrong("the id maps");
        }
        if self.stat_rows != stats.0 || self.legacy_stats.iter().any(Option::is_none) {
            return wrong("the number of stats");
        }
        if maps::save_adds().iter().any(|&(id, add, _)| self.view(Side::Legacy).stat(id.into()).map(|s| s.save_add) != Some(add))
        {
            return wrong("the save bias");
        }
        if maps::codes().any(|(legacy, _)| !self.by_code.contains_key(&legacy)) {
            return wrong("the item codes");
        }
        if self.sizes.set_items == 0 || self.sizes.unique_items == 0 || self.sizes.books == 0 {
            return wrong("the number of set items, unique items or books");
        }
        Ok(())
    }

    /// See [`maps::exact`].
    pub fn exact(&self, table: Table, to: Side, row: u32) -> Option<u32> {
        maps::exact(&self.maps, table, to, row)
    }

    pub fn maps(&self) -> &MapBundle {
        &self.maps
    }

    /// The row of the engine's item number.
    pub fn item_by_number(&self, number: u16) -> Option<&ItemRow> {
        self.items.get(usize::from(number)).filter(|row| row.class_id == number)
    }

    pub fn sizes(&self) -> TableSizes {
        self.sizes
    }

    /// The tables as one side numbers them.
    pub fn view(&self, side: Side) -> View<'_> {
        View { tables: self, side }
    }

    /// The text number of the runeword that `runes` make in `base`, by the engine's rule: the first complete row with
    /// exactly these runes in this order whose excluded types the base has none of and whose included types it has one of.
    pub fn runeword(&self, base: &ItemRow, runes: &[[u8; 4]]) -> Option<u16> {
        let is = |t: &u16| base.types.binary_search(t).is_ok();
        let listed = |types: &[u16]| types.iter().take_while(|t| **t != 0).any(is);
        if runes.is_empty() {
            return None;
        }
        self.recipes.get(runes)?.iter().find(|r| !listed(&r.etypes) && listed(&r.itypes)).map(|r| r.string_id)
    }
}

/// [`LegacyTables`] as one side sees them.
#[derive(Clone, Copy, Debug)]
pub struct View<'a> {
    tables: &'a LegacyTables,
    side: Side,
}

impl<'a> View<'a> {
    pub fn side(self) -> Side {
        self.side
    }

    pub fn stat(self, id: u32) -> Option<StatLayout> {
        let stats = match self.side {
            Side::Legacy => &self.tables.legacy_stats,
            Side::Native => &self.tables.native_stats,
        };
        *stats.get(usize::try_from(id).ok()?)?
    }

    /// The row of an item code written as this side writes it.
    pub fn item(self, code: [u8; 4]) -> Option<&'a ItemRow> {
        let legacy = match self.side {
            Side::Legacy => code,
            Side::Native if code.contains(&0xB5) => return None,
            Side::Native => maps::code_to_legacy(code),
        };
        self.tables.items.get(*self.tables.by_code.get(&legacy)?)
    }
}
