//! Fuzz target `stream`: a stream of messages in both directions, sensible ones and any bytes, against what
//! `tests/common/expect.rs` works out from the id maps. A step is a kind, a length and that many bytes.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![no_main]

use std::sync::{Arc, OnceLock};

use libfuzzer_sys::fuzz_target;
use xplay_core::translate::Translator;
use xplay_world::Tables;
use xplay_world::rules::{Family, Rule, server_rule};

#[path = "../../tests/common/mod.rs"]
mod common;

use common::expect::{Dice, Judge, shape, shape_client, valid};

const MOST_STEPS: usize = 128;

fn tables() -> Arc<Tables> {
    static TABLES: OnceLock<Arc<Tables>> = OnceLock::new();
    TABLES.get_or_init(common::tables).clone()
}

fuzz_target!(|data: &[u8]| {
    let tables = tables();
    let [mut one, mut two] = [(); 2].map(|()| Judge::new(tables.clone()));
    let mut playing = true;
    let mut rest = data;
    for _ in 0..MOST_STEPS {
        let &[kind, length, ref more @ ..] = rest else { break };
        let (bytes, after) = more.split_at(usize::from(length).min(more.len()));
        rest = after;
        let (&id, payload) = bytes.split_first().unwrap_or((&0, &[]));
        let [a, b] = [&mut one, &mut two].map(|judge| {
            match kind & 7 {
                0 if bytes.is_empty() => Vec::new(),
                0 => judge.server(bytes, false),
                1 => judge.server(&shape(id, payload), false),
                2 => judge.server(&[&[0xEC, 0xFF, 0xFF, bytes.len() as u8, 0], bytes].concat(), false),
                3 => judge.engine(bytes, false),
                7 => judge.engine(&shape_client(id, payload), false),
                _ => {
                    // These ask nothing about the units that the stream has brought so far.
                    use Family::{Monsters, Skills, States, Stats};
                    let alone = matches!(server_rule(id), Rule::Convert(States | Monsters | Skills | Stats));
                    judge.server(&valid(&tables, id, &mut Dice(payload)), alone && playing)
                }
            }
        });
        assert_eq!(a, b);
        playing &= one.playing();
    }
    assert_eq!(one.world.skipped(), two.world.skipped());
    assert_eq!(one.seen, two.seen);
});
