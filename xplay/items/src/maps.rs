// SPDX-License-Identifier: AGPL-3.0-or-later
//! Between the 1.14d tables ("legacy") and the realm's tables ("native"): row numbers, and how items are stored.
//!
//! The row numbers are the [`MapBundle`]'s of the core crate, which all crates share. This module adds only what that
//! lacks: the widths and biases of item stats, and the item codes.

use xplay_core::maps::{Classic, MapBundle, Table};

use crate::maps_data as data;
use crate::tables::Side;

/// The row number of the same thing on the other side. What the bundle shows as something else has none: an item must
/// not turn into another one without a word.
pub fn exact(maps: &MapBundle, table: Table, to: Side, row: u32) -> Option<u32> {
    match to {
        Side::Legacy => match maps.to_classic(table, row) {
            Classic::Same(row) => Some(row.into()),
            Classic::StandIn(_) | Classic::Dropped | Classic::Unknown => None,
        },
        Side::Native => maps.to_native(table, row).map(Into::into),
    }
}

/// Every (legacy, native) pair of rows that are the same thing.
pub fn pairs(maps: &MapBundle, table: Table) -> impl Iterator<Item = (u32, u32)> + '_ {
    (0..maps.native_rows(table) as u32).filter_map(move |native| Some((exact(maps, table, Side::Legacy, native)?, native)))
}

/// (legacy stat, legacy Save Add, native Save Add) where the two differ.
pub fn save_adds() -> &'static [(u16, i32, i32)] {
    &data::SAVE_ADDS
}

/// (native stat, Save Bits, Save Param Bits) of the stats 1.14d does not have.
pub fn native_only_stats() -> &'static [(u16, u8, u8)] {
    &data::NATIVE_ONLY_STATS
}

const NATIVE_MARK: u8 = 0x5E;
const LEGACY_MARK: u8 = 0xB5;

fn swap(code: [u8; 4], from: u8, to: u8) -> [u8; 4] {
    code.map(|b| if b == from { to } else { b })
}

/// (legacy code, native code) of the item codes that differ.
pub fn codes() -> impl Iterator<Item = ([u8; 4], [u8; 4])> {
    data::MARKED_CODES.iter().map(|&native| (swap(native, NATIVE_MARK, LEGACY_MARK), native))
}

/// The legacy code of a native item code. A code that exists on one side only stays as it is and is then unknown.
pub fn code_to_legacy(native: [u8; 4]) -> [u8; 4] {
    if data::MARKED_CODES.contains(&native) { swap(native, NATIVE_MARK, LEGACY_MARK) } else { native }
}

/// The native code of a legacy item code.
pub fn code_to_native(legacy: [u8; 4]) -> [u8; 4] {
    let native = swap(legacy, LEGACY_MARK, NATIVE_MARK);
    if native != legacy && data::MARKED_CODES.contains(&native) { native } else { legacy }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_layout_here_fits_the_bundle() {
        let maps = MapBundle::median().unwrap();
        let only: Vec<_> = (0..maps.native_rows(Table::ItemStatCost) as u32)
            .filter(|&id| exact(&maps, Table::ItemStatCost, Side::Legacy, id).is_none())
            .collect();
        assert_eq!(only, native_only_stats().iter().map(|s| u32::from(s.0)).collect::<Vec<_>>());
    }

    #[test]
    fn a_stand_in_is_never_the_same_thing() {
        let maps = MapBundle::median().unwrap();
        for &table in Table::ALL {
            for native in 0..maps.native_rows(table) as u32 {
                let same = matches!(maps.to_classic(table, native), Classic::Same(_));
                assert_eq!(exact(&maps, table, Side::Legacy, native).is_some(), same, "{} {native}", table.name());
            }
        }
        for native in [742, 743, 744] {
            assert_eq!(exact(&maps, Table::MonStats, Side::Legacy, native), None);
        }
        assert_eq!(exact(&maps, Table::CharStats, Side::Legacy, 7), Some(7));
    }

    #[test]
    fn only_the_listed_codes_change() {
        assert_eq!(codes().count(), 24);
        for (legacy, native) in codes() {
            assert_eq!((code_to_legacy(native), code_to_native(legacy)), (legacy, native));
        }
        assert_eq!(code_to_legacy(*b"^99 "), *b"^99 ");
        assert_eq!(code_to_native([0xB5, b'9', b'9', b' ']), [0xB5, b'9', b'9', b' ']);
        assert_eq!(code_to_native(*b"^01 "), *b"^01 ");
    }
}
