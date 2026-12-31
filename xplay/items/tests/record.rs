// SPDX-License-Identifier: AGPL-3.0-or-later
//! One record: the format, the change of numbers, and bad input.
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use std::sync::Arc;

use common::*;
use d2_items::layout::item as oracle;
use d2_tables::{BaseColumns, SaveTables, StatColumns};
use proptest::prelude::*;
use xplay_core::maps::{Edition, MapBundle, Table};
use xplay_items::codec::{Body, Form, Item, Lists, Stat, flag, read_save, read_wire, write_save, write_wire};
use xplay_items::tables::{View, item_flag};
use xplay_items::{Error, Event, LegacyTables, Side, TableError, TableSizes, convert, maps};

fn write(item: &Item, form: Form, view: View) -> Vec<u8> {
    match form {
        Form::Wire => write_wire(item, view),
        Form::Save => write_save(item, view),
    }
    .unwrap()
}

fn read(bytes: &[u8], form: Form, view: View) -> Result<Item, Error> {
    match form {
        Form::Wire => read_wire(bytes, view),
        Form::Save => {
            let mut at = 0;
            let item = read_save(bytes, &mut at, view)?;
            assert_eq!(at, bytes.len());
            Ok(item)
        }
    }
}

/// The tables for the protocol crate's own item reader, which shares no code with this crate.
struct Oracle<'a>(View<'a>);

impl SaveTables for Oracle<'_> {
    fn base(&self, code: [u8; 4]) -> Option<BaseColumns> {
        let row = self.0.item(code)?;
        Some(BaseColumns {
            armor: row.is(item_flag::ARMOR),
            weapon: row.is(item_flag::WEAPON),
            gold: row.is(item_flag::GOLD),
            stackable: row.is(item_flag::STACKABLE),
            quest: row.is(item_flag::QUEST_DIFFICULTY),
            quest_diff_check: row.is(item_flag::QUEST_DIFFICULTY),
            charm: row.is(item_flag::CHARM),
            body_part: row.is(item_flag::BODY_PART) && !row.is(item_flag::PLAYER_BODY_PART),
            scroll_or_book: row.is(item_flag::SCROLL | item_flag::BOOK),
            ..BaseColumns::default()
        })
    }

    fn stat(&self, id: u16) -> Option<StatColumns> {
        let s = self.0.stat(id.into())?;
        Some(StatColumns {
            save_bits: s.save_bits,
            save_add: s.save_add.into(),
            save_param_bits: s.save_param_bits,
            ..StatColumns::default()
        })
    }

    fn data_profile(&self) -> d2_tables::DataProfile {
        match self.0.side() {
            Side::Legacy => d2_tables::DataProfile::Legacy114d,
            Side::Native => d2_tables::DataProfile::D2r34Extended,
        }
    }
}

fn sides() -> impl Strategy<Value = (Side, Form)> {
    (any::<bool>(), any::<bool>())
        .prop_map(|(native, save)| (if native { Side::Native } else { Side::Legacy }, if save { Form::Save } else { Form::Wire }))
}

/// The meaning of a list: legacy stat, parameter in legacy numbers, value without Save Add. Worked out here from the maps
/// alone, not with the crate's conversion.
fn meaning(list: &[Stat], side: Side) -> Vec<(u32, u32, i64, [u32; 2])> {
    let add = |stat: u32| {
        let row = maps::save_adds().iter().find(|a| u32::from(a.0) == stat);
        row.map_or(0, |a| i64::from(if side == Side::Legacy { a.1 } else { a.2 }))
    };
    list.iter()
        .map(|s| {
            let stat = if side == Side::Legacy { s.id } else { legacy_id(Table::ItemStatCost, s.id).unwrap() };
            let id = |table: Table, id: u32| if side == Side::Legacy { id } else { legacy_id(table, id).unwrap() };
            let param = match stat {
                97 | 107 | 151 => id(Table::Skills, s.param),
                195..=201 | 204 | 260 | 266 | 277 | 282 | 283 | 284 | 292 | 371 => {
                    id(Table::Skills, s.param / 64) * 64 + s.param % 64
                }
                98 => id(Table::States, s.param),
                155 => id(Table::MonStats, s.param),
                _ => s.param,
            };
            (stat, param, i64::from(s.raw) - add(stat), s.follow)
        })
        .collect()
}

fn lists(item: &Item) -> Option<&Lists> {
    item.full()?.lists.as_ref()
}

/// The item with everything blank that a conversion may change.
fn without_numbers(mut item: Item) -> Item {
    item.pad = 0;
    match &mut item.body {
        Body::Short { code } => *code = [0; 4],
        Body::Compact(c) => {
            c.code = [0; 4];
            c.ear.iter_mut().for_each(|e| e.class = 0);
        }
        Body::Full(f) => {
            f.code = [0; 4];
            f.ear.iter_mut().for_each(|e| e.class = 0);
            f.details.monster = f.details.monster.map(|_| 0);
            f.runeword = f.runeword.map(|_| 0);
            f.lists.iter_mut().flat_map(Lists::iter_mut).for_each(Vec::clear);
        }
    }
    item
}

proptest! {
    #![proptest_config(ProptestConfig { cases: 4000, failure_persistence: None, ..ProptestConfig::default() })]

    #[test]
    fn what_is_written_is_read_back((side, form) in sides(), bytes in prop::collection::vec(any::<u8>(), 0..1500), pad: u8) {
        let t = tables();
        let view = t.view(side);
        let made = item(&mut Choices(&bytes), side, form, &t);
        let written = write(&made, form, view);
        prop_assert_eq!(&read(&written, form, view).unwrap(), &made);
        // Any padding survives: an odd last byte still gives one record.
        let mut odd = written.clone();
        let last = odd.last_mut().unwrap();
        *last |= pad & 0x80;
        if let Ok(item) = read(&odd, form, view) {
            prop_assert_eq!(write(&item, form, view), odd);
        }
    }

    /// The numbers that have other rows or ranges on the other side are the only ones that change: not the seed, a gold
    /// amount, a name or a flag.
    #[test]
    fn everything_else_goes_over_as_it_is((_, form) in sides(), bytes in prop::collection::vec(any::<u8>(), 0..1500)) {
        let t = tables();
        for side in [Side::Native, Side::Legacy] {
            let made = item(&mut Choices(&bytes), side, form, &t);
            let out = if side == Side::Native { convert::to_legacy(&made, &t, None, &mut Vec::new()) } else { convert::to_native(&made, &t) };
            let Ok(out) = out else { continue };
            prop_assert_eq!(without_numbers(out), without_numbers(made));
        }
    }

    #[test]
    fn the_protocol_crate_reads_the_same((side, form) in sides(), bytes in prop::collection::vec(any::<u8>(), 0..1500)) {
        let t = tables();
        let view = t.view(side);
        let made = item(&mut Choices(&bytes), side, form, &t);
        let written = write(&made, form, view);
        let bits = if form == Form::Save { &written[2..] } else { &written[..] };
        let params = oracle::Params { server: form == Form::Save };
        let read = oracle::Item::decode(bits, &params, &Oracle(view)).unwrap();
        prop_assert!(read.trailing.is_empty());
        prop_assert_eq!((read.flags, u32::from(read.format), u32::from(read.mode)), (made.flags, made.version, made.mode));
        prop_assert_eq!(read.encode(&Oracle(view)).unwrap(), bits);
    }

    #[test]
    fn legacy_to_native_and_back((_, form) in sides(), bytes in prop::collection::vec(any::<u8>(), 0..1500)) {
        let t = tables();
        let made = item(&mut Choices(&bytes), Side::Legacy, form, &t);
        let native = convert::to_native(&made, &t).unwrap();
        let read = read(&write(&native, form, t.view(Side::Native)), form, t.view(Side::Native)).unwrap();
        prop_assert_eq!(&read, &native);
        let mut events = Vec::new();
        let name = made.full().and_then(|f| f.runeword).map(|n| n as u16);
        prop_assert_eq!(convert::to_legacy(&read, &t, name, &mut events).unwrap(), made);
        prop_assert_eq!(events, []);
    }

    #[test]
    fn native_to_legacy_and_back((_, form) in sides(), bytes in prop::collection::vec(any::<u8>(), 0..1500)) {
        let t = tables();
        let made = item(&mut Choices(&bytes), Side::Native, form, &t);
        let mut events = Vec::new();
        let name = made.full().and_then(|f| f.runeword).map(|n| n as u16);
        let legacy = convert::to_legacy(&made, &t, name, &mut events).unwrap();
        prop_assert_eq!(events, []);
        let read = read(&write(&legacy, form, t.view(Side::Legacy)), form, t.view(Side::Legacy)).unwrap();
        if let (Some(a), Some(b)) = (lists(&made), lists(&read)) {
            for (a, b) in a.iter().zip(b.iter()) {
                prop_assert_eq!(meaning(a, Side::Native), meaning(b, Side::Legacy));
            }
        }
        prop_assert_eq!(convert::to_native(&read, &t).unwrap(), made);
    }

    #[test]
    fn any_bytes_give_an_item_or_an_error((side, form) in sides(), bytes in prop::collection::vec(any::<u8>(), 0..300)) {
        let t = tables();
        let bytes = if form == Form::Save { [b"JM", &bytes[..]].concat() } else { bytes };
        let mut at = 0;
        let item = match form {
            Form::Wire => read_wire(&bytes, t.view(side)),
            Form::Save => read_save(&bytes, &mut at, t.view(side)),
        };
        if let Ok(item) = item {
            let written = write(&item, form, t.view(side));
            prop_assert_eq!(&written[..], if form == Form::Save { &bytes[..at] } else { &bytes[..] });
        }
    }

    #[test]
    fn a_damaged_item_gives_an_item_or_an_error(
        (side, form) in sides(),
        bytes in prop::collection::vec(any::<u8>(), 0..1500),
        flips in prop::collection::vec(any::<prop::sample::Index>(), 1..4),
        cut: Option<prop::sample::Index>,
    ) {
        let t = tables();
        let mut written = write(&item(&mut Choices(&bytes), side, form, &t), form, t.view(side));
        for flip in flips {
            let bit = flip.index(written.len() * 8);
            written[bit / 8] ^= 1 << (bit % 8);
        }
        if let Some(cut) = cut {
            written.truncate(cut.index(written.len()));
        }
        let mut at = 0;
        let read = match form {
            Form::Wire => read_wire(&written, t.view(side)),
            Form::Save => read_save(&written, &mut at, t.view(side)),
        };
        let Ok(item) = read else { return Ok(()) };
        if side == Side::Native {
            if let Ok(legacy) = convert::to_legacy(&item, &t, None, &mut Vec::new()) {
                write(&legacy, form, t.view(Side::Legacy));
            }
        } else if let Ok(native) = convert::to_native(&item, &t) {
            write(&native, form, t.view(Side::Native));
        }
    }
}

#[test]
fn every_stat_moves_and_keeps_its_meaning() {
    let t = tables();
    for legacy in 0..508u32 {
        if matches!(legacy, 18 | 49 | 51 | 53 | 55 | 56 | 58 | 59) {
            continue;
        }
        for seed in 0..40u8 {
            let bytes: Vec<u8> = (0..40).map(|n: u8| n.wrapping_mul(37).wrapping_add(seed.wrapping_mul(101)) ^ seed).collect();
            let stat = stat(&mut Choices(&bytes), Side::Native, &t, legacy);
            let mut events = Vec::new();
            let shown = convert::to_legacy(&with_stats(SWORD, &[stat]), &t, None, &mut events).unwrap();
            let list = &lists(&shown).unwrap().own;
            assert_eq!(meaning(list, Side::Legacy), meaning(&[stat], Side::Native), "stat {legacy}");
            assert_eq!(events, []);
        }
    }
}

/// The special stats of the format have the same number on both sides, so one constant serves both.
#[test]
fn the_formats_own_stats_do_not_move() {
    for stat in [0, 1, 2, 3, 17, 18, 31, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 72, 73, 194, 326, 356] {
        assert_eq!(native_id(Table::ItemStatCost, stat), Some(stat));
    }
}

fn shown(item: &Item) -> (Item, Vec<Event>) {
    let mut events = Vec::new();
    let item = convert::to_legacy(item, &tables(), None, &mut events).unwrap();
    (item, events)
}

fn st(id: u32, param: u32, raw: u32) -> Stat {
    Stat { id, param, raw, ..Stat::default() }
}

#[test]
fn save_add_differs_for_life_and_light_radius() {
    let (item, events) = shown(&with_stats(SWORD, &[st(7, 0, 250 + 40), st(89, 0, 20 + 3)]));
    assert_eq!(lists(&item).unwrap().own, [st(7, 0, 150 + 40), st(89, 0, 5 + 3)]);
    assert_eq!(events, []);
}

#[test]
fn a_value_below_the_legacy_range_is_the_lowest_and_says_so() {
    let (item, events) = shown(&with_stats(SWORD, &[st(7, 0, 10), st(89, 0, 14)]));
    assert_eq!(lists(&item).unwrap().own, [st(7, 0, 0), st(89, 0, 0)]);
    let clamped = |stat, raw| Event::ValueClamped { stat, raw, shown: 0 };
    assert_eq!(events, [clamped(7, 10), clamped(89, 14)]);
}

#[test]
fn a_value_above_the_native_range_is_an_error() {
    let t = tables();
    assert_eq!(convert::to_native(&with_stats(SWORD, &[st(7, 0, 2040)]), &t), Err(Error::Value { stat: 7, raw: 2040 }));
    assert_eq!(convert::to_native(&with_stats(SWORD, &[st(89, 0, 241)]), &t), Err(Error::Value { stat: 89, raw: 241 }));
    assert!(convert::to_native(&with_stats(SWORD, &[st(7, 0, 1947), st(89, 0, 240)]), &t).is_ok());
}

#[test]
fn native_only_stats_are_left_out_and_named() {
    for &(id, bits, _) in maps::native_only_stats(Edition::V005) {
        let raw = u32::from(bits > 0);
        let (item, events) = shown(&with_stats(SWORD, &[st(31, 0, 5), st(id.into(), 0, raw), st(21, 0, 9)]));
        assert_eq!(lists(&item).unwrap().own, [st(31, 0, 5), st(21, 0, 9)]);
        assert_eq!(events, [Event::StatDropped { stat: id.into(), param: 0, raw }]);
    }
}

/// 203, 361 and 362 are rows of the Warlock's tables, the other native-only stats are still left out.
#[test]
fn the_warlock_tables_have_three_more_stats() {
    let t = warlock_tables();
    assert_eq!(t.check_realm(), Ok(()));
    for (native, legacy) in [(203, 508), (361, 509), (362, 510)] {
        assert_eq!(t.exact(Table::ItemStatCost, Side::Legacy, native), Some(legacy));
        assert_eq!(t.view(Side::Legacy).stat(legacy), t.view(Side::Native).stat(native));
        assert_eq!(tables().exact(Table::ItemStatCost, Side::Legacy, native), None);
    }
    for &(id, bits, _) in maps::native_only_stats(Edition::Warlock) {
        assert_eq!(t.exact(Table::ItemStatCost, Side::Legacy, id.into()), None);
        assert_eq!(t.view(Side::Native).stat(id.into()).map(|s| s.save_bits), Some(bits.into()));
    }
}

fn warlock_tables() -> LegacyTables {
    let maps = Arc::new(MapBundle::median_warlock().unwrap());
    LegacyTables::from_rows(maps, &stat_rows_for(Edition::Warlock), &item_rows(), &[], SIZES).unwrap()
}

#[test]
fn parameters_without_a_legacy_number_are_left_out_and_named() {
    // Skill 357 and monster 742 are native only, class 8 does not exist; 1110 is too large for skill and level.
    let bad = [st(107, 357, 3), st(155, 742, 9), st(83, 8, 2), st(195, 357 << 6 | 5, 7), st(188, 8 << 3, 1)];
    let (item, events) = shown(&with_stats(SWORD, &bad));
    assert_eq!(lists(&item).unwrap().own, []);
    assert_eq!(events.len(), bad.len());
    for (event, s) in events.iter().zip(&bad) {
        assert_eq!(*event, Event::ParameterDropped { stat: s.id, param: s.param, raw: s.raw });
    }
}

#[test]
fn a_skill_with_level_must_fit_sixteen_bits() {
    let t = tables();
    let native = pairs(Table::Skills).find(|p| p.0 < 1024 && p.1 >= 1024).unwrap();
    assert_eq!(
        convert::to_native(&with_stats(SWORD, &[st(195, native.0 << 6 | 1, 7)]), &t),
        Err(Error::Parameter { stat: 195, param: native.0 << 6 | 1 })
    );
    let legacy = pairs(Table::Skills).find(|p| p.0 >= 1024 && p.1 < 1024).unwrap();
    assert_eq!(
        convert::to_native(&with_stats(SWORD, &[st(195, legacy.0 << 6 | 1, 7)]), &t),
        Err(Error::Parameter { stat: 195, param: legacy.0 << 6 | 1 })
    );
    let (_, events) = shown(&with_stats(SWORD, &[st(195, legacy.1 << 6 | 1, 7)]));
    assert_eq!(events, [Event::ParameterDropped { stat: 195, param: legacy.1 << 6 | 1, raw: 7 }]);
}

#[test]
fn one_function_moves_stats_everywhere() {
    let t = tables();
    let to = |side, stat, param| convert::stat_and_param(&t, side, stat, param);
    assert_eq!(to(Side::Legacy, 378, 429 << 6 | 3), Ok((200, 357 << 6 | 3)));
    assert_eq!(to(Side::Native, 200, 357 << 6 | 3), Ok((378, 429 << 6 | 3)));
    assert_eq!(to(Side::Legacy, 72, 0), Ok((72, 0)));
    assert_eq!(to(Side::Legacy, 185, 0), Err(Error::UnknownStat(185)));
    assert_eq!(to(Side::Legacy, 9999, 0), Err(Error::UnknownStat(9999)));
    assert_eq!(to(Side::Native, 508, 0), Err(Error::UnknownStat(508)));
    assert_eq!(to(Side::Legacy, 107, 357), Err(Error::Parameter { stat: 107, param: 357 }));
}

#[test]
fn codes_swap_their_mark() {
    let t = tables();
    for (legacy, native) in maps::codes() {
        let (item, _) = shown(&plain(native));
        assert_eq!(item.code(), legacy);
        assert_eq!(convert::to_native(&item, &t).unwrap().code(), native);
        assert_eq!(
            read_wire(&write(&plain(native), Form::Wire, t.view(Side::Native)), t.view(Side::Legacy)),
            Err(Error::UnknownCode(native))
        );
    }
}

#[test]
fn a_body_part_shows_its_monster() {
    let part = |monster| {
        let mut item = plain(BODY);
        full_mut(&mut item).details.monster = Some(monster);
        item
    };
    let (legacy, native) = pairs(Table::MonStats).find(|p| p.0 != p.1 && p.0 < 1024 && p.1 < 1024).unwrap();
    assert_eq!(shown(&part(native)).0.full().unwrap().details.monster, Some(legacy));
    let gone = pairs(Table::MonStats).find(|p| p.0 >= 1024 && p.1 < 1024).unwrap().1;
    for monster in [742, gone] {
        assert_eq!(convert::to_legacy(&part(monster), &tables(), None, &mut Vec::new()), Err(Error::Monster(monster)));
    }
}

#[test]
fn a_class_7_ear_is_kept() {
    let mut item = plain(COINS);
    item.flags |= flag::EAR;
    if let Body::Compact(c) = &mut item.body {
        c.code = xplay_items::codec::EAR_CODE;
        c.ear = Some(xplay_items::codec::Ear { class: 7, level: 90, name: b"Someone".to_vec() });
    }
    let (out, events) = shown(&item);
    let Body::Compact(c) = &out.body else { panic!() };
    assert_eq!(c.ear.as_ref().unwrap().class, 7);
    assert_eq!(events, []);
    assert_eq!(convert::to_native(&item, &tables()), Ok(item));
}

#[test]
fn a_runeword_without_a_name_is_blank() {
    let (item, events) = shown(&runeword(SWORD, 2));
    assert_eq!(item.full().unwrap().runeword, Some(convert::BLANK_NAME.into()));
    assert_eq!(events, [Event::RunewordUnresolved]);
}

fn refused(item: &Item) -> Error {
    convert::to_legacy(item, &tables(), None, &mut Vec::new()).unwrap_err()
}

#[test]
fn what_the_client_would_not_load_is_refused() {
    let mut item = with_stats(SWORD, &[st(0, 0, 110), st(0, 0, 111)]);
    assert_eq!(refused(&item), Error::StrengthTwice);
    assert_eq!(convert::to_native(&item, &tables()), Err(Error::StrengthTwice));
    // The stat between them is native only.
    full_mut(&mut item).lists.as_mut().unwrap().own.insert(1, st(185, 0, 1));
    assert_eq!(refused(&item), Error::StrengthTwice);

    let mut item = plain(SWORD);
    item.flags |= flag::SOCKETED;
    full_mut(&mut item).sockets = Some(7);
    assert_eq!(refused(&item), Error::TooManySockets(7));
    let mut item = plain(SWORD);
    full_mut(&mut item).n_socketed = 7;
    assert_eq!(refused(&item), Error::TooManySockets(7));
    for quality in [0, 10, 15] {
        let mut item = plain(SWORD);
        full_mut(&mut item).quality = quality;
        assert_eq!(refused(&item), Error::BadQuality(quality));
    }
    let mut item = plain(SWORD);
    full_mut(&mut item).quality = 5;
    for row in [SIZES.set_items, 0xFFF] {
        full_mut(&mut item).details.row = Some(row);
        assert_eq!(refused(&item), Error::NoSetRow);
        assert_eq!(convert::to_native(&item, &tables()), Err(Error::NoSetRow));
    }
    full_mut(&mut item).details.row = Some(SIZES.set_items - 1);
    assert!(convert::to_legacy(&item, &tables(), None, &mut Vec::new()).is_ok());
    let mut item = plain(MARKED);
    item.flags |= flag::RUNEWORD;
    assert_eq!(refused(&item), Error::RunewordWithoutField);
}

#[test]
fn a_name_of_sixteen_is_refused() {
    let t = tables();
    let view = t.view(Side::Native);
    let mut item = plain(SWORD);
    item.flags |= flag::NAMED;
    full_mut(&mut item).name = Some(vec![b'a'; 15]);
    let good = write(&item, Form::Wire, view);
    assert_eq!(read_wire(&good, view).unwrap(), item);
    full_mut(&mut item).name = Some(vec![b'a'; 16]);
    assert_eq!(write_wire(&item, view), Err(Error::NameTooLong));
    // The final 0 of the name overwritten: the reader stops at 16 as well.
    let differs = {
        let mut other = item.clone();
        full_mut(&mut other).name = Some(vec![b'a'; 14]);
        write(&other, Form::Wire, view)
    };
    let start = good.iter().zip(&differs).position(|(a, b)| a != b).unwrap() * 8;
    let run = (start..start + 32).find(|&at| {
        let mut bad = good.clone();
        for bit in at..at + 7 {
            bad[bit / 8] |= 1 << (bit % 8);
        }
        read_wire(&bad, view) == Err(Error::NameTooLong)
    });
    assert!(run.is_some());
}

#[test]
fn unknown_stats_and_codes_and_endless_lists() {
    let t = tables();
    let view = t.view(Side::Native);
    let mut bits = d2_bits::Writer::default();
    let head = write(&plain(RING), Form::Wire, view);
    let mut r = d2_bits::Reader::new(&head);
    // The empty list ends with ten set bits; everything before is the item.
    let end = (0..head.len() * 8 - 9).rev().find(|&at| (at..at + 10).all(|b| head[b / 8] >> (b % 8) & 1 == 1)).unwrap();
    for _ in 0..end {
        bits.bits(r.bits(1).unwrap(), 1);
    }
    let mut unknown = bits.clone();
    unknown.bits(600, 10);
    assert_eq!(read_wire(&unknown.finish(), view), Err(Error::UnknownStat(600)));
    // Stat 326 stores no value, so many fit; the list never ends.
    let mut endless = bits;
    for _ in 0..5000 {
        endless.bits(326, 10);
    }
    assert_eq!(read_wire(&endless.finish(), view), Err(Error::TooManyStats));
    assert_eq!(read_wire(&write(&plain(SWORD), Form::Wire, view)[..9], view), Err(Error::Truncated { bit: 60 }));
    let mut long = write(&plain(SWORD), Form::Wire, view);
    long.push(0);
    assert!(matches!(read_wire(&long, view), Err(Error::Trailing { .. })));
}

#[test]
fn an_unidentified_item_keeps_its_hidden_socket_count() {
    let t = tables();
    let mut item = plain(ARMOR);
    item.flags &= !flag::IDENTIFIED;
    let f = full_mut(&mut item);
    f.lists = None;
    f.hidden_sockets = Some(4);
    let bytes = write(&item, Form::Wire, t.view(Side::Native));
    assert_eq!(read_wire(&bytes, t.view(Side::Native)).unwrap(), item);
    let (out, events) = shown(&item);
    assert_eq!(out.full().unwrap().hidden_sockets, Some(4));
    assert_eq!(events, []);
}

/// The map says that native stat 183 is legacy 182; as many rows as before, but 183 is one of the native-only stats here.
#[test]
fn another_id_map_with_as_many_rows_is_refused() {
    assert_another_map_is_refused(include_str!("../../core/maps/median.map"), Edition::V005);
}

#[test]
fn another_warlock_id_map_with_as_many_rows_is_refused() {
    assert_another_map_is_refused(include_str!("../../core/maps/median-warlock.map"), Edition::Warlock);
}

fn assert_another_map_is_refused(map: &str, edition: Edition) {
    let mut text = map.to_owned();
    for (from, to) in [("= 0 0 183\n", "= 0 0 182\n= 183 182 1\n"), ("! 183 5\n", "! 182 1\n! 184 4\n")] {
        let at = text.find("table itemstatcost").unwrap();
        let at = at + text[at..].find(from).unwrap();
        text.replace_range(at..at + from.len(), to);
    }
    let maps = Arc::new(MapBundle::parse(&text).unwrap());
    let tables = LegacyTables::from_rows(maps, &stat_rows_for(edition), &item_rows(), &[], SIZES).unwrap();
    assert_eq!(tables.check_realm(), Err(TableError::NotTheRealmsTables("the id maps")));
}

#[test]
fn table_rows_are_checked() {
    let (mut stats, mut items) = (stat_rows(), item_rows());
    assert_eq!(LegacyTables::from_rows(bundle(), &stats, &items, &[], SIZES).unwrap().check_realm(), Ok(()));
    for sizes in [TableSizes { set_items: 0, ..SIZES }, TableSizes { unique_items: 0, ..SIZES }, TableSizes { books: 0, ..SIZES }]
    {
        assert!(LegacyTables::from_rows(bundle(), &stats, &items, &[], sizes).unwrap().check_realm().is_err());
    }
    items.push(items[0].clone());
    assert_eq!(LegacyTables::from_rows(bundle(), &stats, &items, &[], SIZES).unwrap_err(), TableError::DuplicateCode(SWORD));
    items.clear();
    assert!(LegacyTables::from_rows(bundle(), &stats, &items, &[], SIZES).unwrap().check_realm().is_err());
    stats[7].save_add = 32;
    assert!(LegacyTables::from_rows(bundle(), &stats, &item_rows(), &[], SIZES).unwrap().check_realm().is_err());
    stats.push(stats[5]);
    assert_eq!(LegacyTables::from_rows(bundle(), &stats, &items, &[], SIZES).unwrap_err(), TableError::DuplicateStat(5));
    stats.pop();
    stats[9].save_bits = 33;
    assert_eq!(LegacyTables::from_rows(bundle(), &stats, &items, &[], SIZES).unwrap_err(), TableError::StatWidth(9));
}

/// The 1.14d loader takes a unique item with a row it does not have, and keeps no row.
#[test]
fn a_unique_item_with_an_unknown_row_has_none() {
    let shown = |row| {
        let mut item = plain(SWORD);
        let f = full_mut(&mut item);
        (f.quality, f.details.row) = (7, Some(row));
        let mut events = Vec::new();
        let shown = convert::to_legacy(&item, &tables(), None, &mut events).unwrap();
        (shown.full().unwrap().details.row, events, convert::to_native(&item, &tables()).map(|_| ()))
    };
    let last = SIZES.unique_items - 1;
    assert_eq!(shown(last), (Some(last), vec![], Ok(())));
    assert_eq!(shown(0xFFF), (Some(0xFFF), vec![], Ok(())));
    assert_eq!(shown(last + 1), (Some(0xFFF), vec![Event::UniqueRowUnknown { row: last + 1 }], Err(Error::NoUniqueRow)));
}

/// A class has three skill tabs; the field could name eight.
#[test]
fn a_skill_tab_that_no_class_has_is_dropped() {
    let t = tables();
    for param in 0..80 {
        let item = with_stats(SWORD, &[Stat { id: 188, param, raw: 1, ..Stat::default() }]);
        let mut events = Vec::new();
        let shown = convert::to_legacy(&item, &t, None, &mut events).unwrap();
        let good = param / 8 < 8 && param % 8 < 3;
        assert_eq!(shown.full().unwrap().lists.as_ref().unwrap().own.len(), usize::from(good), "{param}");
        assert_eq!(events, if good { vec![] } else { vec![Event::ParameterDropped { stat: 188, param, raw: 1 }] });
        assert_eq!(convert::to_native(&item, &t).is_ok(), good, "{param}");
    }
}

/// Monsters the shared map shows as others: an item names the monster, so it is left out or refused.
#[test]
fn a_stand_in_monster_never_gets_into_an_item() {
    let t = tables();
    for monster in [742, 743, 744] {
        let item = with_stats(SWORD, &[Stat { id: 155, param: monster, raw: 1, ..Stat::default() }]);
        let mut events = Vec::new();
        let shown = convert::to_legacy(&item, &t, None, &mut events).unwrap();
        assert_eq!(shown.full().unwrap().lists.as_ref().unwrap().own, []);
        assert_eq!(events, [Event::ParameterDropped { stat: 155, param: monster, raw: 1 }]);
        let mut item = plain(BODY);
        full_mut(&mut item).details.monster = Some(monster);
        assert_eq!(refused(&item), Error::Monster(monster));
    }
}
