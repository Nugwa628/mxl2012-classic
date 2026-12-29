// SPDX-License-Identifier: AGPL-3.0-or-later
//! A connection: one output for each packet, in order, well framed, with bounded state.
#![no_main]

#[path = "../../tests/common/mod.rs"]
mod common;

use common::{ARMOR, Choices, SWORD, child, plain, rune, runeword, world};
use libfuzzer_sys::fuzz_target;
use xplay_items::codec::{Form, read_wire, write_wire};
use xplay_items::packet::{Frame, LONGEST, is_item};
use xplay_items::stream::MOST_HELD;
use xplay_items::{Output, Side, Translator};

fn packet(c: &mut Choices, t: &xplay_items::LegacyTables) -> Vec<u8> {
    let guid = c.below(6) as u32;
    let mut packet = match c.below(7) {
        0 => vec![0x8F, 1],
        1 => world(guid, &runeword(SWORD, c.below(7) as u32), t),
        2 => world(guid, &runeword(ARMOR, 1), t),
        3 | 4 => child(guid, c.below(6) as u32 + 6, &plain(rune(1 + c.below(12) as u8)), t),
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
            _ => {
                let packet = packet(&mut c, t);
                translator.push(&packet, &mut out);
                given.push(packet);
            }
        }
        assert_eq!(out.len() + translator.held(), given.len());
        assert!(translator.held() < MOST_HELD);
    }
    translator.flush(&mut out);
    assert_eq!(out.len(), given.len());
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
