// SPDX-License-Identifier: AGPL-3.0-or-later
//! The item messages of a connection: order, runeword names, shadows, limits, bad input.
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use common::*;
use proptest::prelude::*;
use xplay_items::codec::{Body, Form, Item, Place, flag, read_wire, write_wire};
use xplay_items::convert::BLANK_NAME;
use xplay_items::packet::{Frame, LONGEST};
use xplay_items::stream::{MOST_HELD, MOST_SHADOWS};
use xplay_items::{Error, Event, Output, Side, Translator};

const FOREIGN: [u8; 3] = [0x8F, 1, 2];

struct Run {
    t: Translator,
    out: Vec<Output>,
}

impl Run {
    fn new() -> Self {
        Self { t: Translator::new(tables()), out: Vec::new() }
    }

    fn push(&mut self, packet: &[u8]) -> &mut Self {
        self.t.push(packet, &mut self.out);
        self
    }

    fn take(&mut self) -> Vec<Output> {
        std::mem::take(&mut self.out)
    }
}

fn guids(out: &[Output]) -> Vec<u32> {
    out.iter()
        .map(|o| match o {
            Output::Item { guid, .. } | Output::Refused { guid: Some(guid), .. } => *guid,
            _ => 0,
        })
        .collect()
}

fn legacy(output: &Output) -> Item {
    let (Output::Item { packet, .. } | Output::Refused { stand_in: Some(packet), .. }) = output else { panic!("{output:?}") };
    let frame = Frame::parse(packet).unwrap();
    assert_eq!(usize::from(packet[2]), packet.len());
    assert!(packet.len() <= LONGEST);
    read_wire(frame.bits, tables().view(Side::Legacy)).unwrap()
}

fn text(output: &Output) -> u32 {
    legacy(output).full().unwrap().runeword.unwrap()
}

fn blank(output: &Output) -> bool {
    let Output::Item { events, .. } = output else { panic!() };
    text(output) == u32::from(BLANK_NAME) && events.contains(&Event::RunewordUnresolved)
}

fn word(guid: u32, code: [u8; 4], runes: u32) -> Vec<u8> {
    world(guid, &runeword(code, runes), &tables())
}

fn rune_in(guid: u32, parent: u32, n: u8) -> Vec<u8> {
    child(guid, parent, &plain(rune(n)), &tables())
}

#[test]
fn a_runeword_waits_for_its_runes_and_leaves_first() {
    let mut run = Run::new();
    assert_eq!(run.push(&word(1, SWORD, 2)).push(&rune_in(2, 1, 1)).take(), []);
    assert_eq!(run.t.held(), 2);
    let out = run.push(&rune_in(3, 1, 2)).take();
    assert_eq!((guids(&out), text(&out[0]), run.t.held()), (vec![1, 2, 3], 102, 0));
}

/// Same runes, other base or order: excluded types, table order, incomplete rows and rune order all count.
#[test]
fn the_name_follows_the_engines_rule() {
    let name = |code, runes: &[u8]| {
        let mut run = Run::new();
        run.push(&word(1, code, runes.len() as u32));
        for (at, n) in runes.iter().enumerate() {
            run.push(&rune_in(10 + at as u32, 1, *n));
        }
        let out = run.take();
        assert_eq!(out.len(), runes.len() + 1);
        (!blank(&out[0])).then(|| text(&out[0]))
    };
    assert_eq!(name(*b"axe ", &[1, 2]), Some(101));
    assert_eq!(name(SWORD, &[1, 2]), Some(102));
    assert_eq!(name(ARMOR, &[1, 2]), Some(104));
    assert_eq!(name(SWORD, &[2, 1]), Some(105));
    assert_eq!(name(ARMOR, &[1, 2, 3, 4, 5, 6]), Some(106));
    assert_eq!(name(ARMOR, &[2, 1]), None);
    assert_eq!(name(SWORD, &[1, 3]), None);
    // The row has no text.
    assert_eq!(name(SWORD, &[7]), None);
}

#[test]
fn a_magic_base_or_an_empty_socket_makes_no_runeword() {
    let with = |change: fn(&mut Item)| {
        let mut item = runeword(SWORD, 1);
        change(&mut item);
        let mut run = Run::new();
        let out = run.push(&world(1, &item, &tables())).push(&rune_in(2, 1, 8)).take();
        blank(&out[0])
    };
    assert!(!with(|_| {}));
    assert!(with(|i| full_mut(i).sockets = Some(2)));
    // The server wants to know that all sockets are full.
    assert!(with(|i| {
        i.flags &= !flag::SOCKETED;
        full_mut(i).sockets = None;
    }));
    assert!(with(|i| {
        let f = full_mut(i);
        f.quality = 7;
        f.details.row = Some(3);
    }));
}

#[test]
fn anything_else_in_between_releases_what_is_held_in_order() {
    let mut run = Run::new();
    let out = run.push(&word(1, SWORD, 2)).push(&rune_in(2, 1, 1)).push(&FOREIGN).take();
    assert_eq!(guids(&out), [1, 2, 0]);
    assert!(blank(&out[0]));
    assert_eq!(out[2], Output::Foreign);

    // Another item, the rune of another parent, the same rune twice, and a second parent.
    let other = world(9, &plain(RING), &tables());
    for (packet, guid) in [(&other, 9), (&rune_in(4, 7, 2), 4), (&rune_in(2, 1, 1), 2)] {
        let mut run = Run::new();
        let out = run.push(&word(1, SWORD, 2)).push(&rune_in(2, 1, 1)).push(packet).take();
        assert_eq!(guids(&out), [1, 2, guid]);
        assert!(blank(&out[0]));
    }
    // Neither of these is one of the runes still missing, so the wait is over.
    for packet in [rune_in(4, 7, 2), rune_in(2, 1, 1)] {
        let mut run = Run::new();
        run.push(&word(1, SWORD, 3)).push(&rune_in(2, 1, 1)).push(&packet);
        assert_eq!((run.out.len(), run.t.held()), (3, 0));
    }
    let mut run = Run::new();
    let out = run.push(&word(1, SWORD, 2)).push(&word(5, SWORD, 1)).take();
    assert_eq!((guids(&out), run.t.held()), (vec![1], 1));
    let out = run.push(&rune_in(6, 5, 8)).take();
    assert_eq!((guids(&out), text(&out[0])), (vec![5, 6], 108));
}

#[test]
fn a_broken_packet_in_between_releases_too() {
    let mut run = Run::new();
    let out = run.push(&word(1, SWORD, 2)).push(&[0x9C, 4, 9]).take();
    assert_eq!(out.len(), 2);
    assert_eq!(guids(&out)[0], 1);
    assert_eq!(
        out[1],
        Output::Refused { opcode: 0x9C, guid: None, reason: Error::BadLength { said: 9, is: 3 }, stand_in: None, events: vec![] }
    );
}

#[test]
fn flush_releases_and_reset_forgets() {
    let mut run = Run::new();
    run.push(&word(1, SWORD, 2)).push(&rune_in(2, 1, 1));
    run.t.flush(&mut run.out);
    let out = run.take();
    assert!(guids(&out) == [1, 2] && blank(&out[0]));
    run.t.flush(&mut run.out);
    assert_eq!(run.take(), []);

    run.push(&word(1, SWORD, 2));
    run.t.reset();
    run.t.flush(&mut run.out);
    assert_eq!((run.take(), run.t.held(), run.t.shadows(), run.t.native_packet(1)), (vec![], 0, 0, None));
}

#[test]
fn a_known_name_serves_updates_without_runes() {
    let mut run = Run::new();
    run.push(&word(1, SWORD, 2)).push(&rune_in(2, 1, 1)).push(&rune_in(3, 1, 2)).take();
    let removed = |code, runes| {
        let mut item = runeword(code, runes);
        item.flags |= flag::REMOVED;
        world(1, &item, &tables())
    };
    assert_eq!(text(&run.push(&removed(SWORD, 2)).take()[0]), 102);
    // Taken out of its container: one packet, no runes behind it, no wait.
    let bits = write_wire(&runeword(SWORD, 2), tables().view(Side::Native)).unwrap();
    let away = Frame { opcode: 0x9D, action: 5, component: 5, guid: 1, owner: Some((0, 77)), bits: &bits }.encode().unwrap();
    assert_eq!(text(&run.push(&away).take()[0]), 102);
    // The runes did not come: still the known name.
    let out = run.push(&word(1, SWORD, 2)).push(&FOREIGN).take();
    assert_eq!(text(&out[0]), 102);
    // Other runes in the same item: the new ones count.
    let out = run.push(&word(1, SWORD, 2)).push(&rune_in(2, 1, 2)).push(&rune_in(3, 1, 1)).take();
    assert_eq!(text(&out[0]), 105);
    // Another base or count, or a plain item in between: the name is gone.
    assert!(blank(&run.push(&removed(SWORD, 1)).take()[0]));
    assert!(blank(&run.push(&removed(ARMOR, 2)).take()[0]));
    assert!(blank(&run.push(&removed(SWORD, 2)).take()[0]));
    run.push(&word(1, SWORD, 2)).push(&rune_in(2, 1, 1)).push(&rune_in(3, 1, 2)).take();
    run.push(&world(1, &plain(SWORD), &tables())).take();
    assert!(blank(&run.push(&removed(SWORD, 2)).take()[0]));
    run.push(&word(1, SWORD, 2)).push(&rune_in(2, 1, 1)).push(&rune_in(3, 1, 2)).take();
    run.t.forget(1);
    assert!(blank(&run.push(&removed(SWORD, 2)).take()[0]));
}

/// What is held leaves with what was known about it, not with what the next packet about the same item says.
#[test]
fn a_new_packet_about_a_held_item_does_not_touch_the_held_one() {
    let mut run = Run::new();
    run.push(&word(1, SWORD, 2)).push(&rune_in(2, 1, 1)).push(&rune_in(3, 1, 2)).take();
    let out = run.push(&word(1, SWORD, 2)).push(&world(1, &plain(SWORD), &tables())).take();
    assert_eq!((guids(&out), text(&out[0])), (vec![1, 1], 102));
}

#[test]
fn a_held_item_that_is_removed_keeps_its_name() {
    // The second rune has a socketed item of its own, so all of them are still held when the removal comes.
    let mut run = Run::new();
    let mut open = plain(rune(OPEN_RUNE));
    open.flags |= flag::SOCKETED;
    let f = full_mut(&mut open);
    (f.sockets, f.n_socketed) = (Some(1), 1);
    let mut gone = runeword(SWORD, 2);
    gone.flags |= flag::REMOVED;
    run.push(&word(1, SWORD, 2)).push(&rune_in(2, 1, 1)).push(&child(3, 1, &open, &tables()));
    assert_eq!(run.t.held(), 3);
    let out = run.push(&world(1, &gone, &tables())).take();
    assert_eq!((guids(&out), text(&out[0]), text(&out[3])), (vec![1, 2, 3, 1], 109, 109));
}

/// A mercenary's or a dead hero's item is marked as removed and still has its runes behind it.
#[test]
fn a_removed_parent_with_runes_behind_it() {
    let mut run = Run::new();
    let mut gone = runeword(SWORD, 2);
    gone.flags |= flag::REMOVED;
    let gone = world(1, &gone, &tables());
    run.push(&gone).push(&rune_in(2, 1, 1)).push(&rune_in(3, 1, 2));
    assert_eq!((guids(&run.take()), run.t.held()), (vec![1, 2, 3], 0));

    run.push(&word(1, SWORD, 2)).push(&rune_in(2, 1, 1)).push(&rune_in(3, 1, 2)).take();
    run.push(&gone);
    assert_eq!((text(&run.out[0]), run.t.held()), (102, 0));
    let out = run.push(&rune_in(2, 1, 1)).push(&rune_in(3, 1, 2)).push(&FOREIGN).take();
    assert_eq!(guids(&out), [1, 2, 3, 0]);
    assert!(out[..3].iter().all(|o| matches!(o, Output::Item { .. })), "{out:?}");
    assert_eq!(run.push(&gone).take().iter().map(text).collect::<Vec<_>>(), [102]);
}

#[test]
fn an_unreadable_item_replaces_no_record() {
    let t = tables();
    let mut run = Run::new();
    let good = world(1, &with_stats(SWORD, &[]), &t);
    run.push(&good);
    let mut broken = good.clone();
    broken[12..].fill(0xFF);
    run.push(&broken);
    assert!(matches!(&run.out[1], Output::Refused { guid: Some(1), .. }), "{:?}", run.out[1]);
    assert_eq!(run.t.native_packet(1), Some(&good[..]));

    // Nor does it push out another item's.
    for guid in 2..=MOST_SHADOWS as u32 {
        run.push(&world(guid, &plain(RING), &t));
    }
    broken[4] = 0xFF;
    broken[5] = 0xFF;
    run.take();
    let out = run.push(&broken).take();
    assert!(matches!(&out[0], Output::Refused { events, .. } if events.is_empty()), "{:?}", out[0]);
    assert_eq!((run.t.shadows(), run.t.native_packet(1)), (MOST_SHADOWS, Some(&good[..])));
}

/// The name holds only while everything that made it is the same, also when it changes back.
#[test]
fn a_known_name_ends_with_any_change_of_the_base() {
    let changes: [fn(&mut Item); 5] = [
        |i| full_mut(i).n_socketed = 1,
        |i| full_mut(i).sockets = Some(3),
        |i| {
            i.flags &= !flag::SOCKETED;
            full_mut(i).sockets = None;
        },
        |i| {
            let f = full_mut(i);
            (f.quality, f.details.grade) = (3, Some(1));
        },
        |i| full_mut(i).code = ARMOR,
    ];
    let gone = |change: fn(&mut Item)| {
        let mut item = runeword(SWORD, 2);
        item.flags |= flag::REMOVED;
        change(&mut item);
        if item.code() == ARMOR {
            full_mut(&mut item).armor_class = Some(20);
        }
        world(1, &item, &tables())
    };
    for (at, change) in changes.into_iter().enumerate() {
        let mut run = Run::new();
        run.push(&word(1, SWORD, 2)).push(&rune_in(2, 1, 1)).push(&rune_in(3, 1, 2)).take();
        assert_eq!(text(&run.push(&gone(|_| {})).take()[0]), 102);
        assert!(blank(&run.push(&gone(change)).take()[0]), "{at}");
        assert!(blank(&run.push(&gone(|_| {})).take()[0]), "{at}, back");
    }
}

#[test]
fn what_never_has_runes_behind_it_does_not_wait() {
    let mut run = Run::new();
    let mut gone = runeword(SWORD, 2);
    gone.flags |= flag::REMOVED;
    let mut empty = runeword(SWORD, 0);
    full_mut(&mut empty).sockets = Some(2);
    for item in [gone, empty, plain(SWORD)] {
        assert_eq!(run.push(&world(1, &item, &tables())).take().len(), 1);
    }
    // A plain socketed item needs no name, so it does not wait either.
    let mut socketed = plain(SWORD);
    socketed.flags |= flag::SOCKETED;
    let f = full_mut(&mut socketed);
    (f.sockets, f.n_socketed) = (Some(2), 2);
    assert_eq!(run.push(&world(1, &socketed, &tables())).take().len(), 1);
}

#[test]
fn socketed_items_with_sockets_of_their_own_come_depth_first() {
    let mut run = Run::new();
    let mut inner = plain(ARMOR);
    inner.flags |= flag::SOCKETED;
    let f = full_mut(&mut inner);
    (f.sockets, f.n_socketed) = (Some(1), 1);
    run.push(&word(1, SWORD, 2)).push(&child(2, 1, &inner, &tables())).push(&rune_in(3, 2, 4));
    assert_eq!(run.t.held(), 3);
    let out = run.push(&rune_in(4, 1, 2)).take();
    assert_eq!(guids(&out), [1, 2, 3, 4]);
    assert!(blank(&out[0]));
}

#[test]
fn endless_parents_stay_within_the_limit() {
    let mut run = Run::new();
    let mut most = 0;
    run.push(&word(1, SWORD, 6));
    for guid in 2..500 {
        run.push(&child(guid, guid - 1, &runeword(SWORD, 6), &tables()));
        most = most.max(run.t.held());
    }
    run.t.flush(&mut run.out);
    assert_eq!(guids(&run.out), (1..500).collect::<Vec<_>>());
    assert!(most < MOST_HELD, "{most}");
}

#[test]
fn shadows_are_the_realms_bytes_and_bounded() {
    let mut run = Run::new();
    let t = tables();
    let item = with_stats(SWORD, &[xplay_items::codec::Stat { id: 185, raw: 7, ..Default::default() }]);
    let packet = world(1, &item, &t);
    run.push(&packet);
    assert_eq!(run.t.native_packet(1), Some(&packet[..]));
    assert_eq!(run.t.native_record(1), Some(&packet[8..]));
    // The client's form lost a stat, so there is no record without the shadow.
    run.t.forget(1);
    assert_eq!((run.t.native_record(1), run.t.native_packet(1)), (None, None));

    run.push(&packet).take();
    let ring = plain(RING);
    for guid in 2..=MOST_SHADOWS as u32 {
        run.push(&world(guid, &ring, &t));
    }
    // Item 2 is the oldest now.
    run.push(&packet).take();
    assert_eq!(run.t.shadows(), MOST_SHADOWS);
    let out = run.push(&world(1_000_000, &ring, &t)).take();
    let Output::Item { events, .. } = &out[0] else { panic!() };
    assert_eq!(*events, [Event::ShadowEvicted { guid: 2 }]);
    assert_eq!((run.t.shadows(), run.t.native_packet(2)), (MOST_SHADOWS, None));
    assert!(run.t.native_packet(1).is_some());
    // Enough for every item of a full game; the realm's items are known from here only.
    assert_eq!(MOST_SHADOWS, 16384);
}

#[test]
fn a_refused_item_leaves_a_stand_in_at_its_place() {
    let t = tables();
    let mut item = plain(MARKED);
    item.place = Place::Stored { body_loc: 0, x: 7, y: 5, page: 5 };
    item.flags |= flag::RUNEWORD | flag::REMOVED;
    let mut run = Run::new();
    let out = run.push(&world(8, &item, &t)).take();
    let Output::Refused { guid: Some(8), reason: Error::RunewordWithoutField, .. } = &out[0] else { panic!("{out:?}") };
    let stand_in = legacy(&out[0]);
    assert_eq!(stand_in.place, item.place);
    assert_eq!(stand_in.body, Body::Short { code: xplay_items::maps::code_to_legacy(MARKED) });
    assert_eq!(stand_in.flags, flag::SHORT | flag::REMOVED | flag::RELOAD);
    // Every other flag stays: ethereal, broken and so on.
    let mut item = plain(SWORD);
    item.flags = !(flag::COMPACT | flag::SHORT | flag::EAR | flag::NAMED | flag::SOCKETED | flag::REMOVED | flag::RUNEWORD);
    full_mut(&mut item).quality = 10;
    let out = run.push(&world(9, &item, &t)).take();
    assert!(matches!(&out[0], Output::Refused { reason: Error::BadQuality(10), .. }), "{out:?}");
    assert_eq!(legacy(&out[0]).flags, (item.flags | flag::SHORT) & !(flag::IDENTIFIED | flag::BOUGHT));
    // An unknown base has none, and neither has a packet on which the client stops.
    let mut packet = world(8, &item, &t);
    packet[1] = 5;
    let out = run.push(&packet).take();
    assert!(matches!(&out[0], Output::Refused { reason: Error::BadAction { opcode: 0x9C, action: 5 }, stand_in: None, .. }));
}

/// The packet with another action and place, and with more flags.
fn with(guid: u32, item: &Item, (opcode, action): (u8, u8), flags: u32) -> Vec<u8> {
    let mut item = item.clone();
    item.flags |= flags;
    if opcode == 0x9C && matches!(action, 0 | 2 | 3) {
        (item.mode, item.place) = (3, Place::Ground { x: 7, y: 5 });
    }
    let bits = write_wire(&item, tables().view(Side::Native)).unwrap();
    let owner = (opcode == 0x9D).then_some((0, 77));
    Frame { opcode, action, component: 0, guid, owner, bits: &bits }.encode().unwrap()
}

/// An item that is refused, but has a stand-in.
fn refused() -> Item {
    let mut item = plain(MARKED);
    item.flags |= flag::RUNEWORD;
    item
}

const PUT: (u8, u8) = (0x9C, 4);

/// 1.14d and the server both give a scroll that no book has a row after the last. The client ends a realm's game on it in a
/// message; a save keeps it.
#[test]
fn a_scroll_of_no_book_is_shown_as_a_stand_in() {
    let t = tables();
    for code in [SCROLL, BOOK] {
        for (row, good) in [(0, true), (SIZES.books - 1, true), (SIZES.books, false), (31, false)] {
            let mut item = plain(code);
            full_mut(&mut item).details.book = Some(row);
            let mut run = Run::new();
            let out = run.push(&world(8, &item, &t)).take();
            match &out[0] {
                Output::Item { .. } => assert!(good),
                Output::Refused { reason, .. } => assert!(!good && *reason == Error::NoBookRow(row)),
                Output::Foreign => panic!(),
            }
            assert_eq!(matches!(legacy(&out[0]).body, Body::Short { .. }), !good);
            let saved = xplay_items::convert::to_legacy(&item, &t, None, &mut Vec::new()).unwrap();
            assert_eq!(saved.full().unwrap().details.book, Some(row));
            assert_eq!(xplay_items::convert::to_native(&saved, &t).unwrap(), item);
        }
    }
}

#[test]
fn after_a_stand_in_the_item_is_made_anew() {
    let reloads = |packets: &[Vec<u8>]| {
        let mut run = Run::new();
        for packet in packets {
            run.push(packet);
        }
        run.t.flush(&mut run.out);
        run.take().iter().map(|o| legacy(o).flags & flag::RELOAD != 0).collect::<Vec<_>>()
    };
    let (bad, ring) = (with(8, &refused(), PUT, 0), with(8, &plain(RING), PUT, 0));
    assert_eq!(reloads(&[ring.clone(), ring.clone()]), [false; 2]);
    assert_eq!(reloads(&[ring.clone(), bad.clone(), bad.clone()]), [false, true, true]);
    assert_eq!(reloads(&[bad.clone(), word(9, SWORD, 2), word(8, SWORD, 2), word(8, SWORD, 2)]), [true, false, true, false]);

    let looks = [(0x9C, 2), PUT, (0x9C, 0x0B), (0x9C, 0x0D)].into_iter().chain([5, 6, 7, 8, 9, 0x11, 0x14].map(|a| (0x9D, a)));
    for action in looks {
        let good = with(8, &plain(RING), action, 0);
        assert_eq!(reloads(&[good.clone(), bad.clone(), good, ring.clone()]), [false, true, true, false], "{action:?}");
        assert!(reloads(&[with(8, &refused(), action, 0)])[0], "{action:?}");
    }
    // These never look at the flag and leave the item as it was.
    for action in [(0x9C, 0x0E), (0x9C, 0x0F), (0x9C, 0x10), (0x9D, 0x13)] {
        let good = with(8, &plain(RING), action, 0);
        assert_eq!(reloads(&[bad.clone(), good, ring.clone()]), [true, false, true], "{action:?}");
        assert_eq!(reloads(&[with(8, &refused(), action, 0), ring.clone()]), [false, true], "{action:?}");
    }
    // These build the item from any packet.
    let builds = [0, 1, 3, 0x0A, 0x12].map(|a| (0x9C, a)).into_iter().chain([0x15, 0x16, 0x17].map(|a| (0x9D, a)));
    for action in builds {
        let good = with(8, &plain(RING), action, 0);
        assert_eq!(reloads(&[bad.clone(), good, ring.clone()]), [true, false, false], "{action:?}");
        assert_eq!(reloads(&[with(8, &refused(), action, 0), ring.clone()]), [false, true], "{action:?}");
    }
    // After these there is no item, whether or not the packet itself could be translated.
    let gone = [((0x9C, 0x0C), 0), ((0x9C, 0x0F), flag::REMOVED), ((0x9D, 5), flag::REMOVED), ((0x9D, 8), flag::REMOVED)];
    for (action, flags) in gone {
        for item in [plain(RING), refused()] {
            let removal = with(8, &item, action, flags);
            assert_eq!(reloads(&[bad.clone(), removal, ring.clone()]), [true, false, false], "{action:?}");
        }
    }
}

#[test]
fn forgotten_stand_ins_are_the_oldest() {
    let (bad, ring) = (|guid| with(guid, &refused(), PUT, 0), |guid| with(guid, &plain(RING), PUT, 0));
    let mut run = Run::new();
    let most = MOST_SHADOWS as u32;
    for guid in (1..=most).chain([1, most + 1]) {
        run.push(&bad(guid));
    }
    run.take();
    let out = run.push(&ring(1)).push(&ring(2)).push(&ring(3)).take();
    assert_eq!(out.iter().map(|o| legacy(o).flags & flag::RELOAD).collect::<Vec<_>>(), [flag::RELOAD, 0, flag::RELOAD]);

    run.push(&bad(8)).push(&bad(9)).take();
    run.t.forget(8);
    assert_eq!(legacy(&run.push(&ring(8)).take()[0]).flags & flag::RELOAD, 0);
    run.t.reset();
    assert_eq!(legacy(&run.push(&ring(9)).take()[0]).flags & flag::RELOAD, 0);
}

/// 1.14d ends a realm's game on an item at a place that its action does not go with.
#[test]
fn a_stand_in_has_a_place_the_client_takes() {
    let stands_in = |action, mode, place| {
        let mut item = refused();
        (item.mode, item.place) = (mode, place);
        let bits = write_wire(&item, tables().view(Side::Native)).unwrap();
        let owner = (action > 4).then_some((0, 77));
        let opcode = if action > 4 { 0x9D } else { 0x9C };
        let packet = Frame { opcode, action, component: 0, guid: 8, owner, bits: &bits }.encode().unwrap();
        let mut run = Run::new();
        let out = run.push(&packet).take();
        let Output::Refused { stand_in, .. } = &out[0] else { panic!("{out:?}") };
        // Without one 1.14d still has what it had.
        let after = legacy(&run.push(&with(8, &plain(RING), PUT, 0)).take()[0]).flags & flag::RELOAD != 0;
        assert_eq!(after, stand_in.is_some());
        stand_in.is_some()
    };
    let stored = |body_loc, page| Place::Stored { body_loc, x: 0, y: 0, page };
    let ground = Place::Ground { x: 9, y: 9 };
    for page in 0..8 {
        assert_eq!(stands_in(4, 0, stored(0, page)), page != 6);
    }
    assert!(!stands_in(4, 7, stored(0, 1)));
    for body_loc in 0..16 {
        assert_eq!(stands_in(6, 1, stored(body_loc, 0)), body_loc < 13);
        assert!(stands_in(5, 4, stored(body_loc, 0)));
        assert_eq!(stands_in(0x15, 1, stored(body_loc, 0)), body_loc < 13);
        assert!(stands_in(0x15, 0, stored(body_loc, 1)));
    }
    for mode in [3, 5] {
        assert!(stands_in(2, mode, ground));
        assert!(!stands_in(4, mode, ground));
        assert!(!stands_in(6, mode, ground));
    }
    assert!(!stands_in(2, 0, stored(0, 1)));
}

#[test]
fn an_item_at_a_place_the_client_does_not_take_is_refused() {
    let passes = |action, mode, place| {
        let mut item = plain(RING);
        (item.mode, item.place) = (mode, place);
        let bits = write_wire(&item, tables().view(Side::Native)).unwrap();
        let owner = (action > 4).then_some((0, 77));
        let opcode = if action > 4 { 0x9D } else { 0x9C };
        let packet = Frame { opcode, action, component: 0, guid: 8, owner, bits: &bits }.encode().unwrap();
        match &Run::new().push(&packet).take()[0] {
            Output::Item { .. } => true,
            Output::Refused { reason: Error::BadPlace, stand_in: None, .. } => false,
            other => panic!("{other:?}"),
        }
    };
    let stored = |body_loc, page| Place::Stored { body_loc, x: 0, y: 0, page };
    let ground = Place::Ground { x: 9, y: 9 };
    for page in 0..8 {
        assert_eq!(passes(4, 0, stored(0, page)), page != 6);
    }
    for body_loc in 0..16 {
        assert_eq!(passes(6, 1, stored(body_loc, 0)), body_loc < 13);
        assert!(passes(5, 4, stored(body_loc, 0)));
    }
    for mode in [3, 5] {
        assert!(passes(2, mode, ground));
        assert!(!passes(4, mode, ground));
        assert!(!passes(6, mode, ground));
    }
    assert!(!passes(2, 0, stored(0, 1)));
    assert!(!passes(4, 7, stored(0, 1)));
}

#[test]
fn frames_are_checked() {
    let t = tables();
    let bits = write_wire(&plain(RING), t.view(Side::Native)).unwrap();
    let frame = |opcode, action, guid, owner| {
        let packet = Frame { opcode, action, component: 5, guid, owner, bits: &bits }.encode().unwrap();
        Frame::parse(&packet).map(|_| ())
    };
    let good = |r: Result<(), Error>| r == Ok(());
    for action in 0..=255u8 {
        assert_eq!(good(frame(0x9C, action, 1, None)), matches!(action, 0..=4 | 0x0A..=0x10 | 0x12));
        assert_eq!(good(frame(0x9D, action, 1, Some((0, 2)))), matches!(action, 5..=9 | 0x11 | 0x13..=0x17));
    }
    assert_eq!(frame(0x9C, 4, u32::MAX, None), Err(Error::BadGuid));
    for owner in [(4, 1), (2, 5), (3, 5), (5, 5), (255, 5)] {
        assert_eq!(frame(0x9D, 0x13, 1, Some(owner)), Err(Error::BadOwner), "{owner:?}");
    }
    assert_eq!(frame(0x9D, 6, 1, Some((4, 2))), Err(Error::BadOwner));
    let long = vec![0; 245];
    assert_eq!(
        Frame { opcode: 0x9C, action: 4, component: 0, guid: 1, owner: None, bits: &long }.encode(),
        Err(Error::TooLong(253))
    );
    let packet = world(1, &plain(RING), &t);
    for end in 0..packet.len() {
        assert!(Frame::parse(&packet[..end]).is_err());
    }
    let mut longer = packet;
    longer.push(0);
    assert!(matches!(Frame::parse(&longer), Err(Error::BadLength { .. })));
}

/// Every output of a whole run obeys these, whatever went in.
fn check(input: &[Vec<u8>]) -> Vec<Output> {
    let mut run = Run::new();
    let (mut given, mut most) = (0, 0);
    for packet in input {
        run.push(packet);
        given += 1;
        most = most.max(run.t.held());
        assert_eq!(run.out.len() + run.t.held(), given);
    }
    run.t.flush(&mut run.out);
    assert_eq!(run.out.len(), given);
    assert!(most < MOST_HELD);
    for (packet, output) in input.iter().zip(&run.out) {
        match output {
            Output::Foreign => assert!(!xplay_items::packet::is_item(packet)),
            Output::Item { guid, packet: out, .. } | Output::Refused { guid: Some(guid), stand_in: Some(out), .. } => {
                // The head of the packet is the one that came in at this place.
                assert_eq!((&out[..2], &out[3..8]), (&packet[..2], &packet[3..8]));
                assert_eq!(guid.to_le_bytes(), packet[4..8]);
                legacy(output);
            }
            Output::Refused { .. } => {}
        }
    }
    run.out
}

proptest! {
    #![proptest_config(ProptestConfig { cases: 1500, failure_persistence: None, ..ProptestConfig::default() })]

    #[test]
    fn one_output_per_packet_in_order(bytes in prop::collection::vec(any::<u8>(), 0..3000)) {
        let t = tables();
        let mut c = Choices(&bytes);
        let mut packets = Vec::new();
        for _ in 0..c.below(20) {
            let guid = c.below(5) as u32;
            let mut packet = match c.below(6) {
                0 => FOREIGN.to_vec(),
                1 => word(guid, SWORD, c.below(7) as u32),
                2 | 3 => rune_in(guid, c.below(5) as u32 + 1000 * u32::from(c.below(9) == 0), 1 + c.below(12) as u8),
                4 => word(guid, ARMOR, 1),
                _ => {
                    let item = item(&mut c, Side::Native, Form::Wire, &t);
                    let bits = write_wire(&item, t.view(Side::Native)).unwrap();
                    Frame { opcode: 0x9C, action: 4, component: 1, guid, owner: None, bits: &bits }.encode().unwrap_or(FOREIGN.to_vec())
                }
            };
            if c.below(8) == 0 {
                let at = c.below(packet.len());
                packet[at] ^= 1 << c.below(8);
            }
            packets.push(packet);
        }
        check(&packets);
    }

    #[test]
    fn any_packets(packets in prop::collection::vec(prop::collection::vec(any::<u8>(), 0..260), 0..8), op: bool) {
        let packets: Vec<_> = packets.into_iter().map(|mut p| {
            if p.len() > 3 {
                p[0] = 0x9C + u8::from(op);
                p[1] = if op { 6 } else { 4 };
                p[2] = p.len() as u8;
                if op && p.len() > 8 { p[8] &= 1; }
            }
            p
        }).collect();
        check(&packets);
    }

    /// Runs of complete runewords always get their name, however they follow each other.
    #[test]
    fn every_complete_runeword_has_its_name(words in prop::collection::vec(0..5usize, 1..10)) {
        let kinds: [([u8; 4], &[u8], u32); 5] =
            [(SWORD, &[1, 2], 102), (*b"axe ", &[1, 2], 101), (ARMOR, &[1, 2], 104), (SWORD, &[2, 1], 105), (ARMOR, &[1, 2, 3, 4, 5, 6], 106)];
        let mut packets = Vec::new();
        for (at, kind) in words.iter().enumerate() {
            let guid = 100 * (at as u32 + 1);
            packets.push(word(guid, kinds[*kind].0, kinds[*kind].1.len() as u32));
            packets.extend(kinds[*kind].1.iter().enumerate().map(|(n, r)| rune_in(guid + 1 + n as u32, guid, *r)));
        }
        let out = check(&packets);
        let names: Vec<_> = out.iter().filter(|o| legacy(o).full().is_some()).map(text).collect();
        prop_assert_eq!(names, words.iter().map(|k| kinds[*k].2).collect::<Vec<_>>());
    }
}
