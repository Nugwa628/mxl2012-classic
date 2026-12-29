// SPDX-License-Identifier: AGPL-3.0-or-later
//! Item trees in the save form: given bytes, or a generated tree with a few wrong bits.
#![no_main]

#[path = "../../tests/common/mod.rs"]
mod common;

use common::{Choices, damage, saved_tree};
use libfuzzer_sys::fuzz_target;
use xplay_items::codec::write_save;
use xplay_items::save::{MOST_RECORDS, read, to_legacy, to_native};
use xplay_items::Side;

fuzz_target!(|data: &[u8]| {
    let Some((first, bytes)) = data.split_first() else { return };
    let t = common::shared();
    let side = if first & 1 == 0 { Side::Native } else { Side::Legacy };
    let made;
    let bytes = if first & 2 == 0 {
        bytes
    } else {
        let mut c = Choices(bytes);
        let (mut tree, _) = saved_tree(&mut c, side, t);
        damage(&mut c, &mut tree);
        made = tree;
        &made[..]
    };
    let view = t.view(side);
    let mut at = 0;
    if let Ok(records) = read(bytes, &mut at, view) {
        assert!(records.len() <= MOST_RECORDS);
        let written: Vec<u8> = records.iter().flat_map(|r| write_save(&r.item, view).unwrap()).collect();
        assert_eq!(written, bytes[..at]);
    }
    if side == Side::Native {
        if let Ok((legacy, _)) = to_legacy(bytes, t) {
            to_native(&legacy, t).unwrap();
        }
    } else if let Ok(native) = to_native(bytes, t) {
        to_legacy(&native, t).unwrap();
    }
});
