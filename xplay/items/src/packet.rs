// SPDX-License-Identifier: AGPL-3.0-or-later
//! The frame of the two item messages: `9C action length component guid(4) bits` and
//! `9D action length component guid(4) owner_type owner_guid(4) bits`.

use crate::error::Error;

pub const ITEM_WORLD: u8 = 0x9C;
pub const ITEM_OWNED: u8 = 0x9D;
/// The largest item message the server sends and 1.14d takes.
pub const LONGEST: usize = 252;
/// The action of 0x9C that puts an item into a container.
pub const PUT_IN_CONTAINER: u8 = 4;
/// The action of a socketed item that follows its parent.
pub const IN_SOCKET: u8 = 0x13;

const UNIT_PLAYER: u8 = 0;
const UNIT_MONSTER: u8 = 1;
const UNIT_ITEM: u8 = 4;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Frame<'a> {
    pub opcode: u8,
    pub action: u8,
    pub component: u8,
    pub guid: u32,
    /// Unit type and guid; of 0x9D only.
    pub owner: Option<(u8, u32)>,
    pub bits: &'a [u8],
}

fn int(b: &[u8]) -> Option<u32> {
    Some(u32::from_le_bytes(b.try_into().ok()?))
}

/// Whether a message is one of the two.
pub fn is_item(packet: &[u8]) -> bool {
    matches!(packet.first(), Some(&(ITEM_WORLD | ITEM_OWNED)))
}

/// The guid a packet names, even if the rest of it is wrong.
pub(crate) fn guid_of(packet: &[u8]) -> Option<u32> {
    int(packet.get(4..8)?)
}

impl<'a> Frame<'a> {
    /// Takes a whole packet apart and refuses what makes the 1.14d client stop or free an item twice.
    pub fn parse(packet: &'a [u8]) -> Result<Self, Error> {
        let short = Error::BadLength { said: packet.get(2).copied().unwrap_or(0).into(), is: packet.len() };
        let &[opcode, action, length, component, ..] = packet else { return Err(short) };
        if !is_item(packet) {
            return Err(Error::BadOpcode(opcode));
        }
        if usize::from(length) != packet.len() {
            return Err(short);
        }
        if packet.len() > LONGEST {
            return Err(Error::TooLong(packet.len()));
        }
        let guid = guid_of(packet).ok_or(short.clone())?;
        let (owner, start) = if opcode == ITEM_OWNED {
            let owner = packet.get(8).copied().zip(packet.get(9..13).and_then(int)).ok_or(short.clone())?;
            (Some(owner), 13)
        } else {
            (None, 8)
        };
        let known = match opcode {
            ITEM_WORLD => matches!(action, 0..=4 | 0x0A..=0x10 | 0x12),
            _ => matches!(action, 5..=9 | 0x11 | 0x13..=0x17),
        };
        if !known {
            return Err(Error::BadAction { opcode, action });
        }
        if guid == u32::MAX {
            return Err(Error::BadGuid);
        }
        match owner {
            None | Some((UNIT_PLAYER | UNIT_MONSTER, _)) => {}
            Some((UNIT_ITEM, parent)) if parent != guid && matches!(action, 5 | IN_SOCKET) => {}
            Some(_) => return Err(Error::BadOwner),
        }
        Ok(Self { opcode, action, component, guid, owner, bits: packet.get(start..).ok_or(short)? })
    }

    /// The parent of a socketed item that follows it.
    pub fn socket_parent(&self) -> Option<u32> {
        self.owner.filter(|o| self.action == IN_SOCKET && o.0 == UNIT_ITEM).map(|o| o.1)
    }

    /// The single packets that take an item out of a container, off the body or out of a shop.
    pub(crate) fn takes_away(&self) -> bool {
        matches!((self.opcode, self.action), (ITEM_OWNED, 5 | 8) | (ITEM_WORLD, 0x0C))
    }

    pub fn encode(&self) -> Result<Vec<u8>, Error> {
        let length = self.bits.len() + if self.owner.is_some() { 13 } else { 8 };
        let said = u8::try_from(length).ok().filter(|_| length <= LONGEST).ok_or(Error::TooLong(length))?;
        let mut out = Vec::with_capacity(length);
        out.extend([self.opcode, self.action, said, self.component]);
        out.extend(self.guid.to_le_bytes());
        if let Some((kind, guid)) = self.owner {
            out.push(kind);
            out.extend(guid.to_le_bytes());
        }
        out.extend(self.bits);
        Ok(out)
    }
}
