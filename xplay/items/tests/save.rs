// SPDX-License-Identifier: AGPL-3.0-or-later
//! Item trees in the save form.
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use common::*;
use proptest::prelude::*;
use xplay_items::codec::{Form, Item, flag, read_save, write_save};
use xplay_items::save::{MOST_RECORDS, read, to_legacy, to_native};
use xplay_items::{Error, Event, Side};

fn saved(item: &Item, side: Side) -> Vec<u8> {
    let mut item = item.clone();
    if let Some(f) = item.full().is_some().then(|| full_mut(&mut item)) {
        f.seed = Some(7);
    }
    write_save(&item, tables().view(side)).unwrap()
}

fn tree(side: Side, parent: &Item, runes: &[u8]) -> Vec<u8> {
    let mut out = saved(parent, side);
    runes.iter().for_each(|r| out.extend(saved(&plain(rune(*r)), side)));
    out
}

#[test]
fn a_runeword_gets_its_name_from_its_runes() {
    let t = tables();
    let native = tree(Side::Native, &runeword(SWORD, 2), &[1, 2]);
    let (legacy, events) = to_legacy(&native, &t).unwrap();
    assert_eq!(events, []);
    let first = read_save(&legacy, &mut 0, t.view(Side::Legacy)).unwrap();
    assert_eq!(first.full().unwrap().runeword, Some(102));
    let (_, events) = to_legacy(&tree(Side::Native, &runeword(SWORD, 2), &[3, 3]), &t).unwrap();
    assert_eq!(events, [Event::RunewordUnresolved]);
}

#[test]
fn a_legacy_runeword_comes_back_as_it_was() {
    let t = tables();
    let mut item = runeword(ARMOR, 6);
    full_mut(&mut item).runeword = Some(106);
    let legacy = tree(Side::Legacy, &item, &[1, 2, 3, 4, 5, 6]);
    assert_eq!(to_legacy(&to_native(&legacy, &t).unwrap(), &t).unwrap(), (legacy, vec![]));
}

#[test]
fn records_must_be_complete_and_alone() {
    let t = tables();
    let good = tree(Side::Legacy, &runeword(SWORD, 2), &[1, 2]);
    assert!(to_native(&good, &t).is_ok());
    let missing = tree(Side::Legacy, &runeword(SWORD, 2), &[1]);
    assert_eq!(to_native(&missing, &t), Err(Error::NoSaveMarker { at: missing.len() }));
    assert_eq!(to_native(&[&good[..], &[0]].concat(), &t), Err(Error::Trailing { bits: 8 }));
    for end in 0..good.len() {
        assert!(to_native(&good[..end], &t).is_err(), "{end}");
    }
    assert_eq!(to_native(b"XX", &t), Err(Error::NoSaveMarker { at: 0 }));
}

#[test]
fn a_short_form_has_no_place_in_a_save() {
    let t = tables();
    let mut bytes = saved(&plain(SWORD), Side::Legacy);
    bytes[2 + 3] |= (flag::SHORT >> 24) as u8;
    assert_eq!(to_native(&bytes, &t), Err(Error::ShortFormInSave));
}

#[test]
fn endless_sockets_end() {
    let t = tables();
    let one = saved(&runeword(SWORD, 6), Side::Legacy);
    assert_eq!(to_native(&one.repeat(MOST_RECORDS + 10), &t), Err(Error::TooManyRecords));
}

proptest! {
    #![proptest_config(ProptestConfig { cases: 1500, failure_persistence: None, ..ProptestConfig::default() })]

    #[test]
    fn trees_go_to_the_realm_and_back(bytes in prop::collection::vec(any::<u8>(), 0..4000)) {
        let t = tables();
        let mut c = Choices(&bytes);
        let mut legacy = Vec::new();
        let mut parent = item(&mut c, Side::Legacy, Form::Save, &t);
        let mut n = 0;
        if parent.full().is_some() {
            // A legacy text number that the runes do not explain would not come back.
            parent.flags &= !flag::RUNEWORD;
            n = c.below(7);
            let f = full_mut(&mut parent);
            f.runeword = None;
            f.lists.as_mut().unwrap().runeword = None;
            f.n_socketed = n as u32;
        }
        legacy.extend(write_save(&parent, t.view(Side::Legacy)).unwrap());
        for _ in 0..n {
            let mut one = item(&mut c, Side::Legacy, Form::Save, &t);
            if one.full().is_some() {
                one.flags &= !flag::RUNEWORD;
                let f = full_mut(&mut one);
                f.runeword = None;
                f.lists.as_mut().unwrap().runeword = None;
            }
            legacy.extend(write_save(&one, t.view(Side::Legacy)).unwrap());
        }
        let native = to_native(&legacy, &t).unwrap();
        let mut at = 0;
        let records = read(&native, &mut at, t.view(Side::Native)).unwrap();
        prop_assert_eq!((records.len(), at), (n + 1, native.len()));
        prop_assert!(records[1..].iter().all(|r| r.parent == Some(0)));
        prop_assert_eq!(to_legacy(&native, &t).unwrap(), (legacy, vec![]));
    }

    #[test]
    fn any_bytes(bytes in prop::collection::vec(any::<u8>(), 0..400)) {
        let t = tables();
        let bytes = [b"JM", &bytes[..]].concat();
        let _ = to_native(&bytes, &t);
        let _ = to_legacy(&bytes, &t);
    }
}
