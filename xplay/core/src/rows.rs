//! The engine's tables as `xp_set_tables` brings them: packed little-endian rows. `reports/world-tables.md` has the
//! layouts; what a row means is the business of `world` and `items`.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::BTreeMap;

use crate::abi::{MAX_TABLE_ROWS, TableKind};

/// The numbers that came with a table, checked before anything is read from its rows: the kind and the bytes of all rows.
pub fn checked_size(kind: u32, row_size: u32, row_count: u32) -> Option<(TableKind, usize)> {
    let kind = TableKind::from_code(i32::try_from(kind).ok()?)?;
    if usize::try_from(row_size).ok()? != kind.row_size() || !(1..=MAX_TABLE_ROWS).contains(&row_count) {
        return None;
    }
    Some((kind, kind.row_size().checked_mul(usize::try_from(row_count).ok()?)?))
}

/// The tables that are there so far, each one with whole rows of its kind's size.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct RowTables(BTreeMap<i32, Vec<u8>>);

impl RowTables {
    /// Replaces the table of this kind. False, and nothing changed: no rows, too many, or a part of one.
    pub fn set(&mut self, kind: TableKind, rows: Vec<u8>) -> bool {
        let most = kind.row_size() * MAX_TABLE_ROWS as usize;
        let good = (1..=most).contains(&rows.len()) && rows.len().is_multiple_of(kind.row_size());
        if good {
            self.0.insert(kind.code(), rows);
        }
        good
    }

    /// The rows of a kind, each of `kind.row_size()` bytes. `None`: this table never came.
    pub fn rows(&self, kind: TableKind) -> Option<impl ExactSizeIterator<Item = &[u8]>> {
        self.0.get(&kind.code()).map(|rows| rows.chunks_exact(kind.row_size()))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_the_sizes_of_the_contract_pass() {
        for kind in TableKind::ALL {
            let (code, size) = (kind.code() as u32, kind.row_size() as u32);
            assert_eq!(checked_size(code, size, 3), Some((*kind, 3 * kind.row_size())));
            assert_eq!(checked_size(code, size, MAX_TABLE_ROWS), Some((*kind, 65536 * kind.row_size())));
            for (row_size, rows) in
                [(size - 1, 1), (size + 1, 1), (u32::MAX, u32::MAX), (size, 0), (size, 65537), (size, u32::MAX)]
            {
                assert_eq!(checked_size(code, row_size, rows), None, "{kind:?} {row_size} {rows}");
            }
        }
        for kind in [0, 11, 0x8000_0001, u32::MAX] {
            assert_eq!(checked_size(kind, 1, 1), None, "{kind}");
        }
    }

    #[test]
    fn a_table_replaces_only_its_own_kind() {
        let mut t = RowTables::default();
        assert!(t.set(TableKind::Skills, vec![1, 2, 3, 4]) && t.set(TableKind::States, vec![1]));
        assert!(t.set(TableKind::Skills, vec![5, 6]));
        assert_eq!(t.rows(TableKind::Skills).unwrap().collect::<Vec<_>>(), [&[5u8, 6][..]]);
        assert_eq!(t.rows(TableKind::States).unwrap().len(), 1);
        assert!(t.rows(TableKind::Looks).is_none());
        let before = t.clone();
        assert!(!t.set(TableKind::Skills, vec![]) && !t.set(TableKind::Skills, vec![1, 2, 3]));
        assert!(!t.set(TableKind::States, vec![0; 65537]));
        assert_eq!(t, before);
    }
}
