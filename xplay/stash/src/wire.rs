//! The engine's side: `StashWire`'s commands and answers, and which of the engine's messages name an item.
// SPDX-License-Identifier: AGPL-3.0-or-later

use xplay_core::abi::STASHSEND_CHANNEL;
use xplay_core::stash::{SHARED_PAGES, is_synthetic};

pub(crate) const TAB_PERSONAL: u8 = 0;
pub(crate) const TAB_SHARED: u8 = 1;
const TABS: u8 = 7;

/// The most that `kStack` can say.
pub(crate) const MOST_STACKED: u8 = 99;

pub(crate) const PAGE_BAG: u32 = 0;
pub(crate) const PAGE_PERSONAL: u32 = 4;
pub(crate) const PAGE_SHARED: u32 = 5;

const BUTTON: u8 = 0x4F;
const CLOSE_STASH: u16 = 0x12;
const PLAYER: u8 = 0;
const ITEM: u8 = 4;
/// The player's "I can't do that".
const SOUND_CANNOT: u16 = 0x13;

/// The numbers of `StashWire::Text` that a realm needs.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u16)]
pub(crate) enum Text {
    None = 0,
    OtherTables = 3,
    NotShown = 6,
    Cube = 8,
    PageFull = 10,
    BagFull = 11,
    NoCube = 13,
    StackFull = 14,
    NoStack = 15,
    LeftOver = 16,
    GoldFull = 19,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) struct Place {
    pub(crate) tab: u8,
    pub(crate) page: u8,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Target {
    Pointer,
    Bag,
    Cube,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Command {
    OpenTab(Place),
    MoveItem(u32),
    /// `count` is 1, 3 or 255 for as many as fit.
    TakeStack {
        number: u16,
        count: u8,
        target: Target,
    },
    PutOnStack,
    StoreAll,
    GoldIn(u32),
    GoldOut(u32),
    /// One of ours that says nothing.
    Broken,
}

pub(crate) fn u16_at(p: &[u8], at: usize) -> Option<u16> {
    Some(u16::from_le_bytes(p.get(at..at.checked_add(2)?)?.try_into().ok()?))
}

pub(crate) fn u32_at(p: &[u8], at: usize) -> Option<u32> {
    Some(u32::from_le_bytes(p.get(at..at.checked_add(4)?)?.try_into().ok()?))
}

fn button(packet: &[u8]) -> Option<u16> {
    if packet.first() == Some(&BUTTON) && packet.len() == 7 { u16_at(packet, 1) } else { None }
}

pub(crate) fn closes_stash(packet: &[u8]) -> bool {
    button(packet) == Some(CLOSE_STASH)
}

/// One of the bigger stash's commands. `kCmdFillQuiver` is none: it is not of the stash.
pub(crate) fn command(packet: &[u8]) -> Option<Command> {
    let number = button(packet)?;
    let bits = u32::from(u16_at(packet, 3)?) << 16 | u32::from(u16_at(packet, 5)?);
    let [b0, b1, b2, b3] = bits.to_le_bytes();
    let command = match number {
        0x100 => {
            let pages = if b0 == TAB_SHARED { SHARED_PAGES as u32 } else { 1 };
            if b0 < TABS && bits >> 8 < pages { Command::OpenTab(Place { tab: b0, page: b1 }) } else { Command::Broken }
        }
        0x101 => Command::MoveItem(bits),
        0x102 => {
            let target = match b3 {
                0 if b2 == 1 => Some(Target::Pointer),
                1 => Some(Target::Bag),
                2 => Some(Target::Cube),
                _ => None,
            };
            match target {
                Some(target) if matches!(b2, 1 | 3 | 255) => {
                    Command::TakeStack { number: u16::from_le_bytes([b0, b1]), count: b2, target }
                }
                _ => Command::Broken,
            }
        }
        0x103 if bits == 0 => Command::PutOnStack,
        0x104 if bits == 0 => Command::StoreAll,
        0x103 | 0x104 => Command::Broken,
        0x105 => Command::GoldIn(bits),
        0x106 => Command::GoldOut(bits),
        _ => return None,
    };
    Some(command)
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) struct Drop {
    pub(crate) guid: u32,
    pub(crate) x: u32,
    pub(crate) y: u32,
    pub(crate) page: u32,
}

impl Drop {
    /// The cell, if any grid has it.
    pub(crate) fn cell(&self) -> Option<(u8, u8)> {
        Some((u8::try_from(self.x).ok()?, u8::try_from(self.y).ok()?))
    }

    pub(crate) fn encode(&self) -> Vec<u8> {
        let words = [self.guid, self.x, self.y, self.page];
        std::iter::once(0x18).chain(words.into_iter().flat_map(u32::to_le_bytes)).collect()
    }
}

pub(crate) fn drop_item(packet: &[u8]) -> Option<Drop> {
    if packet.first() != Some(&0x18) || packet.len() != 17 {
        return None;
    }
    Some(Drop { guid: u32_at(packet, 1)?, x: u32_at(packet, 5)?, y: u32_at(packet, 9)?, page: u32_at(packet, 13)? })
}

pub(crate) fn pick_item(packet: &[u8]) -> Option<u32> {
    if packet.first() == Some(&0x19) && packet.len() == 5 { u32_at(packet, 1) } else { None }
}

/// Whether a message for the server has the guid of a shared item where it names a unit.
pub(crate) fn names_synthetic(packet: &[u8]) -> bool {
    let (offsets, none_is_allowed): (&[usize], bool) = match packet.first() {
        Some(0x17..=0x1B | 0x1D | 0x1E | 0x20 | 0x22..=0x24 | 0x26 | 0x37 | 0x3E | 0x4C | 0x63) => (&[1], false),
        Some(0x1F | 0x21 | 0x25 | 0x27..=0x2A) => (&[1, 5], false),
        Some(0x32 | 0x33) => (&[1, 5], false),
        // The unit's type comes first.
        Some(0x02 | 0x04 | 0x06 | 0x07 | 0x09 | 0x0A | 0x0D | 0x0E | 0x10 | 0x11 | 0x13 | 0x16 | 0x4B) => (&[5], false),
        // -1 stands for no item.
        Some(0x35) => (&[1, 5], true),
        Some(0x38 | 0x44) => (&[5, 9], true),
        Some(0x3C | 0x51) => (&[5], true),
        _ => (&[], false),
    };
    let named = offsets.iter().filter_map(|&at| u32_at(packet, at));
    named.into_iter().any(|guid| is_synthetic(guid) && !(none_is_allowed && guid == u32::MAX))
}

/// Whether a message asks the server to put a real item on the cursor.
pub(crate) fn fills_cursor(packet: &[u8]) -> bool {
    match packet.first() {
        Some(0x16) => u32_at(packet, 9) != Some(0),
        Some(0x19 | 0x1C | 0x22 | 0x24 | 0x61) => true,
        _ => false,
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Answer {
    State { place: Place, reason: Text, gold: u32 },
    Stack { number: u16, count: u8 },
    Gold(u32),
    Message(Text, u32),
}

impl Answer {
    pub(crate) fn encode(self) -> Vec<u8> {
        let (kind, place, count, number, text, value) = match self {
            Self::State { place, reason, gold } => (0, place, 0, 0, reason, gold),
            Self::Stack { number, count } => (1, NOWHERE, count, number, Text::None, 0),
            Self::Gold(gold) => (2, NOWHERE, 0, 0, Text::None, gold),
            Self::Message(text, value) => (3, NOWHERE, 0, 0, text, value),
        };
        let ([n0, n1], [t0, t1], [v0, v1, v2, v3]) = (number.to_le_bytes(), (text as u16).to_le_bytes(), value.to_le_bytes());
        vec![0x2B, kind, place.tab, place.page, count, 0, n0, n1, t0, t1, v0, v1, v2, v3, 0, 0]
    }
}

const NOWHERE: Place = Place { tab: TAB_PERSONAL, page: 0 };

/// Takes the item off the cursor and frees it.
pub(crate) fn empty_hand(player: u32) -> Vec<u8> {
    unit_frame(0x42, PLAYER, player)
}

pub(crate) fn remove_item(guid: u32) -> Vec<u8> {
    unit_frame(0x0A, ITEM, guid)
}

pub(crate) fn cannot(player: u32) -> Vec<u8> {
    let mut frame = unit_frame(0x2C, PLAYER, player);
    frame.extend(SOUND_CANNOT.to_le_bytes());
    frame
}

fn unit_frame(id: u8, kind: u8, guid: u32) -> Vec<u8> {
    [id, kind].into_iter().chain(guid.to_le_bytes()).collect()
}

/// A line of the game's own in the chat, for what `StashWire` has no text for.
pub(crate) fn notice(text: &str) -> Vec<u8> {
    let head = [0x26, 4, 0, 2, 0, 0, 0, 0, 4, 0, 0];
    head.into_iter().chain(text.bytes()).chain([0]).collect()
}

/// A payload on the engine's `stash-send` channel, at most 224 bytes.
pub(crate) fn send_frame(payload: &[u8]) -> Option<Vec<u8>> {
    let length = u16::try_from(payload.len()).ok()?;
    let head = [STASHSEND_CHANNEL.to_le_bytes(), length.to_le_bytes()];
    Some(std::iter::once(0xEC).chain(head.into_iter().flatten()).chain(payload.iter().copied()).collect())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn pressed(number: u16, bits: u32) -> Vec<u8> {
        let halves = [number, (bits >> 16) as u16, bits as u16];
        std::iter::once(0x4F).chain(halves.into_iter().flat_map(u16::to_le_bytes)).collect()
    }

    #[test]
    fn commands_read_as_stash_wire_packs_them() {
        let read = |number, bits| command(&pressed(number, bits));
        assert_eq!(read(0x100, 1 | 4 << 8), Some(Command::OpenTab(Place { tab: 1, page: 4 })));
        assert_eq!(read(0x101, 0xFF02_0304), Some(Command::MoveItem(0xFF02_0304)));
        let three = Command::TakeStack { number: 0x1234, count: 3, target: Target::Bag };
        assert_eq!(read(0x102, 0x1234 | 3 << 16 | 1 << 24), Some(three));
        assert_eq!((read(0x103, 0), read(0x104, 0)), (Some(Command::PutOnStack), Some(Command::StoreAll)));
        assert_eq!((read(0x105, 70_000), read(0x106, 1)), (Some(Command::GoldIn(70_000)), Some(Command::GoldOut(1))));
        for (number, bits) in [(0x100, 7), (0x100, 1 | 5 << 8), (0x100, 1 << 8), (0x102, 3 << 16), (0x102, 1 << 16 | 3 << 24)] {
            assert_eq!(read(number, bits), Some(Command::Broken), "{number:#x} {bits:#x}");
        }
        assert_eq!((read(0x102, 2 << 16 | 1 << 24), read(0x103, 1)), (Some(Command::Broken), Some(Command::Broken)));
        assert_eq!((read(0x107, 1), read(0x12, 0), command(&[0x4F, 0, 1])), (None, None, None));
        assert!(closes_stash(&pressed(0x12, 0)) && !closes_stash(&pressed(0x13, 0)));
    }

    #[test]
    fn answers_have_stash_wires_bytes() {
        let state = Answer::State { place: Place { tab: 1, page: 3 }, reason: Text::OtherTables, gold: 0x0102_0304 };
        assert_eq!(state.encode(), [0x2B, 0, 1, 3, 0, 0, 0, 0, 3, 0, 4, 3, 2, 1, 0, 0]);
        let stack = Answer::Stack { number: 0x0201, count: 99 };
        assert_eq!(stack.encode(), [0x2B, 1, 0, 0, 99, 0, 1, 2, 0, 0, 0, 0, 0, 0, 0, 0]);
        assert_eq!(Answer::Gold(5).encode(), [0x2B, 2, 0, 0, 0, 0, 0, 0, 0, 0, 5, 0, 0, 0, 0, 0]);
        assert_eq!(Answer::Message(Text::LeftOver, 2).encode(), [0x2B, 3, 0, 0, 0, 0, 0, 0, 16, 0, 2, 0, 0, 0, 0, 0]);
    }

    #[test]
    fn every_message_with_an_items_guid_is_looked_at() {
        let shared = 0xFF01_0203u32.to_le_bytes();
        // Opcode, length and where the guids are: the table in items/src/reverse.rs, and the skills on a unit.
        let messages: [(u8, usize, &[usize]); 44] = [
            (0x02, 9, &[5]),
            (0x04, 9, &[5]),
            (0x06, 9, &[5]),
            (0x07, 9, &[5]),
            (0x09, 9, &[5]),
            (0x0A, 9, &[5]),
            (0x0D, 9, &[5]),
            (0x0E, 9, &[5]),
            (0x10, 9, &[5]),
            (0x11, 9, &[5]),
            (0x13, 9, &[5]),
            (0x16, 13, &[5]),
            (0x17, 5, &[1]),
            (0x18, 17, &[1]),
            (0x19, 5, &[1]),
            (0x1A, 9, &[1]),
            (0x1B, 9, &[1]),
            (0x1D, 9, &[1]),
            (0x1E, 9, &[1]),
            (0x1F, 17, &[1, 5]),
            (0x20, 13, &[1]),
            (0x21, 9, &[1, 5]),
            (0x22, 5, &[1]),
            (0x23, 9, &[1]),
            (0x24, 5, &[1]),
            (0x25, 9, &[1, 5]),
            (0x26, 13, &[1]),
            (0x27, 9, &[1, 5]),
            (0x28, 9, &[1, 5]),
            (0x29, 9, &[1, 5]),
            (0x2A, 9, &[1, 5]),
            (0x32, 17, &[5]),
            (0x33, 17, &[5]),
            (0x35, 17, &[5]),
            (0x37, 5, &[1]),
            (0x38, 13, &[9]),
            (0x3C, 9, &[5]),
            (0x3E, 5, &[1]),
            (0x44, 17, &[9]),
            (0x4B, 9, &[5]),
            (0x4C, 5, &[1]),
            (0x51, 9, &[5]),
            (0x63, 5, &[1]),
            (0x18, 17, &[1]),
        ];
        for (opcode, length, offsets) in messages {
            let mut plain = vec![0; length];
            plain[0] = opcode;
            assert!(!names_synthetic(&plain));
            for &at in offsets {
                let mut packet = plain.clone();
                packet[at..at + 4].copy_from_slice(&shared);
                assert!(names_synthetic(&packet), "{opcode:#x} at {at}");
            }
        }
        // No item grants the skill.
        assert!(!names_synthetic(&[0x3C, 1, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF]));
        // Gold is no guid.
        assert!(!names_synthetic(&pressed(0x14, 0xFF01_0203)));
    }

    #[test]
    fn frames_have_the_length_the_engine_expects() {
        assert_eq!(empty_hand(0x0102_0304), [0x42, 0, 4, 3, 2, 1]);
        assert_eq!(remove_item(0xFF01_0203), [0x0A, 4, 3, 2, 1, 0xFF]);
        assert_eq!(cannot(1), [0x2C, 0, 1, 0, 0, 0, 0x13, 0]);
        assert_eq!(notice("ab"), [0x26, 4, 0, 2, 0, 0, 0, 0, 4, 0, 0, b'a', b'b', 0]);
        assert_eq!(send_frame(&[1, 2]).unwrap(), [0xEC, 11, 0, 2, 0, 1, 2]);
        let drop = Drop { guid: 7, x: 1, y: 2, page: 5 };
        assert_eq!(drop_item(&drop.encode()), Some(drop));
    }
}
