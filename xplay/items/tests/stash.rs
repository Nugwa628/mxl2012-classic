// SPDX-License-Identifier: AGPL-3.0-or-later
//! The shared stash: snapshot records to 1.14d frames, the own items, and what the realm's stream still refuses.
//!
//! With the realm's own tables, which are not in the repository:
//! `XPLAY_TABLES=tables.tsv XPLAY_EXCEL=<1.14d excel> XPLAY_NATIVE_EXCEL=<D2R excel> cargo test --test stash -- --ignored`
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;
#[path = "../examples/tsv/mod.rs"]
mod tsv;

use std::collections::HashMap;

use common::*;
use d2_bits::Writer;
use d2_items::d2r_item_codec::{D2rItemData, d2r_from_item};
use d2_items::item_codec::{TablesData, item_from_layout};
use d2_items::layout::item as classic;
use d2_save::layout::d2r_item_lists::Record;
use d2_save::stash::{EXTENDED_STASH_VERSION, GOLD_LIMIT, Stash, sections_any};
use d2_tables::{BaseColumns, DataProfile, SaveTables, StatColumns};
use xplay_core::frames::Frames;
use xplay_core::stash::{PageClosed, Show, StashItem, StashItems, StashView, Where, synthetic_guid};
use xplay_core::translate::{ItemTranslator, Output as Out};
use xplay_items::codec::{self, Body, Compact, Details, Ear, Item, Place, Stat, flag, quality};
use xplay_items::packet::Frame;
use xplay_items::tables::{View, item_flag as f};
use xplay_items::{Items, LegacyTables, Side, convert, maps};

/// The protocol crates' view of one side of the tables.
struct Save<'a>(View<'a>);

impl SaveTables for Save<'_> {
    fn base(&self, code: [u8; 4]) -> Option<BaseColumns> {
        let row = self.0.item(code)?;
        Some(BaseColumns {
            armor: row.is(f::ARMOR),
            weapon: row.is(f::WEAPON),
            gold: row.is(f::GOLD),
            stackable: row.is(f::STACKABLE),
            quest: row.is(f::QUEST_DIFFICULTY),
            quest_diff_check: row.is(f::QUEST_DIFFICULTY),
            charm: row.is(f::CHARM),
            body_part: row.is(f::BODY_PART) && !row.is(f::PLAYER_BODY_PART),
            scroll_or_book: row.is(f::SCROLL | f::BOOK),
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

    fn data_profile(&self) -> DataProfile {
        DataProfile::D2r34Extended
    }
}

/// The record a realm stash keeps for a native item.
fn record(t: &LegacyTables, item: &Item, stack: Option<u8>, socketed: Vec<Record>) -> Record {
    let save = Save(t.view(Side::Native));
    let mut item = item.clone();
    if let Body::Full(full) = &mut item.body {
        full.seed = Some(7);
    }
    let bytes = codec::write_save(&item, t.view(Side::Native)).unwrap();
    let layout = classic::Item::decode(&bytes[2..], &classic::Params { server: true }, &save).unwrap();
    let model = item_from_layout(&layout, &TablesData(&save)).unwrap();
    let data = D2rItemData { stash_stack: stack, ..D2rItemData::default() };
    let item = d2r_from_item(&model, &data, 0, EXTENDED_STASH_VERSION, &save).unwrap();
    Record { item, socketed }
}

fn stored(mut item: Item, x: u32, y: u32, page: u32) -> Item {
    item.mode = 0;
    item.place = Place::Stored { body_loc: 0, x, y, page };
    item
}

fn filler(t: &LegacyTables, code: [u8; 4], at: u32) -> Record {
    let mut item = stored(plain(code), at, 0, 0);
    item.mode = 6;
    record(t, &item, None, Vec::new())
}

fn image(t: &LegacyTables, pages: &[(u32, Vec<Record>)], materials: Vec<Record>) -> Vec<u8> {
    let mut stash = Stash::empty_extended();
    for (page, (gold, items)) in stash.pages.iter_mut().zip(pages) {
        page.gold = *gold;
        page.items.clone_from(items);
    }
    stash.materials.items = materials;
    stash.encode_native(&Save(t.view(Side::Native))).unwrap()
}

/// A shown 1.14d item frame taken apart by hand: [`Frame::parse`] refuses the synthetic ids.
struct Sent {
    opcode: u8,
    action: u8,
    guid: u32,
    owner: Option<(u8, u32)>,
    item: Item,
}

fn sent(t: &LegacyTables, frame: &[u8]) -> Sent {
    let int = |at: usize| u32::from_le_bytes(frame[at..at + 4].try_into().unwrap());
    assert_eq!(usize::from(frame[2]), frame.len());
    let (owner, start) = if frame[0] == 0x9D { (Some((frame[8], int(9))), 13) } else { (None, 8) };
    let item = codec::read_wire(&frame[start..], t.view(Side::Legacy)).unwrap();
    Sent { opcode: frame[0], action: frame[1], guid: int(4), owner, item }
}

fn shown(t: &LegacyTables, items: &mut Items, item: &StashItem, guid: u32, how: Show) -> Vec<Sent> {
    let mut out = Frames::new(252);
    assert!(items.show(item, guid, how, &mut out));
    out.iter().map(|frame| sent(t, frame)).collect()
}

fn page(view: &StashView, at: usize) -> &[StashItem] {
    &view.pages[at].as_ref().unwrap().items
}

fn expected(t: &LegacyTables, native: &Item, name: Option<u16>) -> Item {
    let mut events = Vec::new();
    convert::to_legacy(native, t, name, &mut events).unwrap()
}

/// What the frame must hold of the item, whatever the stash did with its place.
fn same_item(sent: &Item, wanted: &Item) {
    let mut sent = sent.clone();
    (sent.place, sent.mode, sent.pad) = (wanted.place, wanted.mode, wanted.pad);
    assert_eq!(&sent, wanted);
}

fn quality_item(code: [u8; 4], quality: u32, details: Details) -> Item {
    let mut item = plain(code);
    let full = full_mut(&mut item);
    (full.quality, full.details) = (quality, details);
    full.lists.as_mut().unwrap().own = vec![Stat { id: 39, raw: 5, ..Stat::default() }];
    item
}

#[test]
fn every_kind_of_item_comes_out_as_the_translator_shows_it() {
    let t = tables();
    let set = quality_item(RING, quality::SET, Details { row: Some(12), ..Details::default() });
    let unique = quality_item(ARMOR, quality::UNIQUE, Details { row: Some(30), ..Details::default() });
    let mut named = plain(SWORD);
    named.flags |= flag::NAMED;
    full_mut(&mut named).name = Some(b"Someone".to_vec());
    let ear = Item {
        flags: flag::IDENTIFIED | flag::COMPACT | flag::EAR,
        version: 101,
        mode: 0,
        place: Place::Stored { body_loc: 0, x: 0, y: 0, page: 1 },
        body: Body::Compact(Compact {
            code: codec::EAR_CODE,
            ear: Some(Ear { class: 3, level: 77, name: b"Victim".to_vec() }),
            ..Compact::default()
        }),
        pad: 0,
    };
    let mut book = plain(BOOK);
    full_mut(&mut book).details.book = Some(1);
    let cases = [plain(SWORD), set, unique, named, ear, book];
    let records: Vec<_> =
        (0..).zip(&cases).map(|(x, c)| record(&t, &stored(c.clone(), x, 4, 0), None, Vec::new())).collect();
    let mut items = Items::new(t.clone());
    let view = items.read(&image(&t, &[(100_000, records)], Vec::new())).unwrap();
    assert_eq!(view.pages[0].as_ref().unwrap().gold, 100_000);
    assert_eq!(page(&view, 0).len(), cases.len());
    for ((x, case), item) in (0..).zip(&cases).zip(page(&view, 0)) {
        let row = t.view(Side::Native).item(case.code()).unwrap();
        assert_eq!((item.x, item.y, item.size), (x, 4, row.size));
        let guid = synthetic_guid(0, item.x, item.y);
        for (how, action, mode, place) in [
            (Show::Page, 4, 0, Place::Stored { body_loc: 0, x: x.into(), y: 4, page: 6 }),
            (Show::Hand, 0x12, 4, Place::Stored { body_loc: 0, x: 0, y: 0, page: 0 }),
        ] {
            let frames = shown(&t, &mut items, item, guid, how);
            let [one] = &frames[..] else { panic!("one frame") };
            assert_eq!((one.opcode, one.action, one.guid, one.owner), (0x9C, action, guid, None));
            assert_eq!((one.item.mode, one.item.place), (mode, place));
            same_item(&one.item, &expected(&t, case, None));
        }
    }
    let mut out = Frames::new(252);
    assert!(items.show(&page(&view, 0)[0], 0xFF01_0203, Show::Remove, &mut out));
    assert_eq!(out.iter().collect::<Vec<_>>(), [&[0x0A, 4, 3, 2, 1, 0xFF][..]]);
    assert!(items.skipped().is_empty());
}

#[test]
fn sockets_follow_their_item_and_a_runeword_has_its_name() {
    let t = tables();
    let word = runeword(SWORD, 2);
    let mut holed = plain(ARMOR);
    holed.flags |= flag::SOCKETED;
    let full = full_mut(&mut holed);
    (full.n_socketed, full.sockets) = (1, Some(2));
    let records = vec![
        record(&t, &stored(word, 0, 0, 0), None, vec![filler(&t, rune(1), 0), filler(&t, rune(2), 1)]),
        record(&t, &stored(holed, 9, 9, 0), None, vec![filler(&t, rune(3), 0)]),
    ];
    let mut items = Items::new(t.clone());
    let view = items.read(&image(&t, &[(0, Vec::new()), (0, records)], Vec::new())).unwrap();
    assert!(page(&view, 0).is_empty());
    for (item, codes) in page(&view, 1).iter().zip([vec![rune(1), rune(2)], vec![rune(3)]]) {
        let guid = synthetic_guid(1, item.x, item.y);
        let frames = shown(&t, &mut items, item, guid, Show::Page);
        let (parent, fillers) = frames.split_first().unwrap();
        assert_eq!(fillers.len(), codes.len());
        for ((at, filler), code) in (0..).zip(fillers).zip(codes) {
            assert_eq!((filler.opcode, filler.action, filler.owner), (0x9D, 0x13, Some((4, guid))));
            assert_eq!((filler.guid, filler.item.code()), (guid | (at + 1) << 4, code));
        }
        assert_eq!(parent.guid, guid);
    }
    let name = |items: &mut Items| {
        let item = &page(&view, 1)[0];
        shown(&t, items, item, synthetic_guid(1, 0, 0), Show::Page)[0].item.full().unwrap().runeword
    };
    assert_eq!(name(&mut items), Some(102));
}

#[test]
fn an_item_without_a_1_14d_form_is_a_stand_in_that_keeps_its_record() {
    let t = tables();
    // A set row that 1.14d lacks, with a filled socket.
    let mut lost = quality_item(SWORD, quality::SET, Details { row: Some(400), ..Details::default() });
    lost.flags |= flag::SOCKETED;
    let full = full_mut(&mut lost);
    (full.n_socketed, full.sockets) = (1, Some(1));
    let kept = record(&t, &stored(lost, 2, 3, 0), None, vec![filler(&t, rune(1), 0)]);
    let mut items = Items::new(t.clone());
    let view = items.read(&image(&t, &[(0, vec![kept.clone()])], Vec::new())).unwrap();
    let item = &page(&view, 0)[0];
    let mut raw = Writer::default();
    kept.write(&mut raw, &Save(t.view(Side::Native))).unwrap();
    assert_eq!(item.raw, raw.finish());
    for how in [Show::Page, Show::Hand] {
        let frames = shown(&t, &mut items, item, synthetic_guid(0, 2, 3), how);
        let [one] = &frames[..] else { panic!("a stand-in has no fillers") };
        assert!(one.item.flags & flag::SHORT != 0);
        assert_eq!(one.item.code(), SWORD);
    }
    assert!(!items.skipped().is_empty());
}

#[test]
fn a_bad_page_is_closed_alone() {
    let t = tables();
    let sword = |x| record(&t, &stored(plain(SWORD), x, 0, 0), None, Vec::new());
    let pages: Vec<_> = (0..5).map(|n| (n * 10, vec![sword(n)])).collect();
    let good = image(&t, &pages, vec![record(&t, &stored(plain(rune(1)), 0, 0, 0), Some(99), Vec::new())]);
    let items = Items::new(t.clone());
    let view = items.read(&good).unwrap();
    assert!(view.pages.iter().all(Result::is_ok));
    assert_eq!(view.materials.as_ref().unwrap()[0].count, 99);

    let (parts, _) = sections_any(&good).unwrap();
    let mut broken = parts.map(<[u8]>::to_vec);
    // All ones in place of an item's code and fields.
    broken[2][68 + 6..].fill(0xFF);
    let view = items.read(&broken.concat()).unwrap();
    assert_eq!(view.pages[2], Err(PageClosed { gold: Some(20) }));
    for at in [0, 1, 3, 4] {
        assert_eq!(page(&view, at).len(), 1);
    }
    assert!(view.materials.is_ok());

    let mut rich = pages.clone();
    rich[3].0 = GOLD_LIMIT;
    let (parts, _) = sections_any(&image(&t, &rich, Vec::new())).map(|(p, e)| (p.map(<[u8]>::to_vec), e)).unwrap();
    let mut parts = parts.to_vec();
    // The stash writer refuses such gold, so it goes into the header by hand.
    parts[4][12..16].copy_from_slice(&(GOLD_LIMIT + 1).to_le_bytes());
    let view = items.read(&parts.concat()).unwrap();
    assert_eq!(view.pages[4], Err(PageClosed { gold: Some(GOLD_LIMIT + 1) }));
    assert_eq!(view.pages[3].as_ref().unwrap().gold, GOLD_LIMIT);

    let over = record(&t, &stored(plain(rune(1)), 0, 0, 0), Some(100), Vec::new());
    assert!(items.read(&image(&t, &pages, vec![over])).unwrap().materials.is_err());
    assert!(items.read(&[1, 2, 3]).is_err());
}

#[test]
fn materials_have_the_servers_class_and_the_engines_number() {
    let t = tables();
    let records = [(rune(2), Some(5)), (SWORD, Some(0))]
        .map(|(code, n)| record(&t, &stored(plain(code), 0, 0, 0), n, Vec::new()));
    let view = Items::new(t.clone()).read(&image(&t, &[], records.to_vec())).unwrap();
    let class = |code| t.view(Side::Legacy).item(code).unwrap().class_id;
    let made: Vec<_> = view.materials.unwrap().iter().map(|m| (m.class, m.number, m.count)).collect();
    assert_eq!(made, [(class(rune(2)), Some(class(rune(2))), 5), (class(SWORD), None, 1)]);
}

#[test]
fn stacks_are_gems_runes_and_the_listed_codes() {
    let items = Items::new(tables());
    assert!(items.stacks(rune(1)));
    assert!(items.stacks([b'0', b'o', 0xB5, b' ']));
    for code in [SWORD, ARMOR, QUEST, rune(OPEN_RUNE), *b"none"] {
        assert!(!items.stacks(code), "{code:?}");
    }
}

#[test]
fn all_323_median_stackables_round_trip_between_d2r_stash_and_xplay_including_caret_codes() {
    use d2_save::stash::{MATERIAL_LIMIT, item_code, stack_count};
    use xplay_items::ItemRow;

    const GEMS: [&str; 60] = [
        "gcv", "gfv", "gsv", "gzv", "gpv", "gcy", "gfy", "gsy", "gly", "gpy", "gcb", "gfb", "gsb", "glb", "gpb",
        "gcg", "gfg", "gsg", "glg", "gpg", "gcr", "gfr", "gsr", "glr", "gpr", "gcw", "gfw", "gsw", "glw", "gpw",
        "skc", "skf", "sku", "skl", "skz", "yo1", "yo2", "yo3", "yo4", "yo5", "g$a", "g$b", "g$c", "g$d", "g$e",
        "9$a", "9$b", "9$c", "9$d", "9$e", "7$a", "7$b", "7$c", "7$d", "7$e", "5$a", "5$b", "5$c", "5$d", "5$e",
    ];
    const RUNES: [&str; 56] = [
        "r01", "r02", "r03", "r04", "r05", "r06", "r07", "r08", "r09", "r10", "r11", "r12", "r13", "r14", "r15",
        "r16", "r17", "r18", "r19", "r20", "r21", "r22", "r23", "r24", "r25", "r26", "r27", "r28", "r29", "r30",
        "r31", "r32", "r33", "r34", "r35", "r36", "r37", "r38", "r39", "r40", "r41", "r42", "r43", "r44", "r45",
        "r46", "r47", "r48", "r49", "r50", "r51", "r52", "r53", "r54", "r55", "r56",
    ];
    const OTHERS: [&str; 207] = [
        "rvs", "rvl", "eo7", "eo8", "eo9", "ey1", "ey2", "ey3", "ey4", "ey5", "ey6", "ey7", "ey8", "ey9", "et1",
        "0g7", "0g8", "0g0", "0g1", "0g2", "0g3", "0g4", "0g5", "0g6", "vic", "mec", "2x5", "2x6", "2x7", "2x8",
        "2x9", "qus", "qut", "qux", "quy", "A0+", "B0+", "C0+", "D0+", "E0+", "F0+", "G0+", "H0+", "I0+", "J0+",
        "K0+", "L0+", "M0+", "N0+", "O0+", "P0+", "Q0+", "R0+", "S0+", "T0+", "&01", "&02", "&03", "&04", "&45",
        "&11", "&17", "&18", "&19", "&20", "&05", "&06", "&07", "&08", "&09", "&10", "&12", "&13", "&14", "&15",
        "&16", "&41", "&42", "&43", "&44", "&21", "&22", "&23", "&24", "&25", "&26", "&27", "&28", "&29", "&30",
        "&46", "&47", "&48", "&49", "&50", "&51", "&52", "&53", "&54", "&55", "&31", "&32", "&33", "&34", "&35",
        "&36", "&37", "&38", "&39", "&40", "&56", "&57", "&58", "&59", "&60", "&61", "&62", "&63", "&64", "&65",
        "zkw", "zku", "zkq", "zkx", "zky", "zkr", "zka", "zkb", "zkc", "zkd", "zke", "zkf", "qul", "quz", "&66",
        "&67", "&68", "&69", "&70", "&71", "&72", "&73", "&74", "&75", "&76", "&77", "&78", "&79", "&80", "&81",
        "&82", "&83", "&84", "&85", "&a1", "&a2", "&a3", "&a4", "&a5", "qum", "l@l", "m@m", "o@o", "p@p", "q@q",
        "u@v", "b@b", "^01", "^02", "^03", "^04", "^05", "^06", "^07", "^08", "^09", "^10", "^11", "^12", "^13",
        "^14", "zog", "zoh", "c@c", "toa", "!@B", "6o^", "2o^", "4o^", "5o^", "1o^", "7o^", "8o^", "0o^", "3o^",
        "9o^", "dog", "&86", "&87", "&88", "&89", "&90", "&91", "&92", "&93", "&94", "&95",
    ];
    let four = |s: &str| -> [u8; 4] {
        let b = s.as_bytes();
        [b[0], b[1], b[2], b' ']
    };

    // Build synthetic LegacyTables with all 323 Median stackables (gems=20, runes=74, toa=non-compact, 24 ^<->0xB5).
    let mut rows = vec![
        ItemRow { class_id: 0, code: SWORD, component: 5, flags: f::WEAPON | f::HAS_INVENTORY, types: vec![TYPE_SWORD, TYPE_WEAPON], size: (1, 3) },
        ItemRow { class_id: 1, code: QUEST, component: 5, flags: f::QUEST_DIFFICULTY | f::COMPACT, types: vec![39], size: (1, 1) },
    ];
    let mut all_native = Vec::with_capacity(323);
    for (s, flags, types, size) in GEMS
        .into_iter()
        .map(|s| (s, f::COMPACT, vec![20u16], (1u8, 1u8)))
        .chain(RUNES.into_iter().map(|s| (s, f::COMPACT, vec![74u16], (1u8, 1u8))))
        .chain(OTHERS.into_iter().map(|s| {
            let flags = if s == "toa" { 0 } else { f::COMPACT };
            let size = if s.ends_with("0+") { (1u8, 2u8) } else { (1u8, 1u8) };
            (s, flags, vec![9u16], size)
        }))
    {
        let native = four(s);
        let legacy = maps::code_to_legacy(native);
        assert_eq!(maps::code_to_native(legacy), native, "{s}");
        let class_id = rows.len() as u16;
        rows.push(ItemRow { class_id, code: legacy, component: 5, flags, types, size });
        all_native.push((native, legacy, class_id));
    }
    assert_eq!(all_native.len(), 323);
    assert_eq!(all_native.iter().filter(|(n, l, _)| n != l).count(), 24);

    let t = LegacyTables::from_rows(bundle(), &stat_rows(), &rows, &rune_rows(), SIZES).unwrap();
    let mut items = Items::new(t.clone());
    assert!(!items.stacks(SWORD) && !items.stacks(QUEST));

    // Encode all 323 codes into D2R native Stash (TAB_KIND_ADVANCED) with counts 1..=99, then read in Classic xplay.
    let mut materials = Vec::with_capacity(323);
    for (i, &(native, legacy, class_id)) in all_native.iter().enumerate() {
        assert!(items.stacks(legacy), "legacy code {legacy:?} must stack");
        let row = t.view(Side::Native).item(native).unwrap();
        assert_eq!(row.class_id, class_id);
        let count = ((i % usize::from(MATERIAL_LIMIT)) + 1) as u8;
        let item = base_item(native, row);
        materials.push(record(&t, &item, Some(count), Vec::new()));
    }
    let bytes = image(&t, &[], materials);
    let view = items.read(&bytes).unwrap();
    let read_materials = view.materials.as_ref().unwrap();
    assert_eq!(read_materials.len(), 323);
    for (i, (mat, &(native, _, class_id))) in read_materials.iter().zip(&all_native).enumerate() {
        let want_count = ((i % usize::from(MATERIAL_LIMIT)) + 1) as u8;
        assert_eq!((mat.class, mat.number, mat.count), (class_id, Some(class_id), want_count), "{native:?}");
    }

    // Round-trip back through D2R Stash::parse_native to verify zero loss or code corruption.
    let parsed_d2r = Stash::parse_native(&bytes, &Save(t.view(Side::Native))).unwrap();
    assert_eq!(parsed_d2r.materials.items.len(), 323);
    for (i, (rec, &(native, _, _))) in parsed_d2r.materials.items.iter().zip(&all_native).enumerate() {
        let want_count = ((i % usize::from(MATERIAL_LIMIT)) + 1) as u8;
        assert_eq!(item_code(&rec.item).unwrap(), native);
        assert_eq!(stack_count(&rec.item).unwrap(), Some(want_count));
    }

    // All 24 ^ <-> 0xB5 codes also show cleanly on a regular shared tab as 1.14d frames with 0xB5 code.
    let caret_only: Vec<_> = all_native.iter().copied().filter(|(n, l, _)| n != l).collect();
    assert_eq!(caret_only.len(), 24);
    let regular_records: Vec<_> = caret_only
        .iter()
        .enumerate()
        .map(|(i, &(native, _, _))| {
            let row = t.view(Side::Native).item(native).unwrap();
            let mut item = base_item(native, row);
            item.place = Place::Stored { body_loc: 0, x: (i % 10) as u32, y: (i / 10) as u32, page: 0 };
            record(&t, &item, None, Vec::new())
        })
        .collect();
    let reg_view = items.read(&image(&t, &[(0, regular_records)], Vec::new())).unwrap();
    assert_eq!(page(&reg_view, 0).len(), 24);
    for (stash_item, &(_, legacy, _)) in page(&reg_view, 0).iter().zip(&caret_only) {
        let guid = synthetic_guid(0, stash_item.x, stash_item.y);
        let frames = shown(&t, &mut items, stash_item, guid, Show::Page);
        assert_eq!(frames.len(), 1);
        assert_eq!(frames[0].item.code(), legacy);
    }
    assert!(items.skipped().is_empty(), "{:?}", items.skipped());
}

fn message(items: &mut Items, packet: &[u8]) -> Result<usize, ()> {
    let mut out = Out::default();
    items.item_message(packet, &mut out).map_err(drop)?;
    Ok(out.to_engine.len())
}

fn owned(t: &LegacyTables, action: u8, guid: u32, owner: (u8, u32), item: &Item) -> Vec<u8> {
    let bits = codec::write_wire(item, t.view(Side::Native)).unwrap();
    Frame { opcode: 0x9D, action, component: 5, guid, owner: Some(owner), bits: &bits }.encode().unwrap()
}

#[test]
fn own_items_are_where_their_last_message_put_them() {
    let t = tables();
    let mut items = Items::new(t.clone());
    let at = |page| stored(plain(SWORD), 3, 2, page);
    for (guid, page) in [(1, 1), (2, 5), (3, 4), (4, 1)] {
        message(&mut items, &world(guid, &at(page), &t)).unwrap();
    }
    let mut hand = at(0);
    hand.mode = 4;
    message(&mut items, &owned(&t, 5, 4, (0, 9), &hand)).unwrap();
    // A mercenary's item, and a shop's.
    message(&mut items, &owned(&t, 6, 5, (1, 9), &at(0))).unwrap();
    let mut shop = world(6, &at(1), &t);
    shop[1] = 0x0B;
    message(&mut items, &shop).unwrap();

    let own = |items: &Items| items.own().iter().map(|o| (o.guid, o.at)).collect::<Vec<_>>();
    let bag = Where::Bag { x: 3, y: 2 };
    let personal = Where::Personal { x: 3, y: 2 };
    assert_eq!(own(&items), [(1, bag), (2, personal), (3, Where::Other), (4, Where::Cursor)]);
    let row = t.view(Side::Legacy).item(SWORD).unwrap();
    let first = items.own()[0];
    assert_eq!((first.class, first.code, first.size), (row.class_id, SWORD, (1, 3)));

    let mut gone = hand.clone();
    gone.flags |= flag::REMOVED;
    message(&mut items, &owned(&t, 5, 4, (0, 9), &gone)).unwrap();
    items.item_removed(2);
    assert_eq!(own(&items), [(1, bag), (3, Where::Other)]);
    items.reset();
    assert!(items.own().is_empty());
}

#[test]
fn the_realm_stream_still_refuses_the_shared_page_and_synthetic_ids() {
    let t = tables();
    let mut items = Items::new(t.clone());
    assert_eq!(message(&mut items, &world(1, &stored(plain(SWORD), 0, 0, 6), &t)), Ok(0));
    let good = world(1, &stored(plain(SWORD), 0, 0, 1), &t);
    for guid in [0xFF00_0000_u32, synthetic_guid(4, 9, 9), u32::MAX] {
        let mut packet = good.clone();
        packet[4..8].copy_from_slice(&guid.to_le_bytes());
        assert!(Frame::parse(&packet).is_err());
        assert!(message(&mut items, &packet).is_err(), "{guid:#x}");
    }
    let socket = owned(&t, 0x13, 2, (4, synthetic_guid(0, 0, 0)), &stored(plain(rune(1)), 0, 0, 0));
    assert!(message(&mut items, &socket).is_err());
    assert_eq!(message(&mut items, &good), Ok(1));
}

/// Every base of the real tables, with its real cells: record, native packet, 1.14d frame.
#[test]
#[ignore = "needs XPLAY_TABLES, XPLAY_EXCEL and XPLAY_NATIVE_EXCEL"]
fn every_real_base_is_shown_and_both_sides_number_items_alike() {
    let var = |name: &str| std::env::var(name).unwrap_or_else(|_| panic!("{name} is not set"));
    // (code, width, height) of the three item tables in the order the loaders join them.
    let excel = |dir: String| {
        let mut rows = Vec::new();
        for file in ["weapons.txt", "armor.txt", "misc.txt"] {
            // Latin-1 files, so read as bytes.
            let bytes = std::fs::read(format!("{dir}/{file}")).unwrap();
            let lines: Vec<_> = bytes.split(|&b| b == b'\n').collect();
            let fields = |line: &[u8]| {
                line.strip_suffix(b"\r").unwrap_or(line).split(|&b| b == b'\t').map(<[u8]>::to_vec).collect::<Vec<_>>()
            };
            let head = fields(lines[0]);
            let col = |name: &str| head.iter().position(|h| h.eq_ignore_ascii_case(name.as_bytes())).unwrap();
            let (code, width, height) = (col("code"), col("invwidth"), col("invheight"));
            for line in &lines[1..] {
                let row = fields(line);
                if line.is_empty() || row[0] == b"Expansion" {
                    continue;
                }
                let mut four = *b"    ";
                four[..row[code].len()].copy_from_slice(&row[code]);
                let size = |at: usize| std::str::from_utf8(&row[at]).unwrap().parse::<u8>().unwrap();
                rows.push((four, size(width), size(height)));
            }
        }
        rows
    };
    let mut rows = tsv::read(&var("XPLAY_TABLES")).unwrap();
    let legacy = excel(var("XPLAY_EXCEL"));
    let sizes: HashMap<_, _> = legacy.iter().map(|r| (r.0, (r.1, r.2))).collect();
    for row in &mut rows.items {
        row.size = sizes[&row.code];
    }
    let t = rows.load().unwrap();

    let native = excel(var("XPLAY_NATIVE_EXCEL"));
    assert_eq!(native.len(), rows.items.len());
    for (class, &(code, width, height)) in native.iter().enumerate() {
        let row = t.view(Side::Native).item(code).unwrap_or_else(|| panic!("no row for {code:?}"));
        assert_eq!(usize::from(row.class_id), class, "{code:?}");
        assert_eq!(row.size, (width, height), "{code:?}");
    }

    let mut items = Items::new(t.clone());
    let (mut whole, mut stacked, mut flat) = (0, 0, 0);
    for row in &rows.items {
        if row.size == (0, 0) {
            flat += 1;
            continue;
        }
        let native = base_item(maps::code_to_native(row.code), row);
        let kept = record(&t, &native, None, Vec::new());
        let view = items.read(&image(&t, &[(0, vec![kept])], vec![record(&t, &native, Some(99), Vec::new())])).unwrap();
        let item = &page(&view, 0)[0];
        assert_eq!(item.size, row.size);
        let frames = shown(&t, &mut items, item, synthetic_guid(0, 0, 0), Show::Page);
        same_item(&frames[0].item, &expected(&t, &native, None));
        whole += 1;
        let [material] = &view.materials.as_ref().unwrap()[..] else { panic!("one stack") };
        assert_eq!((material.class, material.count), (row.class_id, 99));
        stacked += usize::from(material.number.is_some());
    }
    assert!(items.skipped().is_empty(), "{:?}", items.skipped());
    println!("{whole} bases shown, {stacked} of them stack, {flat} fit no grid");
}

fn base_item(code: [u8; 4], row: &xplay_items::ItemRow) -> Item {
    let (armor, wears) = (row.is(f::ARMOR), row.is(f::ARMOR | f::WEAPON));
    let place = Place::Stored { body_loc: 0, x: 0, y: 0, page: 0 };
    if row.is(f::COMPACT) {
        let compact = Compact {
            code,
            gold: row.is(f::GOLD).then(Default::default),
            quest_difficulty: row.is(f::QUEST_DIFFICULTY).then_some(1),
            ..Compact::default()
        };
        let flags = flag::IDENTIFIED | flag::COMPACT;
        return Item { flags, version: 101, mode: 0, place, body: Body::Compact(compact), pad: 0 };
    }
    let full = codec::Full {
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
        lists: Some(codec::Lists::default()),
        ..codec::Full::default()
    };
    Item { flags: flag::IDENTIFIED, version: 101, mode: 0, place, body: Body::Full(Box::new(full)), pad: 0 }
}
