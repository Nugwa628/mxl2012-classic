//! The [`Translator`] of one game.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::BTreeMap;
use std::sync::Arc;

use d2_gs::d2gs_messages::{FrameLen, c2s_frame_len, s2c_frame_len_for_profile};
use d2_tables::DataProfile;
use xplay_core::abi::{PAGES_HEADER, Reason, WARLOCK_CHANNEL};
use xplay_core::stash::{Purse, StashItems, is_synthetic};
use xplay_core::translate::{Fault, ItemTranslator, ModChannel, Output, ServerMessage, Skipped, Translator};

use crate::rules::{Family, Rule, client_rule, server_rule};
use crate::tables::Tables;
use crate::units::Units;
use crate::{check, engine, monsters, plain, skills, states, stats, warlock, wire};

/// What the join ticket says; the engine's own 0x68 is made anew from it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Join {
    pub token: u32,
    pub game_id: u16,
    /// In the realm's numbers.
    pub class_id: u8,
    /// Filled up with zeros.
    pub name: [u8; 16],
}

/// What was left out, by direction, message id and reason.
#[derive(Debug, Default)]
pub(crate) struct Counts(BTreeMap<(bool, u8, &'static str), u64>);

impl Counts {
    fn add(&mut self, from_server: bool, id: u8, why: &'static str) {
        let count = self.0.entry((from_server, id, why)).or_default();
        *count = count.saturating_add(1);
    }
}

/// What a translating function works with.
pub(crate) struct Cx<'a> {
    pub tables: &'a Tables,
    pub units: &'a mut Units,
    pub join: &'a Join,
    out: &'a mut Output,
    counts: &'a mut Counts,
    from_server: bool,
}

// They are named after where a message goes.
#[allow(clippy::wrong_self_convention)]
impl Cx<'_> {
    /// Hands a 1.14d message to the engine, unless [`check`] knows that the engine would end the game on it.
    pub fn to_engine(&mut self, message: &[u8]) -> Result<(), Fault> {
        match check::wrong(message, self.tables, self.units) {
            Some(why) => self.skip(message.first().copied().unwrap_or(0), why),
            None => self.out.to_engine.push(message)?,
        }
        Ok(())
    }

    /// Hands a local Warlock channel message (`op`, then `payload`) to the engine after [`check::wrong_mod`].
    pub fn to_engine_mod(&mut self, op: u8, payload: &[u8]) -> Result<(), Fault> {
        if let Some(why) = check::wrong_mod(op, payload, self.tables) {
            self.skip(op, why);
            return Ok(());
        }
        let size = 1 + payload.len();
        let mut frame = Vec::with_capacity(PAGES_HEADER + size);
        frame.push(0xEC);
        frame.extend_from_slice(&WARLOCK_CHANNEL.to_le_bytes());
        frame.extend_from_slice(&(size as u16).to_le_bytes());
        frame.push(op);
        frame.extend_from_slice(payload);
        self.out.to_engine.push(&frame)?;
        Ok(())
    }

    /// Hands a native message to the server.
    pub fn to_server(&mut self, message: &[u8]) -> Result<(), Fault> {
        if c2s_frame_len(message) != FrameLen::Complete(message.len()) {
            return Err(Fault { reason: Reason::Internal, what: "a message to the server of a wrong length" });
        }
        Ok(self.out.to_server.push(message)?)
    }

    /// Counts a message, or a part of one, that is left out. `why` is a fixed text without values.
    pub fn skip(&mut self, id: u8, why: &'static str) {
        self.counts.add(self.from_server, id, why);
    }
}

/// The realm's own events (from 0xE0 on) were cut by net and go nowhere from here.
fn has_its_length(p: &[u8]) -> bool {
    match *p {
        [0xE0..=0xFF, ..] => true,
        // The common sizer waits for 9 bytes, but a hero without skills has only 6.
        [0x94, 0, ..] => p.len() == 6,
        _ => s2c_frame_len_for_profile(p, DataProfile::D2r34Extended) == FrameLen::Complete(p.len()),
    }
}

/// The translation of one game. ffi owns it and calls it from one thread.
pub struct World<I> {
    tables: Arc<Tables>,
    items: I,
    join: Join,
    units: Units,
    counts: Counts,
    connected: bool,
    gold: u32,
    /// `None` until the server told it; the server sends only what is not zero, so gold starts at zero.
    level: Option<u8>,
}

const STAT_LEVEL: u16 = 12;
const STAT_GOLD: u16 = 14;

impl<I: ItemTranslator> World<I> {
    pub fn new(tables: Arc<Tables>, items: I, join: Join) -> Self {
        Self { tables, items, join, units: Units::default(), counts: Counts::default(), connected: false, gold: 0, level: None }
    }

    fn packet(&mut self, p: &[u8], out: &mut Output) -> Result<(), Fault> {
        let id = *p.first().ok_or(Fault::protocol("an empty message"))?;
        let rule = server_rule(id);
        if rule == Rule::Convert(Family::Items) {
            return self.items.item_message(p, out);
        }
        if rule != Rule::Stop && !has_its_length(p) {
            return Err(Fault::protocol("a server message of a wrong length"));
        }
        if let [0x0A, crate::units::ITEM, a, b, c, d, ..] = *p
            && is_synthetic(u32::from_le_bytes([a, b, c, d]))
        {
            return Err(Fault::protocol("a removal of a shared stash item"));
        }
        // What the items hold leaves first, so the wire's order stays.
        if !self.items.may_pass(out)? {
            return Err(Fault { reason: Reason::Internal, what: "the items held another message back" });
        }
        if id == 0x0A && wire::u8_at(p, 1) == Some(crate::units::ITEM) {
            self.items.item_removed(wire::u32_at(p, 2).unwrap_or(0));
        }
        let mut cx = Cx {
            tables: &self.tables,
            units: &mut self.units,
            join: &self.join,
            out,
            counts: &mut self.counts,
            from_server: true,
        };
        match rule {
            Rule::Convert(Family::Connection) if self.connected => cx.skip(id, "a second start of the connection"),
            Rule::Convert(Family::Connection) => {
                self.connected = true;
                cx.to_engine(&[0xAF, 0])?;
            }
            Rule::Convert(Family::States) => states::server(&mut cx, p)?,
            Rule::Convert(Family::Monsters) => monsters::server(&mut cx, p)?,
            Rule::Convert(Family::Skills) => skills::server(&mut cx, p)?,
            Rule::Convert(Family::Stats) => stats::server(&mut cx, p)?,
            Rule::Convert(Family::Warlock) => warlock::server(&mut cx, p)?,
            Rule::Convert(Family::Plain | Family::Items) | Rule::Pass => plain::server(&mut cx, p)?,
            Rule::Drop if id >= 0xE0 => cx.skip(id, "no 1.14d form"),
            Rule::Drop => cx.skip(id, "nothing for 1.14d"),
            Rule::Refuse => cx.skip(id, "not allowed from a realm"),
            Rule::Stop => return Err(Fault::protocol("a server message without a length")),
        }
        self.units.observe_server(p);
        self.observe_purse(p);
        if id == 0xB0 {
            self.units = Units::default();
            (self.gold, self.level) = (0, None);
            self.items.reset();
        }
        Ok(())
    }

    /// The own carried gold and level: `0x19`, `0x1D..=0x1F`, and `0x20` for the own unit.
    fn observe_purse(&mut self, p: &[u8]) {
        let (stat, value) = match p.first() {
            Some(0x19) => {
                self.gold = self.gold.saturating_add(wire::u8_at(p, 1).map_or(0, u32::from));
                return;
            }
            Some(0x1D) => (wire::u16_at(p, 1), wire::u8_at(p, 3).map(u32::from)),
            Some(0x1E) => (wire::u16_at(p, 1), wire::u16_at(p, 3).map(u32::from)),
            Some(0x1F) => (wire::u16_at(p, 1), wire::u32_at(p, 3)),
            Some(0x20) if wire::u32_at(p, 1) == self.units.own => (wire::u16_at(p, 5), wire::u32_at(p, 7)),
            _ => return,
        };
        match (stat, value) {
            (Some(STAT_GOLD), Some(gold)) => self.gold = gold,
            (Some(STAT_LEVEL), Some(level)) => self.level = u8::try_from(level).ok(),
            _ => {}
        }
    }
}

impl<I: ItemTranslator + StashItems> Translator for World<I> {
    fn server_message(&mut self, message: ServerMessage<'_>, out: &mut Output) -> Result<(), Fault> {
        match message {
            ServerMessage::Packet(p) => self.packet(p, out),
            ServerMessage::Mod { channel: ModChannel::WideStates, payload } => {
                if !self.items.may_pass(out)? {
                    return Err(Fault { reason: Reason::Internal, what: "the items held another message back" });
                }
                let mut cx = Cx {
                    tables: &self.tables,
                    units: &mut self.units,
                    join: &self.join,
                    out,
                    counts: &mut self.counts,
                    from_server: true,
                };
                states::wide(&mut cx, payload)
            }
            // ffi has another reader for it. Here only what the items hold leaves first, so an answer comes after its items.
            ServerMessage::Mod {
                channel:
                    ModChannel::PlayerPages
                    | ModChannel::DevMenu
                    | ModChannel::VendorRefresh
                    | ModChannel::BeltRefill
                    | ModChannel::StashSend,
                ..
            }
            | ServerMessage::Stash(_) => {
                if !self.items.may_pass(out)? {
                    return Err(Fault { reason: Reason::Internal, what: "the items held another message back" });
                }
                Ok(())
            }
        }
    }

    fn engine_message(&mut self, message: &[u8], out: &mut Output) -> Result<(), Fault> {
        let mut cx = Cx {
            tables: &self.tables,
            units: &mut self.units,
            join: &self.join,
            out,
            counts: &mut self.counts,
            from_server: false,
        };
        let id = message.first().copied().unwrap_or(0);
        match client_rule(id) {
            _ if c2s_frame_len(message) != FrameLen::Complete(message.len()) => cx.skip(id, "a wrong length"),
            Rule::Pass | Rule::Convert(_) => engine::message(&mut cx, message)?,
            Rule::Drop => cx.skip(id, "the realm has no use for it"),
            Rule::Refuse | Rule::Stop => cx.skip(id, "not allowed on a realm"),
        }
        Ok(())
    }

    fn idle(&mut self, now_ms: u64, out: &mut Output) -> Result<(), Fault> {
        self.items.idle(now_ms, out)
    }

    fn skipped(&self) -> Vec<Skipped> {
        let own = self.counts.0.iter().map(|(&(from_server, id, why), &count)| Skipped { from_server, id, why, count });
        own.chain(self.items.skipped()).collect()
    }

    fn stash_items(&mut self) -> &mut dyn StashItems {
        &mut self.items
    }

    fn purse(&self) -> Option<Purse> {
        self.level.map(|level| Purse { gold: self.gold, level })
    }
}
