//! Why a call or a connection ended.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::fmt;

use xplay_core::abi::Reason;

/// The reason for the player, the server's own number for the log, and what was going on, also for the log.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Ended {
    pub reason: Reason,
    pub detail: u32,
    /// Never holds what came over the wire, a secret or an address of the player.
    pub what: String,
}

impl Ended {
    pub fn new(reason: Reason, what: impl Into<String>) -> Self {
        Self { reason, detail: 0, what: what.into() }
    }

    pub fn with_detail(self, detail: u32) -> Self {
        Self { detail, ..self }
    }

    /// The end that [`crate::Stop`] makes: the game closed the channel itself, so there is no reason to show.
    pub fn stopped() -> Self {
        Self::new(Reason::None, "stopped")
    }

    pub fn is_stopped(&self) -> bool {
        self.reason == Reason::None
    }
}

impl fmt::Display for Ended {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{} ({:?}, {})", self.what, self.reason, self.detail)
    }
}

impl std::error::Error for Ended {}
