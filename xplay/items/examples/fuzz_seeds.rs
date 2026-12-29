// SPDX-License-Identifier: AGPL-3.0-or-later
//! `fuzz_seeds DIR` writes the first corpus of each fuzz target to DIR/wire, DIR/stream and DIR/save. It comes from the
//! made-up tables of the tests and is the same each time, so nothing has to be kept.
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

#[path = "../tests/common/mod.rs"]
mod common;

use std::path::Path;
use std::{env, fs, io};

use common::{Choices, item, saved_tree, shared};
use xplay_items::Side;
use xplay_items::codec::{Form, write_wire};

const EACH: usize = 200;

/// xorshift64: any even spread of bytes does.
struct Random(u64);

impl Random {
    fn bytes(&mut self, count: usize) -> Vec<u8> {
        (0..count)
            .map(|_| {
                self.0 ^= self.0 << 13;
                self.0 ^= self.0 >> 7;
                self.0 ^= self.0 << 17;
                (self.0 >> 32) as u8
            })
            .collect()
    }
}

fn main() -> io::Result<()> {
    let Some(dir) = env::args().nth(1) else { return Err(io::Error::other("fuzz_seeds DIR")) };
    let mut random = Random(0x9E37_79B9_7F4A_7C15);
    let t = shared();
    for target in ["wire", "stream", "save"] {
        let dir = Path::new(&dir).join(target);
        fs::create_dir_all(&dir)?;
        for at in 0..EACH {
            let choices = random.bytes(100 + 10 * at);
            // The first byte: bit 0 is the side, bit 1 has the target generate the item from the rest.
            let (first, side) = if at % 2 == 0 { (0, Side::Native) } else { (1, Side::Legacy) };
            let seed = match (target, at % 4) {
                ("stream", _) => choices,
                (_, 2 | 3) => [&[first | 2], &choices[..]].concat(),
                ("wire", _) => {
                    let item = item(&mut Choices(&choices), side, Form::Wire, t);
                    [&[first], &write_wire(&item, t.view(side)).unwrap()[..]].concat()
                }
                _ => [&[first], &saved_tree(&mut Choices(&choices), side, t).0[..]].concat(),
            };
            fs::write(dir.join(format!("seed{at}")), seed)?;
        }
    }
    Ok(())
}
