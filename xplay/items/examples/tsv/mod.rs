// SPDX-License-Identifier: AGPL-3.0-or-later
//! The table file of `xlate` and the tests.

use std::error::Error;
use std::fs::File;
use std::io::{BufRead, BufReader};
use std::sync::Arc;

use xplay_core::maps::MapBundle;
use xplay_items::{ItemRow, LegacyTables, RuneRow, StatRow, TableSizes};

pub type Res<T> = Result<T, Box<dyn Error>>;

pub struct Rows {
    pub stats: Vec<StatRow>,
    pub items: Vec<ItemRow>,
    pub runes: Vec<RuneRow>,
    /// A file without `size` lines refuses only the row that always means none, and no book.
    pub sizes: TableSizes,
}

impl Rows {
    pub fn load(&self) -> Res<LegacyTables> {
        let tables = LegacyTables::from_rows(Arc::new(MapBundle::median()?), &self.stats, &self.items, &self.runes, self.sizes)?;
        tables.check_realm()?;
        Ok(tables)
    }
}

pub fn unhex(text: &str) -> Res<Vec<u8>> {
    if !text.is_ascii() || !text.len().is_multiple_of(2) {
        return Err("not hex".into());
    }
    (0..text.len()).step_by(2).map(|at| Ok(u8::from_str_radix(text.get(at..at + 2).unwrap_or(""), 16)?)).collect()
}

fn code(text: &str) -> Res<[u8; 4]> {
    unhex(text)?.try_into().map_err(|_| "a code has 4 bytes".into())
}

fn ids<const N: usize>(text: &str) -> Res<[u16; N]> {
    let all = text.split(',').map(|t| if t == "-" { Ok(0) } else { t.parse() }).collect::<Result<Vec<u16>, _>>()?;
    all.try_into().map_err(|_| format!("{N} ids wanted: {text}").into())
}

/// The rows of a table file; the README has its format.
pub fn read(path: &str) -> Res<Rows> {
    let (mut stats, mut items, mut runes) = (Vec::new(), Vec::new(), Vec::new());
    let mut sizes = TableSizes { set_items: 0xFFF, unique_items: 0xFFF, books: 32 };
    for line in BufReader::new(File::open(path)?).lines() {
        let line = line?;
        let row: Vec<&str> = line.split('\t').collect();
        match row[..] {
            _ if line.starts_with('#') || line.is_empty() => {}
            ["stat", id, bits, add, param_bits, shift, encode] => stats.push(StatRow {
                id: id.parse()?,
                save_bits: bits.parse()?,
                save_add: add.parse()?,
                save_param_bits: param_bits.parse()?,
                val_shift: shift.parse()?,
                encode: encode.parse()?,
            }),
            ["item", class_id, code_hex, component, flags, types] => items.push(ItemRow {
                class_id: class_id.parse()?,
                code: code(code_hex)?,
                component: component.parse()?,
                flags: u16::from_str_radix(flags, 16)?,
                types: types.split(',').filter(|t| *t != "-").map(str::parse).collect::<Result<_, _>>()?,
                size: (0, 0),
            }),
            ["rune", row, string_id, itypes, etypes, codes, complete] => {
                let codes: Vec<_> =
                    codes.split(',').map(|c| if c == "-" { Ok(None) } else { code(c).map(Some) }).collect::<Res<_>>()?;
                runes.push(RuneRow {
                    row: row.parse()?,
                    string_id: string_id.parse()?,
                    itypes: ids(itypes)?,
                    etypes: ids(etypes)?,
                    runes: codes.try_into().map_err(|_| "6 runes wanted")?,
                    complete: complete == "1",
                });
            }
            ["size", "setitems", n] => sizes.set_items = n.parse()?,
            ["size", "books", n] => sizes.books = n.parse()?,
            ["size", "uniqueitems", n] => sizes.unique_items = n.parse()?,
            _ => return Err(format!("not a table row: {line}").into()),
        }
    }
    Ok(Rows { stats, items, runes, sizes })
}
