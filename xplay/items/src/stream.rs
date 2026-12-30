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
//! - A parent that is being removed is not held: its name is known from before. When it leaves a mercenary or a body, its
//!   runes still follow; they go through one by one.
//! - Nor is one with a known name in the single packets that take an item out of a container, off the body or out of a shop.
//!
//! # An item that can't be translated
//! [`Output::Refused`] says why and carries what 1.14d gets instead. That is a stand-in in 1.14d's own short form,
//! which keeps the item's id, place and base but no stats or name (1.14d shows an unidentified low quality base), so the
//! item still takes up its cells and can still be moved, removed or sold; the realm acts on its own record. Where not even that is possible (a broken
//! frame, an unknown base, an action or a place on which 1.14d stops), the packet is left out.
//!
//! Most actions only move an item that 1.14d already has. A stand-in therefore carries the flag that makes 1.14d build the
//! item from the packet, and so does the first packet after it that can be translated and whose action looks at the flag.
//! Without it the stand-in would stay for good, and the client would end the game on a runeword flag for an item without a
//! name. What was in the item's sockets is gone from 1.14d's view until the realm sends it again.
//!
//! # Bounds
//! At most [`MOST_HELD`] packets are held, [`MOST_SHADOWS`] shadow records kept and as many stand-ins remembered; the longest
//! unused one goes first.

use std::collections::{BTreeMap, HashMap};

use crate::codec::{self, Full, Item, flag, quality};
use crate::convert;
use crate::error::{Error, Event};
use crate::packet::{Effect, Frame, guid_of, is_item};
use crate::tables::{LegacyTables, Side, item_flag};

pub const MOST_HELD: usize = 64;
pub const MOST_SHADOWS: usize = 16384;

/// What the client gets, in order.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Output {
    /// A packet for 1.14d, with everything it shows differently.
    Item { guid: u32, packet: Vec<u8>, events: Vec<Event> },
    /// The item could not be translated; see the module documentation for `stand_in`.
    Refused { opcode: u8, guid: Option<u32>, reason: Error, stand_in: Option<Vec<u8>>, events: Vec<Event> },
    /// The place of a pushed packet that is not an item message. It goes on unchanged, here.
    Foreign,
}

/// What a runeword's name depends on beside its runes. Another one of these is another item to the server's rule.
#[derive(Clone, Copy, PartialEq, Eq)]
struct Base {
    code: [u8; 4],
    quality: u32,
    n_socketed: u32,
    sockets: Option<u32>,
}

impl Base {
    fn of(full: &Full) -> Self {
        let sockets = full.sockets.or(full.hidden_sockets);
        Self { code: full.code, quality: full.quality, n_socketed: full.n_socketed, sockets }
    }
}

struct Name {
    base: Base,
    text: u16,
}

struct Shadow {
    packet: Box<[u8]>,
    name: Option<Name>,
    used: u64,
}

/// Item ids, at most [`MOST_SHADOWS`], and when each was last added.
#[derive(Default)]
struct Recent {
    added: HashMap<u32, u64>,
    by_time: BTreeMap<u64, u32>,
    clock: u64,
}

impl Recent {
    fn add(&mut self, guid: u32) {
        self.remove(guid);
        self.clock += 1;
        self.added.insert(guid, self.clock);
        self.by_time.insert(self.clock, guid);
        if self.added.len() > MOST_SHADOWS
            && let Some((_, oldest)) = self.by_time.pop_first()
        {
            self.added.remove(&oldest);
        }
    }

    fn remove(&mut self, guid: u32) {
        if let Some(time) = self.added.remove(&guid) {
            self.by_time.remove(&time);
        }
    }

    fn has(&self, guid: u32) -> bool {
        self.added.contains_key(&guid)
    }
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
    /// Items of which 1.14d has a stand-in.
    stood_in: Recent,
}

impl Translator {
    pub fn new(tables: LegacyTables) -> Self {
        Self { tables, shadows: HashMap::new(), by_use: BTreeMap::new(), clock: 0, held: None, stood_in: Recent::default() }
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
        self.stood_in = Recent::default();
    }

    /// The unit is gone, or its id may now be another item's.
    pub fn forget(&mut self, guid: u32) {
        self.stood_in.remove(guid);
        if let Some(shadow) = self.shadows.remove(&guid) {
            self.by_use.remove(&shadow.used);
        }
    }

    /// The realm's last readable packet about the item, byte for byte.
    pub fn native_packet(&self, guid: u32) -> Option<&[u8]> {
        self.shadows.get(&guid).map(|s| &*s.packet)
    }

    /// The realm's own record of an item: the bits it sent. It is the only source of a native item. `None` means that the
    /// item isn't known (any more) and what names it has to be refused; the 1.14d form is lossy and never a substitute.
    pub fn native_record(&self, guid: u32) -> Option<&[u8]> {
        self.native_packet(guid).and_then(|p| Frame::parse(p).ok()).map(|f| f.bits)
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
                let opcode = packet.first().copied().unwrap_or(0);
                out.push(Output::Refused { opcode, guid: guid_of(packet), reason, stand_in: None, events: Vec::new() });
                return;
            }
        };
        // Before anything is remembered: this packet may be about an item that is held.
        if !self.held.as_ref().is_some_and(|held| held.expects(&frame)) {
            self.flush(out);
        }
        let item = codec::read_wire(frame.bits, self.tables.view(Side::Native));
        let mut part = Part { packet: packet.into(), item, events: Vec::new() };
        if part.item.is_ok() {
            self.remember(frame.guid, packet, &mut part);
        }
        if let Some(mut held) = self.held.take() {
            held.add(part, &self.tables);
            if held.owed.is_empty() || held.parts.len() >= MOST_HELD {
                self.release(held, out);
            } else {
                self.held = Some(held);
            }
            return;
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

    /// Keeps the packet as the item's shadow. A name survives only on a runeword of the same [`Base`].
    fn remember(&mut self, guid: u32, packet: &[u8], part: &mut Part) {
        let base = part.runeword().and_then(Item::full).map(Base::of);
        self.clock += 1;
        let used = self.clock;
        let old = self.shadows.remove(&guid);
        if let Some(old) = &old {
            self.by_use.remove(&old.used);
        }
        let name = old.and_then(|s| s.name).filter(|n| Some(n.base) == base);
        self.shadows.insert(guid, Shadow { packet: packet.into(), name, used });
        self.by_use.insert(used, guid);
        while self.shadows.len() > MOST_SHADOWS {
            let Some((_, oldest)) = self.by_use.pop_first() else { break };
            self.shadows.remove(&oldest);
            part.events.push(Event::ShadowEvicted { guid: oldest });
        }
    }

    fn known_name(&self, guid: u32) -> Option<u16> {
        self.shadows.get(&guid)?.name.as_ref().map(|name| name.text)
    }

    fn wants_runes(&self, frame: &Frame, part: &Part) -> bool {
        let Some(item) = part.runeword() else { return false };
        if frame.takes_away() && self.known_name(frame.guid).is_some() {
            return false;
        }
        let holds = self.tables.view(Side::Native).item(item.code()).is_some_and(|r| r.is(item_flag::HAS_INVENTORY));
        item.n_socketed() > 0 && item.flags & flag::REMOVED == 0 && holds
    }

    fn release(&mut self, held: Held, out: &mut Vec<Output>) {
        for at in 0..held.parts.len() {
            let Some(text) = held.parts.get(at).map(|part| self.name(part, &held.parts)) else { return };
            let Some(part) = held.parts.get(at) else { return };
            let made = self.translate(part, text);
            out.push(made);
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
            return self.known_name(guid);
        }
        let text = find_name(&self.tables, item, &runes);
        if let Some(shadow) = self.shadows.get_mut(&guid) {
            shadow.name = text.map(|text| Name { base: Base::of(full), text });
        }
        text
    }

    fn translate(&mut self, part: &Part, text: Option<u16>) -> Output {
        let mut events = part.events.clone();
        let (native, legacy) = (self.tables.view(Side::Native), self.tables.view(Side::Legacy));
        let frame = match Frame::parse(&part.packet) {
            Ok(frame) => frame,
            Err(reason) => {
                let opcode = part.packet.first().copied().unwrap_or(0);
                return Output::Refused { opcode, guid: guid_of(&part.packet), reason, stand_in: None, events };
            }
        };
        let kept = events.len();
        let encode = |item: &Item| Frame { bits: &codec::write_wire(item, legacy)?, ..frame }.encode();
        let packet =
            part.item.clone().and_then(|item| convert::to_legacy(&item, &self.tables, text, &mut events)).and_then(|mut item| {
                convert::check_message(&item, &self.tables)?;
                if !frame.takes_place(&item) {
                    return Err(Error::BadPlace);
                }
                let effect = frame.effect(item.flags);
                if effect == Effect::KeepsUnlessReload && self.stood_in.has(frame.guid) {
                    item.flags |= flag::RELOAD;
                }
                Ok((encode(&item)?, effect))
            });
        match packet {
            Ok((packet, effect)) => {
                if effect != Effect::Keeps {
                    self.stood_in.remove(frame.guid);
                }
                Output::Item { guid: frame.guid, packet, events }
            }
            Err(reason) => {
                events.truncate(kept);
                let stand_in = codec::stand_in(frame.bits, native).filter(|item| frame.takes_place(item)).and_then(|mut item| {
                    let effect = frame.effect(item.flags);
                    if effect == Effect::KeepsUnlessReload {
                        item.flags |= flag::RELOAD;
                    }
                    Some((encode(&item).ok()?, effect))
                });
                match stand_in {
                    Some((_, Effect::Removes)) => self.stood_in.remove(frame.guid),
                    Some(_) => self.stood_in.add(frame.guid),
                    None => {}
                }
                let stand_in = stand_in.map(|s| s.0);
                Output::Refused { opcode: frame.opcode, guid: Some(frame.guid), reason, stand_in, events }
            }
        }
    }
}

/// The name of a native runeword with these runes (legacy codes), by the server's rule: no magic or better item, and
/// as many sockets as runes.
pub(crate) fn find_name(tables: &LegacyTables, item: &Item, runes: &[[u8; 4]]) -> Option<u16> {
    let full = item.full()?;
    if (quality::MAGIC..=quality::TEMPERED).contains(&full.quality) {
        return None;
    }
    if full.sockets.or(full.hidden_sockets).is_none_or(|n| n as usize != runes.len()) {
        return None;
    }
    // Text 0 is a speech, not a name: the tables have the row but the strings do not.
    tables.runeword(tables.view(Side::Native).item(full.code)?, runes).filter(|text| *text != 0)
}

impl Held {
    fn expects(&self, frame: &Frame) -> bool {
        let known = |guid| self.parts.iter().any(|p| p.frame().is_some_and(|f| f.guid == guid));
        matches!((self.owed.last(), frame.socket_parent()), (Some((owed, _)), Some(parent)) if *owed == parent)
            && !known(frame.guid)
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
