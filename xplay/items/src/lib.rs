// SPDX-License-Identifier: AGPL-3.0-or-later
//! Items between the D2R realm's form ("native") and the 1.14d form ("legacy"), both ways.
//!
//! - [`stream::Translator`]: the item messages of one connection, realm to client, with the shadow of what was sent.
//! - [`game::Items`]: the same as the realm library's `ItemTranslator`, with a clock and a count of what was left out.
//! - [`reverse`]: the client's item packets, client to realm.
//! - [`save`]: items in the save form.
//! - The shared stash: [`game::Items`] is also the realm library's `StashItems`.
//! - [`codec`], [`convert`]: one record, and one record in the other side's numbers.
//! - [`tables::LegacyTables`]: the 1.14d tables, handed over as rows or packed as `xp_set_tables` brings them.
//! - [`maps`]: what the shared id maps lack.
#![forbid(unsafe_code)]

pub mod codec;
pub mod convert;
mod error;
pub mod game;
pub mod maps;
mod maps_data;
pub mod packet;
pub mod reverse;
mod rows;
pub mod save;
mod stash;
pub mod stream;
pub mod tables;

pub use error::{Error, Event, TableError};
pub use game::Items;
pub use stream::{Output, Translator};
pub use tables::{ItemRow, LegacyTables, RuneRow, Side, StatRow, TableSizes};
