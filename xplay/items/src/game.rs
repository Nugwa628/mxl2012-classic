// SPDX-License-Identifier: AGPL-3.0-or-later
//! [`Translator`] as the realm library's [`ItemTranslator`].
//!
//! # Order
//! The caller asks [`ItemTranslator::may_pass`] before it gives any other message to the engine. What is held then leaves
//! at once, into the same [`Out`], so the answer is always yes and the message keeps its place behind it. Holding the
//! other message back instead would gain nothing: the server puts a runeword and its runes into the queue in one go
//! (`socketed_item_messages`), so when something else comes, the runes are not coming.
//!
//! # Faults
//! Only a message that is not one whole item message is a [`Fault`]: its length byte is what the stream was cut by, so
//! nothing behind it can be trusted either. An item that can't be shown is counted, see [`ItemTranslator::skipped`], and the game
//! goes on.

use std::collections::BTreeMap;

use xplay_core::abi::Reason;
use xplay_core::stash::OwnItem;
use xplay_core::translate::{Fault, ItemTranslator, Output as Out, Skipped};

use crate::error::Error;
use crate::maps;
use crate::packet::{guid_of, is_item, names_synthetic};
use crate::stash::own_item;
use crate::stream::{MOST_SHADOWS, Output, Translator};
use crate::tables::LegacyTables;

/// How long nothing may come before a runeword leaves without its runes.
///
/// The server sends all of them in one dispatch, so only lost data can part them. TCP and QUIC both send again after 1 s
/// at first, then after 2 s more; two losses in a row are covered. Any other message ends the wait before that.
pub const LONGEST_WAIT_MS: u64 = 3000;

/// The items' part of one game's translation.
pub struct Items {
    stream: Translator,
    /// Made, but not handed out yet.
    made: Vec<Output>,
    /// The first [`ItemTranslator::idle`] since the last item message, if something was held then.
    quiet_since: Option<u64>,
    counts: BTreeMap<(u8, &'static str), u64>,
    /// The player's own items by id, as the last message about each said.
    pub(crate) own: BTreeMap<u32, OwnItem>,
    /// Translates shared stash items, apart from the realm's stream.
    pub(crate) shelf: Translator,
}

impl Items {
    pub fn new(tables: LegacyTables) -> Self {
        let shelf = Translator::new(tables.clone());
        let stream = Translator::new(tables);
        Self { stream, made: Vec::new(), quiet_since: None, counts: BTreeMap::new(), own: BTreeMap::new(), shelf }
    }

    pub(crate) fn tables(&self) -> &LegacyTables {
        self.stream.tables()
    }

    fn note_own(&mut self, message: &[u8]) {
        let Some(guid) = guid_of(message) else { return };
        match own_item(self.stream.tables(), message) {
            Some(item) if self.own.len() < MOST_SHADOWS || self.own.contains_key(&guid) => {
                self.own.insert(guid, item);
            }
            _ => {
                self.own.remove(&guid);
            }
        }
    }

    pub(crate) fn count(&mut self, id: u8, why: &'static str) {
        let count = self.counts.entry((id, why)).or_default();
        *count = count.saturating_add(1);
    }

    fn release(&mut self, out: &mut Out) -> Result<(), Fault> {
        self.stream.flush(&mut self.made);
        self.hand_out(out)
    }

    fn hand_out(&mut self, out: &mut Out) -> Result<(), Fault> {
        for made in std::mem::take(&mut self.made) {
            let (id, packet, events) = match made {
                Output::Item { packet, events, .. } => (packet.first().copied().unwrap_or(0), Some(packet), events),
                Output::Refused { opcode, reason, stand_in, events, .. } => {
                    if matches!(reason, Error::BadLength { .. } | Error::BadOpcode(_)) {
                        return Err(Fault::protocol(reason.what()));
                    }
                    self.count(opcode, reason.what());
                    (opcode, stand_in, events)
                }
                Output::Foreign => continue,
            };
            for event in events {
                self.count(id, event.what());
            }
            if let Some(packet) = packet {
                out.to_engine.push(&packet)?;
            }
        }
        Ok(())
    }
}

impl ItemTranslator for Items {
    fn item_message(&mut self, message: &[u8], out: &mut Out) -> Result<(), Fault> {
        if !is_item(message) {
            return Err(Fault { reason: Reason::Internal, what: "another message given to the items" });
        }
        if names_synthetic(message) {
            return Err(Fault::protocol("an item with a synthetic id"));
        }
        self.note_own(message);
        self.quiet_since = None;
        self.stream.push(message, &mut self.made);
        self.hand_out(out)
    }

    /// Always true: what is held goes into `out` first, whole or not, and the other message then follows it.
    fn may_pass(&mut self, out: &mut Out) -> Result<bool, Fault> {
        self.release(out).map(|()| true)
    }

    fn item_removed(&mut self, guid: u32) {
        // 0x0A is another message too. Without an output here, what was held leaves with the next call.
        self.stream.flush(&mut self.made);
        self.stream.forget(guid);
        self.own.remove(&guid);
    }

    fn code_to_native(&self, code: [u8; 4]) -> [u8; 4] {
        maps::code_to_native(code)
    }

    fn code_to_classic(&self, code: [u8; 4]) -> [u8; 4] {
        maps::code_to_legacy(code)
    }

    fn idle(&mut self, now_ms: u64, out: &mut Out) -> Result<(), Fault> {
        if self.stream.held() > 0 {
            let since = *self.quiet_since.get_or_insert(now_ms);
            if now_ms.saturating_sub(since) >= LONGEST_WAIT_MS {
                return self.release(out);
            }
        }
        self.hand_out(out)
    }

    fn reset(&mut self) {
        self.stream.reset();
        self.made.clear();
        self.quiet_since = None;
        self.own.clear();
    }

    fn skipped(&self) -> Vec<Skipped> {
        self.counts.iter().map(|(&(id, why), &count)| Skipped { from_server: true, id, why, count }).collect()
    }
}
