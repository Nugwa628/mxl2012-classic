// SPDX-License-Identifier: AGPL-3.0-or-later
//! Whole items in the save form: a parent record and its socketed records, each filled to a byte.

use crate::codec::{self, Item, flag};
use crate::convert;
use crate::error::{Error, Event};
use crate::maps;
use crate::stream::find_name;
use crate::tables::{LegacyTables, Side, View};

/// The most records one saved item can have: itself, six sockets, and room for sockets in those.
pub const MOST_RECORDS: usize = 64;

/// A record and the index of the one it is socketed in.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Record {
    pub item: Item,
    pub parent: Option<usize>,
}

/// Reads one item with its socketed records at `*at` and moves `*at` behind them.
pub fn read(bytes: &[u8], at: &mut usize, view: View) -> Result<Vec<Record>, Error> {
    let mut records: Vec<Record> = Vec::new();
    let mut owed: Vec<(usize, u32)> = Vec::new();
    let mut pos = *at;
    loop {
        let item = codec::read_save(bytes, &mut pos, view)?;
        let parent = owed.last().map(|o| o.0);
        if let Some(last) = owed.last_mut() {
            last.1 = last.1.saturating_sub(1);
        }
        while owed.last().is_some_and(|o| o.1 == 0) {
            owed.pop();
        }
        if item.n_socketed() > 0 {
            owed.push((records.len(), item.n_socketed()));
        }
        records.push(Record { item, parent });
        if owed.is_empty() {
            *at = pos;
            return Ok(records);
        }
        if records.len() >= MOST_RECORDS {
            return Err(Error::TooManyRecords);
        }
    }
}

fn read_all(bytes: &[u8], view: View) -> Result<Vec<Record>, Error> {
    let mut at = 0;
    let records = read(bytes, &mut at, view)?;
    match bytes.len() - at {
        0 => Ok(records),
        n => Err(Error::Trailing { bits: n * 8 }),
    }
}

/// A 1.14d save item in the realm's save form. Nothing may get lost: whatever has no exact place is an error.
pub fn to_native(bytes: &[u8], tables: &LegacyTables) -> Result<Vec<u8>, Error> {
    let mut out = Vec::new();
    for record in read_all(bytes, tables.view(Side::Legacy))? {
        out.extend(codec::write_save(&convert::to_native(&record.item, tables)?, tables.view(Side::Native))?);
    }
    Ok(out)
}

/// A native save item in 1.14d's save form, and what that form can't hold.
pub fn to_legacy(bytes: &[u8], tables: &LegacyTables) -> Result<(Vec<u8>, Vec<Event>), Error> {
    let records = read_all(bytes, tables.view(Side::Native))?;
    let (mut out, mut events) = (Vec::new(), Vec::new());
    for (at, record) in records.iter().enumerate() {
        let mut name = None;
        if record.item.flags & flag::RUNEWORD != 0 {
            let runes: Vec<_> =
                records.iter().filter(|r| r.parent == Some(at)).map(|r| maps::code_to_legacy(r.item.code())).collect();
            name = find_name(tables, &record.item, &runes);
        }
        let item = convert::to_legacy(&record.item, tables, name, &mut events)?;
        out.extend(codec::write_save(&item, tables.view(Side::Legacy))?);
    }
    Ok((out, events))
}
