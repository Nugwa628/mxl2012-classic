//! Numbers and widths of both sides.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use std::sync::Arc;

use common::{made_up_rows, tables};
use xplay_core::maps::{Classic, MapBundle, Table};
use xplay_world::{TableError, Tables};

/// The native numbers of 1.14d rows.
fn native(t: &Tables, table: Table, classic: u32) -> u32 {
    t.native(table, classic).unwrap().into()
}

fn only_native(t: &Tables, table: Table) -> u32 {
    (0..t.maps().native_rows(table) as u32).find(|&row| t.maps().to_classic(table, row) == Classic::Dropped).unwrap()
}

#[test]
fn a_stat_gets_its_1_14d_number() {
    let t = tables();
    assert_eq!(t.stat(6, 0), Ok((6, 0)));
    assert_eq!(t.stat(378, 9), Ok((200, 9)));
    assert_eq!(t.stat(402, 0), Ok((371, 0)));
    assert_eq!(t.stat(183, 0), Err("only D2R has it"));
    assert_eq!(t.stat(539, 0), Err("a number that the realm's table does not have"));
    assert_eq!(t.stat(u16::MAX, 0), Err("a number that the realm's table does not have"));
}

#[test]
fn what_a_parameter_names_moves_with_it() {
    let t = tables();
    let skill = native(&t, Table::Skills, 1000);
    let state = native(&t, Table::States, 230);
    let monster = native(&t, Table::MonStats, 1700);
    assert!(skill != 1000 && state != 230 && monster != 1700, "rows that moved");
    let stat = |classic| native(&t, Table::ItemStatCost, classic) as u16;
    for (row, given, wanted) in [
        (20, skill, 1000),
        (151, skill, 1000),
        (25, 357 << 6 | 63, 0),
        (98, state, 230),
        (155, monster, 1700),
        (83, 6, 6),
        (188, 6 << 3 | 2, 6 << 3 | 2),
        (345, native(&t, Table::ItemTypes, 110), 110),
        (180, 1234, 1234),
    ] {
        let expected =
            if wanted == 0 { Err("a stat about something that 1.14d does not have") } else { Ok((row as u16, wanted)) };
        assert_eq!(t.stat(stat(row), given), expected, "stat {row}");
    }
    let low = native(&t, Table::Skills, 700);
    assert_ne!(low, 700);
    assert_eq!(t.stat(stat(25), low << 6 | 33), Ok((25, 700 << 6 | 33)));
    assert_eq!(t.stat(stat(30), low << 6), Ok((30, 700 << 6)));
}

#[test]
fn a_stat_about_something_that_only_d2r_has_is_left_out() {
    let t = tables();
    let gone = Err("a stat about something that 1.14d does not have");
    assert_eq!(t.stat(20, only_native(&t, Table::Skills)), gone);
    assert_eq!(t.stat(98, only_native(&t, Table::States)), gone);
    assert_eq!(t.stat(155, 742), gone, "a stand-in is only for the eyes");
    assert_eq!(t.stat(83, 7), gone, "nobody is a Warlock here");
    assert_eq!(t.stat(188, 7 << 3), gone);
    assert_eq!(t.stat(188, 3), gone, "a class has three tabs");
    assert_eq!(t.stat(20, 5000), gone);
    assert_eq!(t.stat(5, 0x1_0000), Err("a stat's parameter out of range"));
}

#[test]
fn the_realms_widths_are_the_engines_but_for_a_few() {
    let t = tables();
    assert_eq!(t.native_width(378), t.width(200));
    let bits = |stat| t.native_width(stat).map(|w| (w.bits, w.param_bits, w.signed));
    assert_eq!(bits(350), Some((11, 0, false)));
    assert_eq!(bits(203), Some((8, 16, true)));
    assert_eq!(bits(183), None);
    assert_eq!(bits(539), None);
    let (moved, same) = (1770, 100);
    assert_eq!(t.native_look(same), t.look(same));
    assert_eq!(t.native_look(1300), t.look(t.exact(Table::MonStats, 1300).unwrap()));
    assert_ne!(t.native_look(moved), t.look(t.exact(Table::MonStats, moved.into()).unwrap()));
    assert!(t.native_look(734).is_some(), "only D2R has it");
    assert_eq!(t.native_look(1839), None);
}

#[test]
fn a_monster_may_have_no_look_but_not_a_wrong_one() {
    let maps = Arc::new(MapBundle::median().unwrap());
    let mut rows = made_up_rows(&maps);
    rows.monsters[1753] = 0xFFFF;
    let t = Tables::new(maps.clone(), rows.clone()).unwrap();
    assert_eq!(t.look(1753), None);
    rows.monsters[1753] = 1210;
    assert_eq!(Tables::new(maps, rows).unwrap_err(), TableError::Value("monstats"));
}

#[test]
fn a_value_that_names_a_row_moves_with_it() {
    let t = tables();
    assert_eq!(t.named(None, 350, 429), Some(Ok(357)));
    assert_eq!(t.named(Some(41), 350, 391), Some(Err("only D2R has it")), "a stand-in is another skill");
    assert_eq!(t.named(Some(142), 355, 743), Some(Ok(11)), "a stand-in shows the monster");
    assert_eq!(t.named(Some(142), 355, -1), Some(Err("a number that the realm's table does not have")));
    assert_eq!((t.named(Some(41), 355, 743), t.named(None, 6, 429)), (None, None));
}
