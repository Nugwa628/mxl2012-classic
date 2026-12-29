// SPDX-License-Identifier: AGPL-3.0-or-later
//! The same checks with the realm's own 1.14d tables, which are not in the repository:
//! `XPLAY_TABLES=tables.tsv cargo test --release --test real_tables -- --ignored`
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;
#[path = "../examples/tsv/mod.rs"]
mod tsv;

use std::collections::HashSet;

use common::{child, pack_item, pack_rune, pack_stat, world};
use xplay_core::abi::TableKind;
use xplay_core::rows::RowTables;
use xplay_items::codec::{Body, Compact, Details, Full, Item, Lists, Place, Stat, flag, read_wire, write_save, write_wire};
use xplay_items::packet::Frame;
use xplay_items::tables::item_flag as f;
use xplay_items::{Event, ItemRow, LegacyTables, Output, Side, Translator, convert, maps};

fn rows() -> tsv::Rows {
    tsv::read(&std::env::var("XPLAY_TABLES").expect("XPLAY_TABLES names the table file")).unwrap()
}

fn base(row: &ItemRow) -> Item {
    let (armor, wears) = (row.is(f::ARMOR), row.is(f::ARMOR | f::WEAPON));
    let place = Place::Stored { body_loc: 0, x: 1, y: 2, page: 1 };
    let code = maps::code_to_native(row.code);
    if row.is(f::COMPACT) {
        let c = Compact {
            code,
            gold: row.is(f::GOLD).then(Default::default),
            quest_difficulty: row.is(f::QUEST_DIFFICULTY).then_some(1),
            ..Compact::default()
        };
        return Item { flags: flag::IDENTIFIED | flag::COMPACT, version: 101, mode: 0, place, body: Body::Compact(c), pad: 0 };
    }
    let full = Full {
        code,
        level: 85,
        quality: 2,
        details: Details {
            charm: row.is(f::CHARM).then_some((true, 5)),
            monster: (row.is(f::BODY_PART) && !row.is(f::PLAYER_BODY_PART)).then_some(5),
            book: row.is(f::SCROLL | f::BOOK).then_some(1),
            ..Details::default()
        },
        armor_class: armor.then_some(500),
        max_durability: wears.then_some(60),
        durability: wears.then_some(59),
        gold: (row.is(f::GOLD) && !wears).then(Default::default),
        quantity: row.is(f::STACKABLE).then_some(20),
        lists: Some(Lists::default()),
        ..Full::default()
    };
    Item { flags: flag::IDENTIFIED, version: 101, mode: 0, place, body: Body::Full(Box::new(full)), pad: 0 }
}

fn legacy(output: &Output, t: &LegacyTables) -> Item {
    let Output::Item { packet, .. } = output else { panic!("{output:?}") };
    read_wire(Frame::parse(packet).unwrap().bits, t.view(Side::Legacy)).unwrap()
}

#[test]
#[ignore = "needs XPLAY_TABLES"]
fn every_base_goes_over_and_back() {
    let rows = rows();
    let t = rows.load().unwrap();
    for row in &rows.items {
        let item = base(row);
        let packet = world(1, &item, &t);
        let mut out = Vec::new();
        Translator::new(t.clone()).push(&packet, &mut out);
        let shown = legacy(&out[0], &t);
        assert_eq!(shown.code(), row.code);
        assert_eq!(convert::to_native(&shown, &t).unwrap(), item);
    }
    println!("{} bases", rows.items.len());
}

#[test]
#[ignore = "needs XPLAY_TABLES"]
fn the_packed_rows_give_the_same_tables() {
    let rows = rows();
    let t = rows.load().unwrap();
    let sizes = t.sizes();
    let mut tables = RowTables::default();
    for (kind, packed) in [
        (TableKind::Stats, rows.stats.iter().flat_map(pack_stat).collect()),
        (TableKind::Items, rows.items.iter().flat_map(pack_item).collect()),
        (TableKind::Runes, rows.runes.iter().flat_map(pack_rune).collect()),
        (TableKind::Counts, [sizes.set_items, sizes.unique_items, sizes.books, 0, 0, 0, 0, 0, 0].map(u32::to_le_bytes).concat()),
    ] {
        assert!(tables.set(kind, packed));
    }
    let packed = LegacyTables::from_row_tables(common::bundle(), &tables).unwrap();
    assert_eq!(packed.sizes(), sizes);
    for side in [Side::Legacy, Side::Native] {
        for id in 0..1024 {
            assert_eq!(packed.view(side).stat(id), t.view(side).stat(id), "{side:?} {id}");
        }
    }
    for item in &rows.items {
        let item = packed.view(Side::Legacy).item(item.code).unwrap();
        assert_eq!(Some(item), t.view(Side::Legacy).item(item.code));
        for row in &rows.runes {
            let runes: Vec<_> = row.runes.iter().flatten().copied().collect();
            assert_eq!(packed.runeword(item, &runes), t.runeword(item, &runes));
        }
    }
}

/// Every complete row, on every base type it can be made in, against a plain walk over the rows.
#[test]
#[ignore = "needs XPLAY_TABLES"]
fn every_runeword_has_its_name() {
    let rows = rows();
    let t = rows.load().unwrap();
    let bases: Vec<_> = rows.items.iter().filter(|r| r.is(f::HAS_INVENTORY) && !r.is(f::COMPACT)).collect();
    // One base for each set of types: the rule looks at nothing else.
    let mut seen = HashSet::new();
    let bases: Vec<_> = bases.into_iter().filter(|b| seen.insert(&b.types)).collect();
    let (mut named, mut tried, mut textless, mut shadowed) = (HashSet::new(), 0, HashSet::new(), HashSet::new());
    for row in rows.runes.iter().filter(|r| r.complete) {
        let runes: Vec<_> = row.runes.iter().flatten().copied().collect();
        let same: Vec<_> = rows.runes.iter().filter(|r| r.complete && r.runes == row.runes).collect();
        let is = |base: &ItemRow, types: &[u16]| types.iter().any(|t| *t != 0 && base.types.contains(t));
        for base_row in bases.iter().filter(|b| is(b, &row.itypes) && !is(b, &row.etypes)) {
            let first = same.iter().find(|r| is(base_row, &r.itypes) && !is(base_row, &r.etypes)).unwrap();
            let mut item = base(base_row);
            item.flags |= flag::RUNEWORD | flag::SOCKETED;
            let Body::Full(full) = &mut item.body else { panic!() };
            (full.n_socketed, full.sockets, full.runeword) = (runes.len() as u32, Some(runes.len() as u32), Some(0));
            full.lists.as_mut().unwrap().runeword = Some(Vec::new());
            let mut translator = Translator::new(t.clone());
            let mut out = Vec::new();
            translator.push(&world(1, &item, &t), &mut out);
            for (at, code) in runes.iter().enumerate() {
                assert_eq!(out, []);
                let rune = rows.items.iter().find(|r| r.code == *code).unwrap();
                translator.push(&child(2 + at as u32, 1, &base(rune), &t), &mut out);
            }
            assert_eq!(out.len(), runes.len() + 1);
            let text = legacy(&out[0], &t).full().unwrap().runeword.unwrap();
            tried += 1;
            if first.string_id == 0 {
                assert_eq!(text, u32::from(convert::BLANK_NAME));
                textless.insert(first.row);
            } else {
                assert_eq!(text, u32::from(first.string_id));
                named.insert(first.row);
            }
            if first.row != row.row {
                shadowed.insert(row.row);
            }
        }
    }
    let complete = rows.runes.iter().filter(|r| r.complete).count();
    let reached = named.len() + textless.len();
    println!("{complete} complete rows, {reached} reached, {} without text, {} bases tried", textless.len(), tried);
    let missed: Vec<_> =
        rows.runes.iter().filter(|r| r.complete && !named.contains(&r.row) && !textless.contains(&r.row)).collect();
    println!("not reached: {:?}", missed.iter().map(|r| (r.row, shadowed.contains(&r.row))).collect::<Vec<_>>());
}

/// Every stat with its real widths, at the ends and in the middle of its range, both ways.
#[test]
#[ignore = "needs XPLAY_TABLES"]
fn every_real_stat_goes_over() {
    let rows = rows();
    let t = rows.load().unwrap();
    let sword = rows.items.iter().find(|r| r.is(f::WEAPON) && !r.is(f::STACKABLE)).unwrap();
    let (mut moved, mut clamped) = (0, 0);
    for row in &rows.stats {
        let id = common::native_id(xplay_core::maps::Table::ItemStatCost, row.id.into()).unwrap();
        if matches!(row.id, 18 | 49 | 51 | 53 | 55 | 56 | 58 | 59) {
            continue;
        }
        let top = ((1u64 << row.save_bits) - 1) as u32;
        for raw in [0, top / 2, top] {
            let raw = if row.id == 326 { 0 } else { raw };
            let mut item = base(sword);
            let Body::Full(full) = &mut item.body else { panic!() };
            full.lists.as_mut().unwrap().own = vec![Stat { id, raw, ..Stat::default() }];
            let bytes = write_wire(&item, t.view(Side::Native)).unwrap();
            let mut events = Vec::new();
            let shown = convert::to_legacy(&read_wire(&bytes, t.view(Side::Native)).unwrap(), &t, None, &mut events).unwrap();
            write_save_too(&item, &t);
            let new = shown.full().unwrap().lists.as_ref().unwrap().own[0];
            assert_eq!(new.id, u32::from(row.id));
            if let [Event::ValueClamped { .. }] = events[..] {
                assert!(matches!(row.id, 7 | 89) && new.raw == 0);
                clamped += 1;
                continue;
            }
            assert_eq!(events, []);
            assert_eq!(convert::to_native(&shown, &t).unwrap(), item);
            moved += 1;
        }
    }
    println!("{moved} exact, {clamped} below the range");
}

fn write_save_too(item: &Item, t: &LegacyTables) {
    let mut item = item.clone();
    let Body::Full(full) = &mut item.body else { panic!() };
    full.seed = Some(1);
    write_save(&item, t.view(Side::Native)).unwrap();
}
