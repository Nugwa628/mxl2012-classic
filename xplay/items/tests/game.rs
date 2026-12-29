// SPDX-License-Identifier: AGPL-3.0-or-later
//! The realm library's `ItemTranslator`: order beside other messages, waiting, faults, the log.
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use common::*;
use proptest::prelude::*;
use xplay_core::abi::Reason;
use xplay_core::translate::{ItemTranslator, Output as Out, Skipped};
use xplay_items::codec::{Form, flag, read_wire};
use xplay_items::convert::BLANK_NAME;
use xplay_items::game::LONGEST_WAIT_MS;
use xplay_items::packet::Frame;
use xplay_items::{Items, Output, Side, Translator};

const OTHER: [u8; 2] = [0x8F, 7];

struct Game {
    items: Box<dyn ItemTranslator>,
    out: Out,
}

impl Game {
    fn new() -> Self {
        Self { items: Box::new(Items::new(tables())), out: Out::default() }
    }

    fn item(&mut self, message: &[u8]) -> &mut Self {
        self.items.item_message(message, &mut self.out).unwrap();
        self
    }

    /// What a caller does with a message that is no item message.
    fn other(&mut self) -> &mut Self {
        assert!(self.items.may_pass(&mut self.out).unwrap());
        self.out.to_engine.push(&OTHER).unwrap();
        self
    }

    fn idle(&mut self, now_ms: u64) -> &mut Self {
        self.items.idle(now_ms, &mut self.out).unwrap();
        self
    }

    /// The guid of each frame that left, 0 for another message.
    fn left(&mut self) -> Vec<u32> {
        assert!(self.out.to_server.is_empty());
        let guids = self.out.to_engine.iter().map(|p| if p == OTHER { 0 } else { Frame::parse(p).unwrap().guid }).collect();
        self.out.clear();
        guids
    }

    fn name(&self, at: usize) -> u32 {
        let packet = self.out.to_engine.iter().nth(at).unwrap();
        let item = read_wire(Frame::parse(packet).unwrap().bits, tables().view(Side::Legacy)).unwrap();
        item.full().unwrap().runeword.unwrap()
    }
}

fn word(guid: u32) -> Vec<u8> {
    world(guid, &runeword(SWORD, 2), &tables())
}

fn rune_in(guid: u32, parent: u32, n: u8) -> Vec<u8> {
    child(guid, parent, &plain(rune(n)), &tables())
}

fn ring(guid: u32) -> Vec<u8> {
    world(guid, &plain(RING), &tables())
}

#[test]
fn another_message_goes_behind_what_is_held() {
    let mut game = Game::new();
    assert_eq!(game.item(&word(1)).item(&rune_in(2, 1, 1)).left(), []);
    game.other();
    assert_eq!((game.name(0), game.left()), (BLANK_NAME.into(), vec![1, 2, 0]));
    assert_eq!(game.other().left(), [0]);
    game.item(&word(1)).item(&rune_in(2, 1, 1)).item(&rune_in(3, 1, 2)).other();
    assert_eq!((game.name(0), game.left()), (102, vec![1, 2, 3, 0]));
}

#[test]
fn runes_that_come_late_still_go_through_in_wire_order() {
    let mut game = Game::new();
    game.item(&word(1)).other().item(&rune_in(2, 1, 1)).other().item(&rune_in(3, 1, 2)).item(&ring(4));
    assert_eq!((game.name(0), game.left()), (BLANK_NAME.into(), vec![1, 0, 2, 0, 3, 4]));
    game.item(&word(1)).item(&rune_in(2, 1, 1)).other().item(&rune_in(3, 1, 2)).other();
    assert_eq!((game.name(0), game.left()), (BLANK_NAME.into(), vec![1, 2, 0, 3, 0]));
}

#[test]
fn a_runeword_waits_only_so_long_for_its_runes() {
    let mut game = Game::new();
    let start = 1 << 40;
    // The wait starts with the first idle call after the last message, however late that is.
    assert_eq!(game.item(&word(1)).idle(start).idle(start + LONGEST_WAIT_MS - 1).left(), []);
    game.item(&rune_in(2, 1, 1));
    assert_eq!(game.idle(start + LONGEST_WAIT_MS).idle(start + 2 * LONGEST_WAIT_MS - 1).left(), []);
    assert_eq!(game.idle(start + 2 * LONGEST_WAIT_MS).left(), [1, 2]);
    assert_eq!(game.idle(start + 9 * LONGEST_WAIT_MS).left(), []);
    // The next one waits as long.
    assert_eq!(game.item(&word(5)).idle(start + 20 * LONGEST_WAIT_MS).left(), []);
    assert_eq!(game.idle(start + 21 * LONGEST_WAIT_MS).left(), [5]);
}

#[test]
fn a_removed_item_keeps_the_name_of_the_held_one() {
    let mut game = Game::new();
    game.item(&word(1)).item(&rune_in(2, 1, 1)).item(&rune_in(3, 1, 2)).left();
    // The name is known, so the update without its runes gets it although the item goes before it leaves.
    game.item(&word(1));
    game.items.item_removed(1);
    assert_eq!(game.left(), []);
    game.item(&ring(4));
    assert_eq!((game.name(0), game.left()), (102, vec![1, 4]));
    // After that it is forgotten.
    game.item(&word(1)).other();
    assert_eq!((game.name(0), game.left()), (BLANK_NAME.into(), vec![1, 0]));
    // Without another message the held one leaves with the next idle call.
    game.item(&word(1));
    game.items.item_removed(7);
    assert_eq!(game.idle(0).left(), [1]);
}

#[test]
fn a_new_game_knows_nothing_of_the_old_one() {
    let mut game = Game::new();
    game.item(&word(1)).item(&rune_in(2, 1, 1)).item(&rune_in(3, 1, 2)).left();
    game.item(&word(1));
    game.items.item_removed(9);
    game.item(&word(1)).left();
    game.idle(5);
    game.items.reset();
    assert_eq!(game.other().left(), [0]);
    game.item(&word(1)).idle(LONGEST_WAIT_MS + 5);
    assert_eq!(game.left(), []);
    game.other();
    assert_eq!((game.name(0), game.left()), (BLANK_NAME.into(), vec![1, 0]));
    game.item(&word(1));
    game.items.item_removed(9);
    game.items.reset();
    assert_eq!(game.other().left(), [0]);
}

#[test]
fn an_item_that_cant_be_shown_is_counted_and_the_game_goes_on() {
    let mut items = Items::new(tables());
    let mut out = Out::default();
    let mut nameless = plain(MARKED);
    nameless.flags |= flag::RUNEWORD;
    let mut unknown = ring(5);
    let mut stops = ring(6);
    stops[1] = 5;
    // The code of the unknown base sits behind the flags and the place.
    for bit in 63..95 {
        unknown[8 + bit / 8] |= 1 << (bit % 8);
    }
    for message in [world(8, &nameless, &tables()), unknown.clone(), unknown, stops, ring(7)] {
        items.item_message(&message, &mut out).unwrap();
    }
    let guids: Vec<_> = out.to_engine.iter().map(|p| Frame::parse(p).unwrap().guid).collect();
    assert_eq!(guids, [8, 7]);
    let expected = [
        ("a runeword in a form without a name", 1),
        ("an item action on which 1.14d stops", 1),
        ("an item of an unknown base", 2),
    ];
    let expected = expected.map(|(why, count)| Skipped { from_server: true, id: 0x9C, why, count });
    items.reset();
    assert_eq!(items.skipped(), expected);
}

#[test]
fn what_is_shown_differently_is_counted() {
    let mut items = Items::new(tables());
    let mut out = Out::default();
    items.item_message(&word(1), &mut out).unwrap();
    assert_eq!(items.skipped(), []);
    items.may_pass(&mut out).unwrap();
    let why = "a runeword shown without its name";
    assert_eq!(items.skipped(), [Skipped { from_server: true, id: 0x9C, why, count: 1 }]);
}

#[test]
fn only_a_message_that_is_not_whole_ends_the_game() {
    let mut game = Game::new();
    game.item(&word(1));
    let mut longer = ring(2);
    longer.push(0);
    let fault = game.items.item_message(&longer, &mut game.out).unwrap_err();
    assert_eq!((fault.reason, fault.what), (Reason::Protocol, "an item message of a wrong length"));
    assert_eq!(game.left(), [1]);
    for message in [&[][..], &OTHER] {
        assert_eq!(game.items.item_message(message, &mut game.out).unwrap_err().reason, Reason::Internal);
    }
}

#[test]
fn item_codes_go_both_ways() {
    let items = Items::new(tables());
    for (classic, native) in xplay_items::maps::codes() {
        assert_eq!((items.code_to_native(classic), items.code_to_classic(native)), (native, classic));
    }
    assert_eq!((items.code_to_native(SWORD), items.code_to_classic(SWORD)), (SWORD, SWORD));
}

proptest! {
    /// Beside other messages, the frames and their order are those of the translator alone, and nothing is a fault.
    #[test]
    fn the_wire_order_stays(steps in prop::collection::vec((0..8u8, prop::collection::vec(any::<u8>(), 0..200)), 0..25)) {
        let mut game = Game::new();
        let (mut alone, mut expected) = (Translator::new(tables()), Vec::new());
        for (at, (kind, bytes)) in steps.iter().enumerate() {
            let guid = u32::from(bytes.first().copied().unwrap_or(0) % 4);
            let packet = match kind {
                0 => OTHER.to_vec(),
                1 | 2 => word(guid),
                3 | 4 => rune_in(10 + at as u32, guid, 1 + (at % 9) as u8),
                5 => {
                    game.items.item_removed(guid);
                    alone.flush(&mut expected);
                    alone.forget(guid);
                    continue;
                }
                _ => {
                    let item = item(&mut Choices(bytes), Side::Native, Form::Wire, shared());
                    let Ok(bits) = xplay_items::codec::write_wire(&item, shared().view(Side::Native)) else { continue };
                    let frame = Frame { opcode: 0x9C, action: 4, component: 0, guid, owner: None, bits: &bits };
                    let Ok(packet) = frame.encode() else { continue };
                    packet
                }
            };
            alone.push(&packet, &mut expected);
            if packet == OTHER { game.other(); } else { game.item(&packet); }
        }
        alone.flush(&mut expected);
        game.items.may_pass(&mut game.out).unwrap();
        let expected: Vec<Vec<u8>> = expected
            .into_iter()
            .filter_map(|o| match o {
                Output::Item { packet, .. } => Some(packet),
                Output::Refused { stand_in, .. } => stand_in,
                Output::Foreign => Some(OTHER.to_vec()),
            })
            .collect();
        prop_assert_eq!(game.out.to_engine.iter().map(<[u8]>::to_vec).collect::<Vec<_>>(), expected);
    }
}
