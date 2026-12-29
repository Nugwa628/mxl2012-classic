// SPDX-License-Identifier: AGPL-3.0-or-later
//! A connection: one output for each packet, in order, well framed, with bounded state.
#![no_main]

#[path = "../../tests/common/mod.rs"]
mod common;

use std::sync::atomic::{AtomicU64, Ordering::Relaxed};

use common::{ARMOR, Choices, RECIPES, SWORD, TYPE_ARMOR, child, plain, rune, runeword, world};
use libfuzzer_sys::fuzz_target;
use xplay_core::translate::{ItemTranslator, Output as Out};
use xplay_items::codec::{Form, flag, read_wire, write_wire};
use xplay_items::convert::BLANK_NAME;
use xplay_items::packet::{Frame, LONGEST, is_item};
use xplay_items::stream::MOST_HELD;
use xplay_items::{Error, Event, Items, LegacyTables, Output, Side, Translator};

/// What the runs reached, printed after 1, 2, 4, ... of them.
#[derive(Default)]
struct Reached {
    runs: AtomicU64,
    /// Runewords that left with the name their runes make.
    named: AtomicU64,
    /// Those that left with the name they had, without their runes.
    known: AtomicU64,
    blank: AtomicU64,
}

static REACHED: Reached =
    Reached { runs: AtomicU64::new(0), named: AtomicU64::new(0), known: AtomicU64::new(0), blank: AtomicU64::new(0) };

fn count(given: &[Vec<u8>], out: &[Output], t: &LegacyTables) {
    let one = |counter: &AtomicU64| counter.fetch_add(1, Relaxed);
    for (at, out) in out.iter().enumerate() {
        let Output::Item { guid, packet, events } = out else { continue };
        let shown = read_wire(Frame::parse(packet).unwrap().bits, t.view(Side::Legacy)).unwrap();
        let Some(text) = shown.full().and_then(|f| f.runeword) else { continue };
        let unresolved = events.contains(&Event::RunewordUnresolved);
        assert_eq!(text == u32::from(BLANK_NAME), unresolved);
        let next = given.get(at + 1).and_then(|p| Frame::parse(p).ok()).and_then(|f| f.socket_parent());
        one(match (unresolved, next == Some(*guid)) {
            (true, _) => &REACHED.blank,
            (false, true) => &REACHED.named,
            (false, false) => &REACHED.known,
        });
    }
    let runs = one(&REACHED.runs) + 1;
    if runs.is_power_of_two() {
        let [named, known, blank] = [&REACHED.named, &REACHED.known, &REACHED.blank].map(|n| n.load(Relaxed));
        eprintln!("after {runs} runs: {named} runewords named by their runes, {known} by what was known, {blank} blank");
    }
}

/// A runeword that a recipe makes, with its runes behind it, or now and then only a part of them.
fn complete(c: &mut Choices, t: &LegacyTables) -> Vec<Vec<u8>> {
    let guid = c.below(6) as u32;
    let recipe = &RECIPES[c.below(RECIPES.len())];
    let base = if recipe.1.contains(&TYPE_ARMOR) { ARMOR } else { SWORD };
    let mut item = runeword(base, recipe.3.len() as u32);
    if c.below(4) == 0 {
        item.flags |= flag::REMOVED;
    }
    let runes = recipe.3.iter().enumerate().map(|(at, n)| child(6 + at as u32, guid, &plain(rune(*n)), t));
    let mut out: Vec<_> = std::iter::once(world(guid, &item, t)).chain(runes).collect();
    if c.below(4) == 0 {
        out.truncate(1 + c.below(out.len()));
    }
    out
}

fn packet(c: &mut Choices, t: &LegacyTables) -> Vec<u8> {
    let guid = c.below(6) as u32;
    let mut packet = match c.below(7) {
        0 => vec![0x8F, 1],
        1 => world(guid, &runeword(SWORD, c.below(7) as u32), t),
        2 => world(guid, &runeword(ARMOR, 1), t),
        3 | 4 => child(guid + 6, c.below(6) as u32, &plain(rune(1 + c.below(12) as u8)), t),
        5 => {
            let item = common::item(c, Side::Native, Form::Wire, t);
            let bits = write_wire(&item, t.view(Side::Native)).unwrap();
            let owned = c.yes();
            let (opcode, owner) = if owned { (0x9D, Some((c.below(5) as u8, c.below(6) as u32))) } else { (0x9C, None) };
            let frame = Frame { opcode, action: c.below(0x18) as u8, component: 0, guid, owner, bits: &bits };
            frame.encode().unwrap_or_default()
        }
        _ => {
            let mut raw: Vec<u8> = (0..c.below(270)).map(|_| c.bits(8) as u8).collect();
            let length = raw.len() as u8;
            if let [op, action, len, ..] = &mut raw[..] {
                (*op, *action, *len) = (0x9C + *op % 2, *action % 0x18, length);
            }
            raw
        }
    };
    if !packet.is_empty() && c.below(6) == 0 {
        let at = c.below(packet.len());
        packet[at] ^= 1 << c.below(8);
    }
    packet
}

/// The realm library's side: the same frames in the same order beside other messages, and a fault only for a cut message.
fn as_the_library_does(given: &[Vec<u8>], t: &LegacyTables) {
    let (mut items, mut out) = (Items::new(t.clone()), Out::default());
    let (mut alone, mut made, mut whole) = (Translator::new(t.clone()), Vec::new(), true);
    for message in given.iter().filter(|m| !m.is_empty()) {
        alone.push(message, &mut made);
        let cut = matches!(made.last(), Some(Output::Refused { reason: Error::BadLength { .. }, .. }));
        if is_item(message) {
            assert_eq!(items.item_message(message, &mut out).is_err(), cut);
        } else {
            assert_eq!(items.may_pass(&mut out), Ok(true));
            out.to_engine.push(&message[..message.len().min(LONGEST)]).unwrap();
        }
        if cut {
            whole = false;
            break;
        }
    }
    if whole {
        alone.flush(&mut made);
        assert_eq!(items.may_pass(&mut out), Ok(true));
    }
    let mut frames = out.to_engine.iter();
    let mut others = given.iter().filter(|m| !m.is_empty() && !is_item(m));
    for made in &made {
        let expected = match made {
            Output::Item { packet, .. } => Some(&packet[..]),
            Output::Refused { stand_in, .. } => stand_in.as_deref(),
            Output::Foreign => others.next().map(|m| &m[..m.len().min(LONGEST)]),
        };
        if expected.is_some() {
            assert_eq!(frames.next(), expected);
        }
    }
    assert_eq!(frames.next(), None);
    assert!(items.skipped().iter().all(|s| is_item(&[s.id]) && s.count > 0));
}

fuzz_target!(|data: &[u8]| {
    let t = common::shared();
    let mut c = Choices(data);
    let mut translator = Translator::new(t.clone());
    let (mut given, mut out) = (Vec::new(), Vec::new());
    while !c.0.is_empty() && given.len() < 200 {
        match c.below(12) {
            0 => translator.flush(&mut out),
            1 => translator.forget(c.below(12) as u32),
            2 => {
                translator.flush(&mut out);
                translator.reset();
                assert_eq!((translator.held(), translator.shadows()), (0, 0));
            }
            n => {
                let packets = if n < 7 { complete(&mut c, t) } else { vec![packet(&mut c, t)] };
                for packet in packets {
                    translator.push(&packet, &mut out);
                    given.push(packet);
                }
            }
        }
        assert_eq!(out.len() + translator.held(), given.len());
        assert!(translator.held() < MOST_HELD);
    }
    translator.flush(&mut out);
    assert_eq!(out.len(), given.len());
    count(&given, &out, t);
    as_the_library_does(&given, t);
    for (given, out) in given.iter().zip(&out) {
        match out {
            Output::Foreign => assert!(!is_item(given)),
            Output::Item { packet, .. } | Output::Refused { stand_in: Some(packet), .. } => {
                assert!(packet.len() <= LONGEST && usize::from(packet[2]) == packet.len());
                assert_eq!((&packet[..2], &packet[3..8]), (&given[..2], &given[3..8]));
                read_wire(Frame::parse(packet).unwrap().bits, t.view(Side::Legacy)).unwrap();
            }
            Output::Refused { .. } => assert!(is_item(given)),
        }
    }
});
