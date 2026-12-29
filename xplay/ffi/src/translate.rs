//! What a game's translator is made of.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::fmt::Display;
use std::sync::Arc;

use xplay_core::abi::Reason;
use xplay_core::maps::MapBundle;
use xplay_core::rows::RowTables;
use xplay_core::translate::Translator;
use xplay_items::{Items, LegacyTables};
use xplay_net::{Ended, Login};
use xplay_world::{Join, Tables, World};

use crate::log::Log;

/// Everything that can fail is done; only the hero is missing, whom the ticket names.
pub type Ready = Box<dyn FnOnce(Login) -> Box<dyn Translator>>;
/// From the engine's tables. The log gets to know which table is wrong.
pub type Translate = fn(&RowTables, &Log) -> Result<Ready, Ended>;

pub fn world(rows: &RowTables, log: &Log) -> Result<Ready, Ended> {
    let maps = Arc::new(MapBundle::median().map_err(|_| Ended::new(Reason::Internal, "the id maps are broken"))?);
    let wrong = |error: &dyn Display| {
        log.line(&format!("the game's tables: {error}"));
        Ended::new(Reason::Internal, "the game's tables are not the realm's")
    };
    let tables = Arc::new(Tables::from_rows(Arc::clone(&maps), rows).map_err(|error| wrong(&error))?);
    let items = Items::new(LegacyTables::from_row_tables(maps, rows).map_err(|error| wrong(&error))?);
    Ok(Box::new(move |login| {
        let join = Join { token: login.token, game_id: login.game_id, class_id: login.class, name: login.name };
        Box::new(World::new(tables, items, join))
    }))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_missing_table_is_named_in_the_log() {
        let log = Log::default();
        assert_eq!(world(&RowTables::default(), &log).err().map(|ended| ended.reason), Some(Reason::Internal));
        let mut line = [0; 128];
        let (size, _) = log.next(&mut line);
        assert_eq!(&line[..size], b"the game's tables: counts: missing");
    }
}
