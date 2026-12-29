// SPDX-License-Identifier: AGPL-3.0-or-later
//! Client packets that concern items, on their way to the realm.
//!
//! None of them carries an item's contents, a stat, an item code or a text number. The realm finds the item by its
//! guid and acts on its own record, so nothing 1.14d shows can get into an item. All of them go on byte for byte as far
//! as this crate goes. Two carry a skill number next to the guid of the item that grants it: 0x3C and 0x51. This module
//! only reports them ([`Carries::Skill`]); the `world` crate moves the number, also when no item is named.
//!
//! The other client packets of the protocol catalogue name no item, or name it as any unit by type and guid (walk to,
//! skill on). 0x6C uploads a whole hero to a game without a realm; on the realm the hero comes from its own store.
//!
//! | Packet | Carries | Here |
//! | --- | --- | --- |
//! | 0x13 interact | unit type, guid | as it is |
//! | 0x16 pick up | unit type, guid, to cursor | as it is |
//! | 0x17 drop | guid | as it is |
//! | 0x18 into container | guid, x, y, page | as it is |
//! | 0x19 out of container | guid | as it is |
//! | 0x1A equip, 0x1B swap two-handed, 0x1D and 0x1E swap worn | guid, body location | as it is |
//! | 0x1C unequip | body location | as it is |
//! | 0x1F swap with stored | two guids, x, y | as it is |
//! | 0x20 use | guid, x, y | as it is |
//! | 0x21 stack, 0x27 use on item, 0x28 socket, 0x29 scroll to tome, 0x2A into cube | two guids | as it is |
//! | 0x22 unstack, 0x24 out of belt, 0x37 identify gambled, 0x3E ask for stats, 0x4C transmogrify, 0x63 to belt | guid | as it is |
//! | 0x23 into belt | guid, slot | as it is |
//! | 0x25 swap in belt | two guids | as it is |
//! | 0x26 use from belt | guid, on mercenary, 0 | as it is |
//! | 0x32 buy | npc, guid, kind, mode, price | as it is |
//! | 0x33 sell | npc, guid, mode, 0, price | as it is |
//! | 0x34 identify all | npc | as it is |
//! | 0x35 repair | npc, guid, 0, flags | as it is |
//! | 0x38 npc trade | action, npc, guid | as it is |
//! | 0x3C select skill | skill (16 bits), hand, guid of the granting item or -1 | reported, `world` moves the skill |
//! | 0x44 anvil | player, anvil, guid, state | as it is |
//! | 0x4F button | button, two halves of a number (gold) | as it is |
//! | 0x50 drop gold | player, amount | as it is |
//! | 0x51 bind skill key | skill (15 bits) and hand, key, guid of the granting item or -1 | reported, `world` moves the skill |
//! | 0x60 swap weapon sets | nothing | as it is |
//! | 0x61 mercenary's item | body location | as it is |
//!
//! The prices in 0x32 and 0x33 are what the client showed; the realm works out its own.

use crate::error::Error;

/// What a client packet about items holds beside its opcode.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Carries {
    /// Guids, places, amounts and choices: the same on both sides.
    Numbers,
    /// Also a skill number, which the `world` crate converts.
    Skill,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ClientPacket {
    pub opcode: u8,
    pub length: usize,
    pub carries: Carries,
}

const fn numbers(opcode: u8, length: usize) -> ClientPacket {
    ClientPacket { opcode, length, carries: Carries::Numbers }
}

/// The client packets that name an item by its guid. With [`WITHOUT_GUID`], the table above in code.
pub static CLIENT_PACKETS: [ClientPacket; 32] = [
    numbers(0x13, 9),
    numbers(0x16, 13),
    numbers(0x17, 5),
    numbers(0x18, 17),
    numbers(0x19, 5),
    numbers(0x1A, 9),
    numbers(0x1B, 9),
    numbers(0x1D, 9),
    numbers(0x1E, 9),
    numbers(0x1F, 17),
    numbers(0x20, 13),
    numbers(0x21, 9),
    numbers(0x22, 5),
    numbers(0x23, 9),
    numbers(0x24, 5),
    numbers(0x25, 9),
    numbers(0x26, 13),
    numbers(0x27, 9),
    numbers(0x28, 9),
    numbers(0x29, 9),
    numbers(0x2A, 9),
    numbers(0x32, 17),
    numbers(0x33, 17),
    numbers(0x35, 17),
    numbers(0x37, 5),
    numbers(0x38, 13),
    ClientPacket { opcode: 0x3C, length: 9, carries: Carries::Skill },
    numbers(0x3E, 5),
    numbers(0x44, 17),
    numbers(0x4C, 5),
    ClientPacket { opcode: 0x51, length: 9, carries: Carries::Skill },
    numbers(0x63, 5),
];

/// Item packets without the guid of an item: the realm knows the items from the place, the amount or the hero.
pub static WITHOUT_GUID: [ClientPacket; 6] =
    [numbers(0x1C, 3), numbers(0x34, 5), numbers(0x4F, 7), numbers(0x50, 9), numbers(0x60, 1), numbers(0x61, 3)];

/// The entry of a client packet about items, `None` for any other packet. The packet itself goes on unchanged; one of
/// the wrong length is an error and must not go on.
pub fn check(packet: &[u8]) -> Result<Option<&'static ClientPacket>, Error> {
    let known = packet.first().and_then(|op| CLIENT_PACKETS.iter().chain(&WITHOUT_GUID).find(|p| p.opcode == *op));
    match known {
        Some(p) if p.length != packet.len() => Err(Error::BadLength { said: p.length, is: packet.len() }),
        known => Ok(known),
    }
}
