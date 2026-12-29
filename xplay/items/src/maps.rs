// SPDX-License-Identifier: AGPL-3.0-or-later
//! Numeric id maps between the 1.14d tables ("legacy") and the realm's tables ("native").

use crate::maps_data as data;

/// One table's row numbers on both sides, as runs of (first legacy id, count, native id minus legacy id).
#[derive(Clone, Copy, Debug)]
pub struct IdMap {
    pub name: &'static str,
    runs: &'static [(u16, u16, i16)],
}

pub const STATS: IdMap = IdMap { name: "itemstatcost", runs: &data::STATS };
pub const SKILLS: IdMap = IdMap { name: "skills", runs: &data::SKILLS };
pub const MONSTERS: IdMap = IdMap { name: "monstats", runs: &data::MONSTERS };
pub const STATES: IdMap = IdMap { name: "states", runs: &data::STATES };

/// Player classes 0..=6 are the same on both sides; 7 is native only.
pub const CLASSES: u32 = 7;
/// The class that stands in for a native-only class in 1.14d (Necromancer).
pub const STAND_IN_CLASS: u32 = 2;

impl IdMap {
    /// The native id of a legacy id.
    pub fn to_native(self, legacy: u32) -> Option<u32> {
        self.runs.iter().find_map(|&(first, count, shift)| {
            let first = u32::from(first);
            (first..first + u32::from(count)).contains(&legacy).then(|| legacy.checked_add_signed(shift.into()))?
        })
    }

    /// The legacy id of a native id; `None` for a native-only row.
    pub fn to_legacy(self, native: u32) -> Option<u32> {
        self.runs.iter().find_map(|&(first, count, shift)| {
            let legacy = native.checked_sub_signed(shift.into())?;
            let first = u32::from(first);
            (first..first + u32::from(count)).contains(&legacy).then_some(legacy)
        })
    }

    /// Every (legacy, native) pair.
    pub fn pairs(self) -> impl Iterator<Item = (u32, u32)> {
        self.runs
            .iter()
            .flat_map(|&(first, count, _)| u32::from(first)..u32::from(first) + u32::from(count))
            .filter_map(move |legacy| Some((legacy, self.to_native(legacy)?)))
    }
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
    use std::collections::HashSet;

    #[test]
    fn maps_are_one_to_one_and_invert() {
        for (map, rows) in [(STATS, 508), (SKILLS, 1038), (MONSTERS, 1822), (STATES, 255)] {
            let pairs: Vec<_> = map.pairs().collect();
            assert_eq!(pairs.len(), rows, "{}", map.name);
            assert_eq!(pairs.iter().map(|p| p.1).collect::<HashSet<_>>().len(), rows, "{}", map.name);
            for (legacy, native) in pairs {
                assert_eq!((map.to_native(legacy), map.to_legacy(native)), (Some(native), Some(legacy)), "{}", map.name);
            }
            assert_eq!(map.to_native(rows as u32), None);
        }
    }

    #[test]
    fn moved_rows_and_native_only_rows() {
        assert_eq!([200, 371, 359].map(|s| STATS.to_native(s)), [Some(378), Some(402), Some(390)]);
        assert_eq!([357, 477].map(|s| SKILLS.to_native(s)), [Some(429), Some(872)]);
        for &(id, ..) in native_only_stats() {
            assert_eq!(STATS.to_legacy(id.into()), None, "{id}");
        }
        assert_eq!(MONSTERS.to_legacy(742), None);
        assert_eq!(SKILLS.to_legacy(357), None);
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
