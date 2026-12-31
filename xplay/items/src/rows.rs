// SPDX-License-Identifier: AGPL-3.0-or-later
//! The packed rows of `xp_set_tables` that the items need: kinds 1, 8 and 9, and the first three counts of kind 10. Their
//! layouts are in `reports/world-tables.md`. A bit or byte without a meaning there is an error: whoever wrote the row had
//! another layout in mind.

use std::sync::Arc;

use xplay_core::abi::TableKind;
use xplay_core::maps::{MapBundle, Table};
use xplay_core::rows::RowTables;

use crate::error::TableError;
use crate::tables::{ItemRow, LegacyTables, RuneRow, StatRow, TableSizes, item_flag};

const ALL_FLAGS: u16 = (item_flag::HAS_INVENTORY << 1) - 1;

impl LegacyTables {
    /// [`Self::from_rows`] with the tables that the engine handed over, and [`Self::check_realm`].
    pub fn from_row_tables(maps: Arc<MapBundle>, rows: &RowTables) -> Result<Self, TableError> {
        let item_types = maps.classic_rows(Table::ItemTypes);
        let stats = read(rows, TableKind::Stats, "stats", stat)?;
        let items = read(rows, TableKind::Items, "items", |at, row| item(at, row, item_types))?;
        let runes = read(rows, TableKind::Runes, "runes", rune)?;
        let counts = read(rows, TableKind::Counts, "counts", |_, row| {
            let mut counts = row.as_chunks().0.iter().copied().map(u32::from_le_bytes);
            Some(TableSizes { set_items: counts.next()?, unique_items: counts.next()?, books: counts.next()? })
        })?;
        let &[sizes] = counts.as_slice() else { return Err(TableError::Value("counts")) };
        let tables = Self::from_rows(maps, &stats, &items, &runes, sizes)?;
        tables.check_realm()?;
        Ok(tables)
    }
}

/// `row` gets the number of the row and its bytes, and gives nothing if they are not good.
fn read<T>(
    rows: &RowTables,
    kind: TableKind,
    name: &'static str,
    row: impl Fn(u16, &[u8]) -> Option<T>,
) -> Result<Vec<T>, TableError> {
    let rows = rows.rows(kind).ok_or(TableError::Missing(name))?.enumerate();
    rows.map(|(at, bytes)| row(u16::try_from(at).ok()?, bytes)).collect::<Option<_>>().ok_or(TableError::Value(name))
}

/// The first three bytes say how the realm sends a stat, which `world` reads.
fn stat(id: u16, row: &[u8]) -> Option<StatRow> {
    let &[_, _, 0..=1, encode, save_bits, save_param_bits, val_shift, 0, ref add @ ..] = row else { return None };
    Some(StatRow { id, save_bits, save_add: i32::from_le_bytes(add.try_into().ok()?), save_param_bits, val_shift, encode })
}

fn item(class_id: u16, row: &[u8], item_types: usize) -> Option<ItemRow> {
    let &[a, b, c, d, low, high, component, size, ref types @ ..] = row else { return None };
    let flags = u16::from_le_bytes([low, high]);
    let types: Vec<u16> =
        (0..256).filter(|t| types.get(usize::from(t / 8)).is_some_and(|byte| byte >> (t % 8) & 1 != 0)).collect();
    let size = (size & 0x0F, size >> 4);
    let good = flags & !ALL_FLAGS == 0 && (size.0 == 0) == (size.1 == 0) && types.last().is_none_or(|&t| usize::from(t) < item_types);
    good.then_some(ItemRow { class_id, code: [a, b, c, d], component, flags, types, size })
}

fn rune(row: u16, bytes: &[u8]) -> Option<RuneRow> {
    let (ids, codes) = bytes.split_at_checked(24)?;
    let mut ids = ids.as_chunks().0.iter().copied().map(u16::from_le_bytes);
    let string_id = ids.next()?;
    let complete = match ids.next()? {
        0 => false,
        1 => true,
        _ => return None,
    };
    let (mut itypes, mut etypes, mut runes) = ([0; 6], [0; 3], [None; 6]);
    itypes.iter_mut().chain(&mut etypes).zip(&mut ids).for_each(|(to, id)| *to = id);
    if ids.next()? != 0 {
        return None;
    }
    runes.iter_mut().zip(codes.as_chunks().0).for_each(|(to, &code)| *to = (code != [0; 4]).then_some(code));
    Some(RuneRow { row, string_id, itypes, etypes, runes, complete })
}

#[cfg(test)]
#[allow(clippy::unwrap_used)]
mod tests {
    use super::*;

    #[test]
    fn every_field_is_read_from_its_place() {
        let row = [1, 2, 1, 3, 4, 5, 6, 0, 7, 8, 9, 0x8A];
        let save_add = i32::from_le_bytes([7, 8, 9, 0x8A]);
        assert_eq!(stat(11, &row), Some(StatRow { id: 11, save_bits: 4, save_add, save_param_bits: 5, val_shift: 6, encode: 3 }));
        for (at, bad) in [(2, 2), (7, 1)] {
            let mut row = row;
            row[at] = bad;
            assert_eq!(stat(11, &row), None);
        }
        let mut unsigned = row;
        unsigned[2] = 0;
        assert_eq!(stat(11, &unsigned), stat(11, &row));

        let mut row = [0; 40];
        row[..8].copy_from_slice(&[b'a', b'b', b'c', b' ', 0x34, 0x12, 9, 0]);
        (row[8], row[9], row[39]) = (0x81, 0x02, 0x80);
        let types = vec![0, 7, 9, 255];
        assert_eq!(item(12, &row, 256), Some(ItemRow { class_id: 12, code: *b"abc ", component: 9, flags: 0x1234, types, size: (0, 0) }));
        assert_eq!(item(12, &row, 255), None);
        for (byte, size) in [(0x32, (2, 3)), (0x11, (1, 1)), (0xFF, (15, 15))] {
            row[7] = byte;
            assert_eq!(item(12, &row, 256).map(|i| i.size), Some(size));
        }
        for one_zero in [0x01, 0x10, 0x0F, 0xF0] {
            row[7] = one_zero;
            assert_eq!(item(12, &row, 256), None);
        }
        row[7] = 0;
        for (at, bad) in [(5, 0x32), (7, 1)] {
            let mut row = row;
            row[at] = bad;
            assert_eq!(item(12, &row, 256), None);
        }

        let mut row: [u8; 48] = std::array::from_fn(|at| at as u8 + 100);
        (row[2], row[3], row[22], row[23]) = (1, 0, 0, 0);
        row[44..].fill(0);
        let id = |at: u8| u16::from_le_bytes([at + 100, at + 101]);
        let code = |at: u8| Some([at + 100, at + 101, at + 102, at + 103]);
        let wanted = RuneRow {
            row: 13,
            string_id: id(0),
            itypes: [4, 6, 8, 10, 12, 14].map(id),
            etypes: [16, 18, 20].map(id),
            runes: [code(24), code(28), code(32), code(36), code(40), None],
            complete: true,
        };
        assert_eq!(rune(13, &row), Some(wanted));
        for at in [2, 3, 22, 23] {
            let mut row = row;
            row[at] = 2;
            assert_eq!(rune(13, &row), None);
        }
        row[2] = 0;
        assert!(!rune(13, &row).unwrap().complete);
    }
}
