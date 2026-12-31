//! The adapter between the server's shared stash and the engine's `StashWire`; its seam is `xplay_core::stash`.
// SPDX-License-Identifier: AGPL-3.0-or-later

mod adapter;
mod grid;
mod wire;

pub use adapter::{Adapter, EngineIntercept, Operation, ProtocolError, State, Then};
