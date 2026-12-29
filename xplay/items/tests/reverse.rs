// SPDX-License-Identifier: AGPL-3.0-or-later
//! The table of client item packets.
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

use xplay_items::Error;
use xplay_items::reverse::{CLIENT_PACKETS, Carries, WITHOUT_GUID, check};

/// Where the guids of an item stand in each packet; every other field is a unit, a place, an amount or a choice.
/// (opcode, length, offsets of item guids, offset of a skill number)
const FIELDS: [(u8, usize, &[usize], Option<usize>); 38] = [
    (0x13, 9, &[5], None),
    (0x16, 13, &[5], None),
    (0x17, 5, &[1], None),
    (0x18, 17, &[1], None),
    (0x19, 5, &[1], None),
    (0x1A, 9, &[1], None),
    (0x1B, 9, &[1], None),
    (0x1C, 3, &[], None),
    (0x1D, 9, &[1], None),
    (0x1E, 9, &[1], None),
    (0x1F, 17, &[1, 5], None),
    (0x20, 13, &[1], None),
    (0x21, 9, &[1, 5], None),
    (0x22, 5, &[1], None),
    (0x23, 9, &[1], None),
    (0x24, 5, &[1], None),
    (0x25, 9, &[1, 5], None),
    (0x26, 13, &[1], None),
    (0x27, 9, &[1, 5], None),
    (0x28, 9, &[1, 5], None),
    (0x29, 9, &[1, 5], None),
    (0x2A, 9, &[1, 5], None),
    (0x32, 17, &[5], None),
    (0x33, 17, &[5], None),
    (0x34, 5, &[], None),
    (0x35, 17, &[5], None),
    (0x37, 5, &[1], None),
    (0x38, 13, &[9], None),
    (0x3C, 9, &[5], Some(1)),
    (0x3E, 5, &[1], None),
    (0x44, 17, &[9], None),
    (0x4C, 5, &[1], None),
    (0x4F, 7, &[], None),
    (0x50, 9, &[], None),
    (0x51, 9, &[5], Some(1)),
    (0x60, 1, &[], None),
    (0x61, 3, &[], None),
    (0x63, 5, &[1], None),
];

#[test]
fn every_item_packet_is_listed_once_and_holds_no_item() {
    assert_eq!(CLIENT_PACKETS.len() + WITHOUT_GUID.len(), FIELDS.len());
    for (opcode, length, guids, skill) in FIELDS {
        let packet = vec![opcode; length];
        let known = check(&packet).unwrap().unwrap_or_else(|| panic!("{opcode:#x}"));
        assert_eq!((known.opcode, known.length), (opcode, length));
        assert_eq!(known.carries == Carries::Skill, skill.is_some(), "{opcode:#x}");
        assert_eq!(WITHOUT_GUID.iter().any(|p| p.opcode == opcode), guids.is_empty(), "{opcode:#x}");
        assert!(guids.iter().all(|g| g + 4 <= length));
    }
}

/// The skill number belongs to the `world` crate: it is reported, and the packet stays as it is.
#[test]
fn skill_packets_are_reported_and_not_changed() {
    for (packet, guid) in [([0x3C, 0xAD, 0x01, 0, 0], [7, 0, 0, 0]), ([0x51, 0xAD, 0x81, 3, 0], [0xFF; 4])] {
        let packet = [&packet[..], &guid[..]].concat();
        let before = packet.clone();
        assert_eq!(check(&packet).unwrap().map(|p| p.carries), Some(Carries::Skill));
        assert_eq!(packet, before);
    }
}

#[test]
fn wrong_lengths_and_other_packets() {
    for (opcode, length, ..) in FIELDS {
        for wrong in [1, length - 1, length + 1].into_iter().filter(|n| *n != length && *n > 0) {
            assert_eq!(check(&vec![opcode; wrong]), Err(Error::BadLength { said: length, is: wrong }));
        }
    }
    assert_eq!(check(&[]), Ok(None));
    assert_eq!(check(&[0x01, 0, 0, 0, 0]), Ok(None));
    assert_eq!(check(&[0x6D; 13]), Ok(None));
}
