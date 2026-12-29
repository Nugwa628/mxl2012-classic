//! The charm page's side of `0xEC` (contracts/ABI.md section 6). The `pages` crate implements it.
// SPDX-License-Identifier: AGPL-3.0-or-later

use crate::translate::Fault;

/// Payloads to send, in order. ffi puts the header with the right channel number before each one.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct PagesOutput {
    pub to_engine: Vec<Vec<u8>>,
    pub to_server: Vec<Vec<u8>>,
}

pub trait Pages: Send {
    /// The world stands and the server has `player-pages`: says Hello.
    fn begin(&mut self, now_ms: u64, out: &mut PagesOutput);
    fn server_message(&mut self, payload: &[u8], now_ms: u64, out: &mut PagesOutput) -> Result<(), Fault>;
    /// A Move of the engine. False: it is no Move, and `xp_send` returns `XP_E_REFUSED`.
    fn engine_message(&mut self, payload: &[u8], now_ms: u64, out: &mut PagesOutput) -> bool;
    /// A new game: no layout, no open Move.
    fn reset(&mut self);
}
