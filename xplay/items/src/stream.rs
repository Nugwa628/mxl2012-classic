// SPDX-License-Identifier: AGPL-3.0-or-later
//! The item messages of one connection, from the realm to the 1.14d client, in order.
//!
//! The realm does not send a usable name number for a runeword, so the name is worked out from the base and the
//! runes. The runes come right behind their parent. The parent is therefore held until all of them are there, and
//! then all leave in the order they came. Nothing here looks at a clock:
//! - A packet that does not belong to the held item releases what is held first and is then handled itself.
//! - [`Translator::flush`] releases it when no packet follows (the connection ended).
//! - A parent whose runes did not come leaves with the name it had before, or with the blank text and
//!   [`Event::RunewordUnresolved`].
//! - A parent that is being removed never has runes behind it and is not held. Neither is one with a known name in the
//!   single packets that take an item out of a container, off the body or out of a shop.
//!
//! # An item that can't be translated
//! [`Output::Refused`] says why and carries what 1.14d gets instead. That is a stand-in in 1.14d's own short form,
//! which keeps the item's id, place and base but no stats or name (1.14d shows an unidentified low quality base), so the
//! item still takes up its cells and can still be moved, removed or sold; the realm acts on its own record. Where not even that is possible (a broken
//! frame, an unknown base, an action on which 1.14d stops), the packet is left out.
//!
//! # Bounds
//! At most [`MOST_HELD`] packets are held and [`MOST_SHADOWS`] shadow records kept; the longest unused one goes first.

use std::collections::{BTreeMap, HashMap};

use crate::codec::{self, Item, flag, quality};
use crate::convert;
use crate::error::{Error, Event};
use crate::packet::{Frame, guid_of, is_item};
use crate::tables::{LegacyTables, Side, item_flag};

pub const MOST_HELD: usize = 64;
pub const MOST_SHADOWS: usize = 16384;

/// What the client gets, in order.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Output {
    /// A packet for 1.14d, with everything it shows differently.
    Item { guid: u32, packet: Vec<u8>, events: Vec<Event> },
    /// The item could not be translated; see the module documentation for `stand_in`.
    Refused { guid: Option<u32>, reason: Error, stand_in: Option<Vec<u8>>, events: Vec<Event> },
    /// The place of a pushed packet that is not an item message. It goes on unchanged, here.
    Foreign,
}

struct Name {
    code: [u8; 4],
    runes: Vec<[u8; 4]>,
    text: u16,
}

struct Shadow {
    packet: Box<[u8]>,
    name: Option<Name>,
    used: u64,
}

struct Part {
    packet: Box<[u8]>,
    item: Result<Item, Error>,
    events: Vec<Event>,
}

impl Part {
    fn frame(&self) -> Option<Frame<'_>> {
        Frame::parse(&self.packet).ok()
    }

    fn runeword(&self) -> Option<&Item> {
        self.item.as_ref().ok().filter(|i| i.flags & flag::RUNEWORD != 0)
    }
}

/// Held packets, and whose runes are still to come: (parent, how many), the innermost last.
struct Held {
    parts: Vec<Part>,
    owed: Vec<(u32, u32)>,
}

/// One connection's state. Use a new one, or [`Self::reset`], for each game.
pub struct Translator {
    tables: LegacyTables,
    shadows: HashMap<u32, Shadow>,
    by_use: BTreeMap<u64, u32>,
    clock: u64,
    held: Option<Held>,
}

impl Translator {
    pub fn new(tables: LegacyTables) -> Self {
        Self { tables, shadows: HashMap::new(), by_use: BTreeMap::new(), clock: 0, held: None }
    }

    pub fn tables(&self) -> &LegacyTables {
        &self.tables
    }

    /// Forgets the game, held packets included. Call [`Self::flush`] first to get those.
    pub fn reset(&mut self) {
        self.shadows.clear();
        self.by_use.clear();
        self.clock = 0;
        self.held = None;
    }

    /// The unit is gone, or its id may now be another item's.
    pub fn forget(&mut self, guid: u32) {
        if let Some(shadow) = self.shadows.remove(&guid) {
            self.by_use.remove(&shadow.used);
        }
    }

    /// The realm's last packet about the item, byte for byte.
    pub fn native_packet(&self, guid: u32) -> Option<&[u8]> {
        self.shadows.get(&guid).map(|s| &*s.packet)
    }

    /// The realm's own record of an item: the bits it sent. This, never the 1.14d form, is the source of a native item.
    pub fn native_record(&self, guid: u32) -> Option<&[u8]> {
        self.native_packet(guid).and_then(|p| Frame::parse(p).ok()).map(|f| f.bits)
    }

    /// The native record of an item the client names: the realm's own if there is one; only an item the realm never
    /// sent is made from the 1.14d record.
    pub fn native_record_or(&self, guid: u32, legacy: &[u8]) -> Result<Vec<u8>, Error> {
        if let Some(record) = self.native_record(guid) {
            return Ok(record.to_vec());
        }
        let item = codec::read_wire(legacy, self.tables.view(Side::Legacy))?;
        codec::write_wire(&convert::to_native(&item, &self.tables)?, self.tables.view(Side::Native))
    }

    pub fn shadows(&self) -> usize {
        self.shadows.len()
    }

    /// How many packets wait for more.
    pub fn held(&self) -> usize {
        self.held.as_ref().map_or(0, |h| h.parts.len())
    }

    /// Whether the packet is one of those a held parent waits for. Before any other packet [`Self::push`] releases what is held.
    pub fn waits_for(&self, packet: &[u8]) -> bool {
        self.held.as_ref().is_some_and(|held| Frame::parse(packet).is_ok_and(|frame| held.expects(&frame)))
    }

    /// Takes the next packet from the realm and appends what leaves now.
    pub fn push(&mut self, packet: &[u8], out: &mut Vec<Output>) {
        if !is_item(packet) {
            self.flush(out);
            out.push(Output::Foreign);
            return;
        }
        let frame = match Frame::parse(packet) {
            Ok(frame) => frame,
            Err(reason) => {
                self.flush(out);
                out.push(Output::Refused { guid: guid_of(packet), reason, stand_in: None, events: Vec::new() });
                return;
            }
        };
        let item = codec::read_wire(frame.bits, self.tables.view(Side::Native));
        let mut part = Part { packet: packet.into(), item, events: Vec::new() };
        self.remember(frame.guid, packet, &mut part);

        if let Some(mut held) = self.held.take() {
            if held.expects(&frame) {
                held.add(part, &self.tables);
                if held.owed.is_empty() || held.parts.len() >= MOST_HELD {
                    self.release(held, out);
                } else {
                    self.held = Some(held);
                }
                return;
            }
            self.release(held, out);
        }
        if self.wants_runes(&frame, &part) {
            let mut held = Held { parts: Vec::new(), owed: Vec::new() };
            held.add(part, &self.tables);
            self.held = Some(held);
        } else {
            self.release(Held { parts: vec![part], owed: Vec::new() }, out);
        }
    }

    /// Releases what is held although its runes did not all come.
    pub fn flush(&mut self, out: &mut Vec<Output>) {
        if let Some(held) = self.held.take() {
            self.release(held, out);
        }
    }

    /// Keeps the packet as the item's shadow. A name survives only on the same base that is still a runeword.
    fn remember(&mut self, guid: u32, packet: &[u8], part: &mut Part) {
        let code = part.runeword().map(|i| crate::maps::code_to_legacy(i.code()));
        self.clock += 1;
        let used = self.clock;
        let old = self.shadows.remove(&guid);
        if let Some(old) = &old {
            self.by_use.remove(&old.used);
        }
        let name = old.and_then(|s| s.name).filter(|n| Some(n.code) == code);
        self.shadows.insert(guid, Shadow { packet: packet.into(), name, used });
        self.by_use.insert(used, guid);
        while self.shadows.len() > MOST_SHADOWS {
            let Some((_, oldest)) = self.by_use.pop_first() else { break };
            self.shadows.remove(&oldest);
            part.events.push(Event::ShadowEvicted { guid: oldest });
        }
    }

    fn known_name(&self, guid: u32, item: &Item) -> Option<&Name> {
        let name = self.shadows.get(&guid)?.name.as_ref()?;
        (name.runes.len() == item.n_socketed() as usize).then_some(name)
    }

    fn wants_runes(&self, frame: &Frame, part: &Part) -> bool {
        let Some(item) = part.runeword() else { return false };
        if frame.takes_away() && self.known_name(frame.guid, item).is_some() {
            return false;
        }
        let holds = self.tables.view(Side::Native).item(item.code()).is_some_and(|r| r.is(item_flag::HAS_INVENTORY));
        item.n_socketed() > 0 && item.flags & flag::REMOVED == 0 && holds
    }

    fn release(&mut self, held: Held, out: &mut Vec<Output>) {
        for at in 0..held.parts.len() {
            let Some(text) = held.parts.get(at).map(|part| self.name(part, &held.parts)) else { return };
            if let Some(part) = held.parts.get(at) {
                out.push(self.translate(part, text));
            }
        }
    }

    /// The name of a runeword from the runes held behind it, or else the one it had.
    fn name(&mut self, part: &Part, parts: &[Part]) -> Option<u16> {
        let item = part.runeword()?;
        let full = item.full()?;
        let guid = part.frame()?.guid;
        let runes: Vec<_> = parts
            .iter()
            .filter(|p| p.frame().and_then(|f| f.socket_parent()) == Some(guid))
            .filter_map(|p| Some(crate::maps::code_to_legacy(p.item.as_ref().ok()?.code())))
            .collect();
        if runes.len() != full.n_socketed as usize || runes.is_empty() {
            return self.known_name(guid, item).map(|n| n.text);
        }
        let row = self.tables.view(Side::Native).item(full.code)?;
        let text = find_name(&self.tables, item, &runes);
        if let Some(shadow) = self.shadows.get_mut(&guid) {
            shadow.name = text.map(|text| Name { code: row.code, runes, text });
        }
        text
    }

    fn translate(&self, part: &Part, text: Option<u16>) -> Output {
        let mut events = part.events.clone();
        let (native, legacy) = (self.tables.view(Side::Native), self.tables.view(Side::Legacy));
        let frame = match Frame::parse(&part.packet) {
            Ok(frame) => frame,
            Err(reason) => return Output::Refused { guid: guid_of(&part.packet), reason, stand_in: None, events },
        };
        let kept = events.len();
        let packet = part
            .item
            .clone()
            .and_then(|item| convert::to_legacy(&item, &self.tables, text, &mut events))
            .and_then(|item| codec::write_wire(&item, legacy))
            .and_then(|bits| Frame { bits: &bits, ..frame }.encode());
        match packet {
            Ok(packet) => Output::Item { guid: frame.guid, packet, events },
            Err(reason) => {
                events.truncate(kept);
                let stand_in = codec::stand_in(frame.bits, native, legacy).and_then(|bits| Frame { bits: &bits, ..frame }.encode().ok());
                Output::Refused { guid: Some(frame.guid), reason, stand_in, events }
            }
        }
    }
}

/// The name of a native runeword with these runes (legacy codes). The rule leaves out magic and better items and a
/// base whose socket count is not the number of runes.
pub(crate) fn find_name(tables: &LegacyTables, item: &Item, runes: &[[u8; 4]]) -> Option<u16> {
    let full = item.full()?;
    if (quality::MAGIC..=quality::TEMPERED).contains(&full.quality) {
        return None;
    }
    if full.sockets.or(full.hidden_sockets).is_some_and(|n| n as usize != runes.len()) {
        return None;
    }
    // Text 0 is a speech, not a name: the tables have the row but the strings do not.
    tables.runeword(tables.view(Side::Native).item(full.code)?, runes).filter(|text| *text != 0)
}

impl Held {
    fn expects(&self, frame: &Frame) -> bool {
        let known = |guid| self.parts.iter().any(|p| p.frame().is_some_and(|f| f.guid == guid));
        matches!((self.owed.last(), frame.socket_parent()), (Some((owed, _)), Some(parent)) if *owed == parent) && !known(frame.guid)
    }

    /// Takes a packet and works out what is owed next: its own socketed items come before its siblings.
    fn add(&mut self, part: Part, tables: &LegacyTables) {
        if let Some((_, count)) = self.owed.last_mut() {
            *count = count.saturating_sub(1);
        }
        if let (Some(frame), Ok(item)) = (part.frame(), &part.item) {
            let holds = tables.view(Side::Native).item(item.code()).is_some_and(|r| r.is(item_flag::HAS_INVENTORY));
            if holds && item.n_socketed() > 0 {
                self.owed.push((frame.guid, item.n_socketed()));
            }
        }
        self.parts.push(part);
        while self.owed.last().is_some_and(|o| o.1 == 0) {
            self.owed.pop();
        }
    }
}
