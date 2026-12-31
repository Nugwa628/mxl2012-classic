// SPDX-License-Identifier: AGPL-3.0-or-later
//! The made-up tables packed as `xp_set_tables` brings them.
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use common::*;
use xplay_core::abi::TableKind;
use xplay_core::rows::RowTables;
use xplay_items::{LegacyTables, Side, TableError};

const KINDS: [(TableKind, &str); 4] =
    [(TableKind::Stats, "stats"), (TableKind::Items, "items"), (TableKind::Runes, "runes"), (TableKind::Counts, "counts")];

fn packed(kind: TableKind) -> Vec<u8> {
    let sizes = [SIZES.set_items, SIZES.unique_items, SIZES.books, 1, 2, 3, 4, 5, 6];
    match kind {
        TableKind::Stats => stat_rows().iter().flat_map(pack_stat).collect(),
        TableKind::Items => item_rows().iter().flat_map(pack_item).collect(),
        TableKind::Runes => rune_rows().iter().flat_map(pack_rune).collect(),
        TableKind::Counts => sizes.into_iter().flat_map(u32::to_le_bytes).collect(),
        _ => panic!(),
    }
}

/// The tables after `change` was at the rows of one kind. No rows left: that table never came.
fn with(kind: TableKind, change: impl Fn(&mut Vec<u8>)) -> Result<LegacyTables, TableError> {
    let mut tables = RowTables::default();
    for (k, _) in KINDS {
        let mut rows = packed(k);
        if k == kind {
            change(&mut rows);
        }
        assert!(rows.is_empty() || tables.set(k, rows));
    }
    LegacyTables::from_row_tables(bundle(), &tables)
}

#[test]
fn the_packed_rows_give_the_same_tables() {
    let (packed, rows) = (with(TableKind::Stats, |_| {}).unwrap(), tables());
    assert_eq!(packed.sizes(), rows.sizes());
    for side in [Side::Legacy, Side::Native] {
        for id in 0..600 {
            assert_eq!(packed.view(side).stat(id), rows.view(side).stat(id), "{side:?} {id}");
        }
    }
    for item in item_rows() {
        let code = item.code;
        assert_eq!(packed.view(Side::Legacy).item(code), Some(&item));
        for runes in RECIPES.map(|r| r.3.iter().map(|&n| rune(n)).collect::<Vec<_>>()) {
            assert_eq!(packed.runeword(&item, &runes), rows.runeword(&item, &runes));
        }
    }
    assert_eq!(packed.runeword(&item_rows()[0], &[rune(1), rune(2)]), Some(102));
}

#[test]
fn a_table_that_is_missing_or_of_another_length_is_an_error() {
    for (kind, name) in KINDS {
        assert_eq!(with(kind, Vec::clear).err(), Some(TableError::Missing(name)));
    }
    let size = TableKind::Stats.row_size();
    let short = with(TableKind::Stats, |rows| rows.truncate(rows.len() - size));
    assert!(matches!(short, Err(TableError::NotTheRealmsTables(_))));
    let long = with(TableKind::Stats, |rows| rows.extend_from_within(rows.len() - size..));
    assert_eq!(long.err(), Some(TableError::NotTheRealmsTables("the number of stats")));
    assert_eq!(with(TableKind::Counts, |rows| rows.extend([1; 36])).err(), Some(TableError::Value("counts")));
    for at in [0, 4, 8] {
        assert!(matches!(with(TableKind::Counts, |rows| rows[at..at + 4].fill(0)), Err(TableError::NotTheRealmsTables(_))));
    }
    // The last item of the maps' codes gone.
    let codes = item_rows().iter().rposition(|r| r.types == [9]).unwrap() * 40;
    let gone = with(TableKind::Items, |rows| drop(rows.drain(codes..codes + 40)));
    assert_eq!(gone.err(), Some(TableError::NotTheRealmsTables("the item codes")));
}

#[test]
fn a_value_no_table_holds_is_an_error() {
    let set = |kind, at: usize, to: u8| with(kind, |rows| rows[at] = to).err();
    let last = |kind: TableKind, at| packed(kind).len() - kind.row_size() + at;
    let (stats, items, runes) = (TableKind::Stats, TableKind::Items, TableKind::Runes);
    // What the engine's own number was, when it fits no byte.
    assert_eq!(set(stats, 5, 255), Some(TableError::StatWidth(0)));
    assert_eq!(set(stats, 4, 33), Some(TableError::StatWidth(0)));
    for (kind, at, to, name) in [
        (stats, last(stats, 7), 1, "stats"),
        (stats, last(stats, 2), 2, "stats"),
        (items, last(items, 7), 1, "items"),
        (items, last(items, 7), 0x10, "items"),
        (items, last(items, 5), 0x20, "items"),
        (items, last(items, 39), 0x80, "items"),
        (runes, last(runes, 2), 2, "runes"),
        (runes, last(runes, 22), 1, "runes"),
    ] {
        assert_eq!(set(kind, at, to), Some(TableError::Value(name)), "{name} {at}");
    }
    let twice = with(items, |rows| rows.copy_within(0..4, 40)).err();
    assert_eq!(twice, Some(TableError::DuplicateCode(item_rows()[0].code)));
}
