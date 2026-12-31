//! Between the server's messages and the engine's. `world` implements [`Translator`], `items` [`ItemTranslator`].
// SPDX-License-Identifier: AGPL-3.0-or-later
//!
//! ffi owns one translator for each game and calls it from one thread, in the order of the wire. An implementation never
//! panics on input: what is broken is a [`Fault`], what has no 1.14d form is counted and left out.

use std::fmt;

use crate::abi::{
    BELT_REFILL_CHANNEL, DEVMENU_CHANNEL, MAX_GAME_FRAME, PAGES_CHANNEL, Reason, STASHSEND_CHANNEL, VENDOR_REFRESH_CHANNEL,
    WARLOCK_CHANNEL,
};
use crate::frames::{BadLength, Frames};
use crate::stash::{NoStash, Purse, StashItems};

/// Longest message to the server (the engine's own limit is 0x204).
pub const MAX_NATIVE_FRAME: usize = 0x204;

/// The mod channels that matter here. net turns the server's numbers into these; frames of other mods don't get this far.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum ModChannel {
    /// `core-wide-states`.
    WideStates,
    /// `player-pages`. Handled by [`crate::pages::Pages`], never by a [`Translator`].
    PlayerPages,
    /// `dev-menu`. Like the next two it goes to the engine as it is.
    DevMenu,
    /// `vendor-refresh`.
    VendorRefresh,
    /// `belt-refill`.
    BeltRefill,
    /// `stash-send`. Handled by the stash adapter, never by a [`Translator`].
    StashSend,
}

impl ModChannel {
    /// The number on the engine's side. Wide states only ever go to the engine, on the Warlock channel.
    pub const fn local(self) -> Option<u16> {
        match self {
            Self::WideStates => Some(WARLOCK_CHANNEL),
            Self::PlayerPages => Some(PAGES_CHANNEL),
            Self::DevMenu => Some(DEVMENU_CHANNEL),
            Self::VendorRefresh => Some(VENDOR_REFRESH_CHANNEL),
            Self::BeltRefill => Some(BELT_REFILL_CHANNEL),
            Self::StashSend => Some(STASHSEND_CHANNEL),
        }
    }

    /// The mod that a frame of the engine names; the engine never sends on the Warlock channel.
    pub const fn from_local(channel: u16) -> Option<Self> {
        match channel {
            PAGES_CHANNEL => Some(Self::PlayerPages),
            DEVMENU_CHANNEL => Some(Self::DevMenu),
            VENDOR_REFRESH_CHANNEL => Some(Self::VendorRefresh),
            BELT_REFILL_CHANNEL => Some(Self::BeltRefill),
            STASHSEND_CHANNEL => Some(Self::StashSend),
            _ => None,
        }
    }
}

/// Which of the optional mods a game has. The charm page is not one of them: a server can refuse it later.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Mods {
    pub dev_menu: bool,
    pub vendor_refresh: bool,
    pub belt_refill: bool,
    pub stash_send: bool,
}

impl Mods {
    pub const fn has(self, channel: ModChannel) -> bool {
        match channel {
            ModChannel::DevMenu => self.dev_menu,
            ModChannel::VendorRefresh => self.vendor_refresh,
            ModChannel::BeltRefill => self.belt_refill,
            ModChannel::StashSend => self.stash_send,
            ModChannel::WideStates | ModChannel::PlayerPages => false,
        }
    }
}

/// One message of the server, decompressed and whole.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ServerMessage<'a> {
    Packet(&'a [u8]),
    Mod { channel: ModChannel, payload: &'a [u8] },
    /// A whole `0xE5` or `0xE6` shared stash frame.
    Stash(&'a [u8]),
}

/// Where a translation goes. Both sides are possible for both directions: a refused request is answered to the engine at
/// once, and an odd message may need an answer to the server.
#[derive(Clone, Debug)]
pub struct Output {
    /// 1.14d messages for the engine.
    pub to_engine: Frames,
    /// Native messages for the server.
    pub to_server: Frames,
}

impl Default for Output {
    fn default() -> Self {
        Self { to_engine: Frames::new(MAX_GAME_FRAME), to_server: Frames::new(MAX_NATIVE_FRAME) }
    }
}

impl Output {
    pub fn clear(&mut self) {
        self.to_engine.clear();
        self.to_server.clear();
    }
}

/// The game can't go on: the channel ends with `reason`. `what` is for the log, without values from the wire.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Fault {
    pub reason: Reason,
    pub what: &'static str,
}

impl Fault {
    pub const fn protocol(what: &'static str) -> Self {
        Self { reason: Reason::Protocol, what }
    }

    pub const fn not_translatable(what: &'static str) -> Self {
        Self { reason: Reason::NotTranslatable, what }
    }
}

impl From<BadLength> for Fault {
    fn from(_: BadLength) -> Self {
        Self { reason: Reason::Internal, what: "a translated frame of a wrong length" }
    }
}

impl fmt::Display for Fault {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{} ({:?})", self.what, self.reason)
    }
}

impl std::error::Error for Fault {}

/// What was left out, by message id, for the log.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub struct Skipped {
    pub from_server: bool,
    pub id: u8,
    /// A fixed text, such as "no 1.14d missile".
    pub why: &'static str,
    pub count: u64,
}

pub trait Translator: Send {
    fn server_message(&mut self, message: ServerMessage<'_>, out: &mut Output) -> Result<(), Fault>;
    /// A 1.14d message whose id and length were checked.
    fn engine_message(&mut self, message: &[u8], out: &mut Output) -> Result<(), Fault>;
    /// Nothing more comes for now: hands out what was held back too long (a runeword without its runes). `now_ms` only grows.
    fn idle(&mut self, now_ms: u64, out: &mut Output) -> Result<(), Fault>;
    fn skipped(&self) -> Vec<Skipped>;
    /// The items as the stash adapter sees them.
    fn stash_items(&mut self) -> &mut dyn StashItems {
        // NoStash has no size, so this takes no memory.
        Box::leak(Box::new(NoStash))
    }
    /// The own gold and level, once the server has told them.
    fn purse(&self) -> Option<Purse> {
        None
    }
}

/// The items' part of a [`Translator`]: 0x9C and 0x9D from the server, and what else names an item.
pub trait ItemTranslator: Send {
    /// A native 0x9C or 0x9D. It may be held back until the runes of a runeword are there.
    fn item_message(&mut self, message: &[u8], out: &mut Output) -> Result<(), Fault>;
    /// Before any other message goes to the engine: false while held items must go first and are not complete.
    fn may_pass(&mut self, out: &mut Output) -> Result<bool, Fault>;
    /// A unit is gone (0x0A), so its shadow record is too.
    fn item_removed(&mut self, guid: u32);
    /// A 1.14d item code as four bytes, for messages that name a kind of item.
    fn code_to_native(&self, code: [u8; 4]) -> [u8; 4];
    fn code_to_classic(&self, code: [u8; 4]) -> [u8; 4];
    fn idle(&mut self, now_ms: u64, out: &mut Output) -> Result<(), Fault>;
    fn reset(&mut self);
    /// What was left out or is shown differently, since the start: `reset` keeps the counts.
    fn skipped(&self) -> Vec<Skipped> {
        Vec::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_warlock_channel_only_goes_to_the_engine() {
        assert_eq!(ModChannel::WideStates.local(), Some(WARLOCK_CHANNEL));
        assert_eq!(ModChannel::from_local(WARLOCK_CHANNEL), None);
    }
}
