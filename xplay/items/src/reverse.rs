// SPDX-License-Identifier: AGPL-3.0-or-later
//! Client packets that concern items, on their way to the realm.
//!
//! None of them carries an item's contents, a stat, an item code or a text number. The realm finds the item by its
//! guid and acts on its own record, so nothing 1.14d shows can get into an item. Two carry a skill number next to
//! the guid of the item that grants it; that number moves.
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
//! | 0x3C select skill | skill (16 bits), hand, guid of the granting item or -1 | skill moves |
//! | 0x44 anvil | player, anvil, guid, state | as it is |
//! | 0x4F button | button, two halves of a number (gold) | as it is |
//! | 0x50 drop gold | player, amount | as it is |
//! | 0x51 bind skill key | skill (15 bits) and hand, key, guid of the granting item or -1 | skill moves |
//! | 0x61 mercenary's item | body location | as it is |
//!
//! 0x3C and 0x51 name a skill even without an item (guid -1), so this is the one place that moves their number.
//! The prices in 0x32 and 0x33 are what the client showed; the realm works out its own.

use crate::error::Error;
use crate::maps;

/// What a client packet about items holds beside its opcode.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Carries {
    /// Guids, places, amounts and choices: the same on both sides.
    Numbers,
    /// A skill number in the low bits (`mask`) of the 16 bits behind the opcode.
    Skill { mask: u16 },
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

/// Every client packet that concerns items; the table above in code.
pub const CLIENT_PACKETS: [ClientPacket; 34] = [
    numbers(0x13, 9),
    numbers(0x16, 13),
    numbers(0x17, 5),
    numbers(0x18, 17),
    numbers(0x19, 5),
    numbers(0x1A, 9),
    numbers(0x1B, 9),
    numbers(0x1C, 3),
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
    numbers(0x34, 5),
    numbers(0x35, 17),
    numbers(0x37, 5),
    numbers(0x38, 13),
    ClientPacket { opcode: 0x3C, length: 9, carries: Carries::Skill { mask: 0xFFFF } },
    numbers(0x3E, 5),
    numbers(0x44, 17),
    numbers(0x4C, 5),
    ClientPacket { opcode: 0x51, length: 9, carries: Carries::Skill { mask: 0x7FFF } },
    numbers(0x63, 5),
];

/// Item packets without a guid: the realm knows the item from the place or amount.
pub const WITHOUT_GUID: [ClientPacket; 3] = [numbers(0x4F, 7), numbers(0x50, 9), numbers(0x61, 3)];

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Command {
    /// Not about items; nothing was looked at.
    Other,
    /// Goes to the realm as it is.
    Same,
    /// Goes to the realm in this form.
    Changed(Vec<u8>),
}

/// The realm's form of a client packet.
pub fn to_native(packet: &[u8]) -> Result<Command, Error> {
    let Some(&opcode) = packet.first() else { return Ok(Command::Other) };
    let Some(known) = CLIENT_PACKETS.iter().chain(&WITHOUT_GUID).find(|p| p.opcode == opcode) else {
        return Ok(Command::Other);
    };
    if packet.len() != known.length {
        return Err(Error::BadLength { said: known.length, is: packet.len() });
    }
    let (Carries::Skill { mask }, &[_, low, high, ..]) = (known.carries, packet) else { return Ok(Command::Same) };
    let field = u16::from_le_bytes([low, high]);
    let skill = field & mask;
    // All bits set is "no skill" (0xFFFF clears a key).
    if field == u16::MAX {
        return Ok(Command::Same);
    }
    let native = maps::SKILLS.to_native(skill.into()).and_then(|s| u16::try_from(s).ok()).filter(|s| s & !mask == 0);
    let native = native.ok_or(Error::Skill(skill.into()))?;
    if native == skill {
        return Ok(Command::Same);
    }
    let mut out = packet.to_vec();
    out.splice(1..3, (field & !mask | native).to_le_bytes());
    Ok(Command::Changed(out))
}
