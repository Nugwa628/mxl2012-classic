//! The engine's tables as `xp_set_tables` brings them. Rows by formula, no table of a game.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use std::sync::Arc;

use common::made_up_rows;
use d2_gs::unit_states::SendWidth;
use xplay_core::abi::TableKind;
use xplay_core::maps::{MapBundle, Table};
use xplay_core::rows::RowTables;
use xplay_world::tables::{SkillRow, StatRow};
use xplay_world::{EngineTables, TableError, Tables};

/// The kinds that this crate reads, and the table that each error names.
const READ: [(TableKind, &str); 8] = [
    (TableKind::Stats, "itemstatcost"),
    (TableKind::Skills, "skills"),
    (TableKind::Monsters, "monstats"),
    (TableKind::Looks, "monstats2"),
    (TableKind::Objects, "objects"),
    (TableKind::States, "states"),
    (TableKind::Classes, "charstats"),
    (TableKind::Counts, "counts"),
];

fn maps() -> Arc<MapBundle> {
    Arc::new(MapBundle::median().unwrap())
}

fn packed(maps: &MapBundle, t: &EngineTables) -> Vec<(TableKind, Vec<u8>)> {
    let stat = |s: &StatRow| {
        [s.send.bits, s.send.param_bits, u8::from(s.send.signed), s.encode, 0xA1, 0xA2, 0xA3, 0, 0xFF, 0xFE, 0xFD, 0xFC]
    };
    let counts = [Table::Missiles, Table::Overlay, Table::Sounds, Table::SuperUniques, Table::PetType, Table::ItemTypes];
    let counts = [11, 12, 13].into_iter().chain(counts.map(|table| maps.classic_rows(table) as u32));
    vec![
        (TableKind::Stats, t.stats.iter().flat_map(stat).collect()),
        (TableKind::Skills, t.skills.iter().flat_map(|s| [s.anim, u8::from(s.charges) | u8::from(s.starts) << 1]).collect()),
        (TableKind::Monsters, t.monsters.iter().flat_map(|m| m.to_le_bytes()).collect()),
        (TableKind::Looks, t.looks.concat()),
        (TableKind::Objects, t.objects.clone()),
        (TableKind::States, t.item_states.iter().map(|&s| s.into()).collect()),
        (TableKind::Classes, t.max_levels.clone()),
        (TableKind::Counts, counts.flat_map(u32::to_le_bytes).collect()),
    ]
}

/// The error of the tables after `change` was at the rows of one kind. None left: the table never came.
fn error(kind: TableKind, change: impl Fn(&mut Vec<u8>)) -> Option<TableError> {
    let maps = maps();
    let mut tables = RowTables::default();
    for (k, mut rows) in packed(&maps, &made_up_rows(&maps)) {
        if k == kind {
            change(&mut rows);
        }
        assert!(rows.is_empty() || tables.set(k, rows));
    }
    Tables::from_rows(maps, &tables).err()
}

#[test]
fn every_field_is_read_from_its_place() {
    let mut tables = RowTables::default();
    let rows: [(TableKind, &[u8]); 7] = [
        (TableKind::Stats, &[1, 2, 1, 3, 4, 5, 6, 0, 7, 8, 9, 10, 11, 12, 0, 13, 14, 15, 16, 0, 17, 18, 19, 20]),
        (TableKind::Skills, &[21, 1, 22, 2, 23, 3]),
        (TableKind::Monsters, &[0x18, 0x19, 0xFF, 0xFF]),
        (TableKind::Looks, &[30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45]),
        (TableKind::Objects, &[0x81, 46]),
        (TableKind::States, &[1, 0]),
        (TableKind::Classes, &[150, 99]),
    ];
    for (kind, rows) in rows {
        assert!(tables.set(kind, rows.to_vec()));
    }
    let t = EngineTables::from_rows(&tables).unwrap();
    let send = |bits, param_bits, signed| SendWidth { bits, param_bits, signed };
    assert_eq!(t.stats, [StatRow { send: send(1, 2, true), encode: 3 }, StatRow { send: send(11, 12, false), encode: 13 }]);
    let skill = |anim, charges, starts| SkillRow { anim, charges, starts };
    assert_eq!(t.skills, [skill(21, true, false), skill(22, false, true), skill(23, true, true)]);
    assert_eq!(t.monsters, [0x1918, 0xFFFF]);
    assert_eq!(t.looks, [std::array::from_fn::<u8, 16, _>(|n| 30 + n as u8)]);
    assert_eq!(t.objects, [0x81, 46]);
    assert_eq!(t.item_states, [true, false]);
    assert_eq!(t.max_levels, [150, 99]);
}

#[test]
fn whole_tables_give_what_was_packed() {
    let maps = maps();
    let mut tables = RowTables::default();
    let want = made_up_rows(&maps);
    for (kind, rows) in packed(&maps, &want) {
        assert!(tables.set(kind, rows));
    }
    let got = Tables::from_rows(maps, &tables).unwrap();
    let got = got.engine();
    assert_eq!((&got.stats, &got.skills, &got.monsters, &got.looks), (&want.stats, &want.skills, &want.monsters, &want.looks));
    assert_eq!((&got.objects, &got.item_states, &got.max_levels), (&want.objects, &want.item_states, &want.max_levels));
}

#[test]
fn a_missing_a_short_and_a_long_table_are_told_by_name() {
    assert_eq!(error(TableKind::Stats, |_| ()), None);
    for (kind, name) in READ {
        let size = kind.row_size();
        assert_eq!(error(kind, Vec::clear), Some(TableError::Missing(name)));
        assert_eq!(error(kind, |rows| rows.extend_from_within(..size)), Some(TableError::Rows(name)), "one row more");
        if kind != TableKind::Counts {
            assert_eq!(error(kind, |rows| rows.truncate(rows.len() - size)), Some(TableError::Rows(name)), "one row less");
        }
    }
}

#[test]
fn each_count_has_to_fit_the_id_maps() {
    let names = ["missiles", "overlay", "sounds", "superuniques", "pettype", "itemtypes"];
    for (n, name) in names.into_iter().enumerate() {
        for change in [1u8, 0xFF] {
            let wrong = error(TableKind::Counts, |rows| rows[4 * (n + 3)] = rows[4 * (n + 3)].wrapping_add(change));
            assert_eq!(wrong, Some(TableError::Rows(name)));
        }
    }
    assert_eq!(error(TableKind::Counts, |rows| rows[..12].fill(0)), None, "the first three are for the items");
}

#[test]
fn a_value_that_no_table_has_is_told_by_name() {
    let cases = [
        (TableKind::Stats, 0, 33, "itemstatcost"),
        (TableKind::Stats, 1, 33, "itemstatcost"),
        (TableKind::Stats, 2, 2, "itemstatcost"),
        (TableKind::Stats, 7, 1, "itemstatcost"),
        (TableKind::Skills, 1, 4, "skills"),
        (TableKind::Monsters, 1, 0xFE, "monstats"),
        (TableKind::States, 0, 2, "states"),
    ];
    for (kind, at, value, name) in cases {
        assert_eq!(error(kind, |rows| rows[at] = value), Some(TableError::Value(name)), "{kind:?} {at}");
    }
}

#[test]
fn an_error_says_which_table() {
    assert_eq!(TableError::Missing("skills").to_string(), "skills: missing");
}
