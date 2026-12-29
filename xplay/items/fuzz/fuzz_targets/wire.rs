// SPDX-License-Identifier: AGPL-3.0-or-later
//! One packet record: reads back to the same bits, and what one side reads the other can be given.
#![no_main]

#[path = "../../tests/common/mod.rs"]
mod common;

use libfuzzer_sys::fuzz_target;
use xplay_items::codec::{read_wire, write_wire};
use xplay_items::{Side, convert};

fuzz_target!(|data: &[u8]| {
    let Some((first, bits)) = data.split_first() else { return };
    let t = common::shared();
    let (native, legacy) = (t.view(Side::Native), t.view(Side::Legacy));
    if first % 2 == 0 {
        let Ok(item) = read_wire(bits, native) else { return };
        assert_eq!(write_wire(&item, native).unwrap(), bits);
        let mut events = Vec::new();
        if let Ok(shown) = convert::to_legacy(&item, &t, None, &mut events) {
            let bytes = write_wire(&shown, legacy).unwrap();
            let read = read_wire(&bytes, legacy).unwrap();
            assert_eq!(write_wire(&read, legacy).unwrap(), bytes);
        }
    } else {
        let Ok(item) = read_wire(bits, legacy) else { return };
        assert_eq!(write_wire(&item, legacy).unwrap(), bits);
        if let Ok(realms) = convert::to_native(&item, t) {
            let name = item.full().and_then(|f| f.runeword).map(|n| n as u16);
            let mut events = Vec::new();
            let mut back = convert::to_legacy(&realms, &t, name, &mut events).unwrap();
            back.pad = item.pad;
            assert_eq!((back, events), (item, vec![]));
            write_wire(&realms, native).unwrap();
        }
    }
});
