//! What a game's translator is made of.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::fmt::Display;
use std::sync::Arc;

use xplay_core::abi::Reason;
use xplay_core::abi::TableKind;
use xplay_core::maps::{Counts, MapBundle};
use xplay_core::rows::RowTables;
use xplay_core::translate::Translator;
use xplay_items::{Items, LegacyTables};
use xplay_net::{Ended, Login};
use xplay_world::{Join, TableError, Tables, World};

use crate::log::Log;

/// Everything that can fail is done; only the hero is missing, whom the ticket names.
pub type Ready = Box<dyn FnOnce(Login) -> Box<dyn Translator>>;
/// From the engine's tables. The log gets to know which table is wrong.
pub type Translate = fn(&RowTables, &Log) -> Result<Ready, Ended>;

pub fn world(rows: &RowTables, log: &Log) -> Result<Ready, Ended> {
    let wrong = |error: &dyn Display| {
        log.line(&format!("the game's tables: {error}"));
        Ended::new(Reason::Internal, "the game's tables are not the realm's")
    };
    let counts = counts(rows).map_err(|error| wrong(&error))?;
    let (_, maps) = MapBundle::for_counts(&counts).map_err(|error| match error.line {
        0 => wrong(&error.what),
        _ => Ended::new(Reason::Internal, "the id maps are broken"),
    })?;
    let maps = Arc::new(maps);
    let tables = Arc::new(Tables::from_rows(Arc::clone(&maps), rows).map_err(|error| wrong(&error))?);
    let items = Items::new(LegacyTables::from_row_tables(maps, rows).map_err(|error| wrong(&error))?);
    Ok(Box::new(move |login| {
        let join = Join { token: login.token, game_id: login.game_id, class_id: login.class, name: login.name };
        Box::new(World::new(tables, items, join))
    }))
}

/// The rows of each table that came as rows, and the counts of `XP_TABLE_COUNTS`, whose first three are the items'.
fn counts(rows: &RowTables) -> Result<Counts, TableError> {
    let len = |kind, name| Ok(rows.rows(kind).ok_or(TableError::Missing(name))?.len());
    let mut all = rows.rows(TableKind::Counts).ok_or(TableError::Missing("counts"))?;
    let (Some(row), None) = (all.next(), all.next()) else { return Err(TableError::Rows("counts")) };
    let numbers: Vec<usize> = row.as_chunks().0.iter().map(|&n| u32::from_le_bytes(n) as usize).collect();
    let [_, _, _, missiles, overlay, sounds, superuniques, pettype, itemtypes] = numbers[..] else {
        return Err(TableError::Value("counts"));
    };
    Ok(Counts {
        charstats: len(TableKind::Classes, "charstats")?,
        itemstatcost: len(TableKind::Stats, "itemstatcost")?,
        itemtypes,
        missiles,
        monstats: len(TableKind::Monsters, "monstats")?,
        monstats2: len(TableKind::Looks, "monstats2")?,
        objects: len(TableKind::Objects, "objects")?,
        overlay,
        pettype,
        skills: len(TableKind::Skills, "skills")?,
        sounds,
        states: len(TableKind::States, "states")?,
        superuniques,
    })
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
