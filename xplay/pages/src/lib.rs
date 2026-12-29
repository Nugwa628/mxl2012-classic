//! The state machine of contracts/ABI.md section 6 between the engine and the server's `player-pages`.
// SPDX-License-Identifier: AGPL-3.0-or-later
//!
//! The library says Hello and judges the Welcome. The engine sees a good Welcome, the Layout frames without a gap, and
//! exactly one MoveDone for each of its Moves: from the server, or made here when a Move doesn't get through.

mod wire;

use std::collections::BTreeMap;

use xplay_core::pages::{Pages, PagesOutput};
use xplay_core::translate::Fault;

use wire::{Message, Move};

/// Moves that go out at once, and in each second after that: the server's own limit, which counts the Hello too.
const BURST: u64 = 8;
const PER_SECOND: u64 = 8;
const MOST_OPEN: usize = 64;

const NOT_WELCOME: u8 = 2;
const RATE_LIMITED: u8 = 7;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
enum Phase {
    /// No world yet, or a server without the charm page.
    #[default]
    Off,
    /// Hello went out.
    Asked,
    /// Layout frame `next` of `total` comes next. `seen`: bit n for page n.
    Layout {
        next: u8,
        total: u8,
        seen: u8,
    },
    Ready,
    Refused,
}

/// Whole Moves that may go out, counted in thousandths so that no time gets lost.
#[derive(Clone, Copy, Debug, Default)]
struct Limiter {
    thousandths: u64,
    last_ms: u64,
}

impl Limiter {
    fn full(now_ms: u64) -> Self {
        Self { thousandths: BURST * 1000, last_ms: now_ms }
    }

    fn take(&mut self, now_ms: u64) -> bool {
        let gained = now_ms.saturating_sub(self.last_ms).saturating_mul(PER_SECOND);
        self.thousandths = self.thousandths.saturating_add(gained).min(BURST * 1000);
        self.last_ms = self.last_ms.max(now_ms);
        let rest = self.thousandths.checked_sub(1000);
        self.thousandths = rest.unwrap_or(self.thousandths);
        rest.is_some()
    }
}

/// The charm page of one game.
#[derive(Debug, Default)]
pub struct PlayerPages {
    phase: Phase,
    limiter: Limiter,
    /// `guid` by `seq` of the Moves that the server has not answered.
    open: BTreeMap<u32, u32>,
    last_seq: u32,
}

impl PlayerPages {
    /// The server refused the charm page: `xp_has_player_pages` gives 0 from now on.
    pub fn refused(&self) -> bool {
        self.phase == Phase::Refused
    }

    fn welcome(&mut self, payload: &[u8], welcome: wire::Welcome, out: &mut PagesOutput) -> Result<(), Fault> {
        if self.phase != Phase::Asked {
            return Err(Fault::protocol("a Welcome that nobody asked for"));
        }
        if welcome.verdict != 0 || welcome.protocol != wire::PROTOCOL {
            self.phase = Phase::Refused;
            return Ok(());
        }
        if welcome.layout_frames == 0 {
            return Err(Fault::protocol("a Welcome without a layout"));
        }
        self.phase = Phase::Layout { next: 0, total: welcome.layout_frames, seen: 0 };
        out.to_engine.push(payload.to_vec());
        Ok(())
    }

    fn layout(&mut self, payload: &[u8], layout: wire::Layout, out: &mut PagesOutput) -> Result<(), Fault> {
        let Phase::Layout { next, total, seen } = self.phase else {
            return Err(Fault::protocol("a page layout at a wrong moment"));
        };
        if layout.index != next || layout.total != total {
            return Err(Fault::protocol("a page layout out of order"));
        }
        if layout.pages & seen != 0 {
            return Err(Fault::protocol("a page that stands twice in the layout"));
        }
        self.phase = match next + 1 {
            all if all == total => Phase::Ready,
            next => Phase::Layout { next, total, seen: seen | layout.pages },
        };
        out.to_engine.push(payload.to_vec());
        Ok(())
    }
}

impl Pages for PlayerPages {
    fn begin(&mut self, now_ms: u64, out: &mut PagesOutput) {
        self.reset();
        self.phase = Phase::Asked;
        self.limiter = Limiter::full(now_ms);
        self.limiter.take(now_ms);
        out.to_server.push(wire::hello(env!("CARGO_PKG_VERSION")));
    }

    fn server_message(&mut self, payload: &[u8], _now_ms: u64, out: &mut PagesOutput) -> Result<(), Fault> {
        match wire::from_server(payload).ok_or(Fault::protocol("a broken page message"))? {
            Message::Welcome(welcome) => self.welcome(payload, welcome, out),
            Message::Layout(layout) => self.layout(payload, layout, out),
            Message::MoveDone { seq, guid } => {
                if self.open.get(&seq) != Some(&guid) {
                    return Err(Fault::protocol("an answer to a Move that is not open"));
                }
                self.open.remove(&seq);
                out.to_engine.push(payload.to_vec());
                Ok(())
            }
        }
    }

    fn engine_message(&mut self, payload: &[u8], now_ms: u64, out: &mut PagesOutput) -> bool {
        let Some(asked) = Move::read(payload).filter(|m| m.seq > self.last_seq) else { return false };
        self.last_seq = asked.seq;
        if !matches!(self.phase, Phase::Layout { .. } | Phase::Ready) {
            out.to_engine.push(asked.done(NOT_WELCOME));
        } else if self.open.len() >= MOST_OPEN || !self.limiter.take(now_ms) {
            out.to_engine.push(asked.done(RATE_LIMITED));
        } else {
            self.open.insert(asked.seq, asked.guid);
            out.to_server.push(payload.to_vec());
        }
        true
    }

    fn reset(&mut self) {
        *self = Self::default();
    }
}

#[cfg(test)]
mod tests;
