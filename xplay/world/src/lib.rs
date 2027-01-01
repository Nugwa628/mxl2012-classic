//! Game messages between the realm's form ("native") and the 1.14d form ("classic"), both ways. The rules are the tables
//! contracts/PACKETS.md and contracts/PACKETS-C2S.md; the traits are in `xplay_core::translate`.
// SPDX-License-Identifier: AGPL-3.0-or-later
//!
//! | Module | What it does |
//! | --- | --- |
//! | `world` | [`World`], the `Translator`: length, rule, order with the items, counts |
//! | `rules` | which rule each message id has, both ways |
//! | `tables` | the 1.14d tables handed over as rows, the id maps, and the widths of both sides |
//! | `units` | what has to be remembered about units |
//! | `check` | the last look at each message for the engine: what it would halt on never leaves |
//! | `states`, `monsters`, `skills` | states with their stats; 0xAC and what names a monster; skills and missiles |
//! | `stats`, `plain` | single stats; everything else from the server |
//! | `engine` | messages of the engine |

mod check;
mod engine;
mod monsters;
mod native;
mod plain;
pub mod rules;
mod skills;
mod states;
mod stats;
pub mod tables;
mod units;
mod warlock;
mod wire;
mod world;

pub use tables::{EngineTables, TableError, Tables};
pub use world::{Join, World};
