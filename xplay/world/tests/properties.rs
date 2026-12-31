//! Any message, sensible or not, in both directions: what comes out is what `common::expect` works out from the id maps,
//! the engine can read it, and the same stream always gives the same. `PROPTEST_CASES` sets the number of streams.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use common::expect::{
    Dice, Judge, Outcome, PLACES, every_monster, every_row, every_stat, shape, shape_client, valid, valid_client,
};
use common::{OWN, tables};
use proptest::prelude::*;
use proptest::test_runner::TestRunner;
use xplay_core::translate::Translator;
use xplay_world::rules::{Rule, client_rule, server_rule};

/// Ids that get through in some form. 0xB0 ends the game, items are not ours, 0xAF comes once.
fn server_ids() -> Vec<u8> {
    let through = |id: &u8| matches!(server_rule(*id), Rule::Pass | Rule::Convert(_));
    (0..=0xFF).filter(through).filter(|id| !matches!(id, 0x0B | 0x9C | 0x9D | 0xAF | 0xB0)).collect()
}

fn runner() -> TestRunner {
    TestRunner::new(ProptestConfig { failure_persistence: None, ..ProptestConfig::default() })
}

fn streams(messages: usize) -> impl Strategy<Value = Vec<(prop::sample::Index, Vec<u8>)>> {
    prop::collection::vec((any::<prop::sample::Index>(), prop::collection::vec(any::<u8>(), 0..160)), messages)
}

/// The outcomes that messages with a sensible content must have had by the end.
fn assert_seen(judge: &[[u64; 3]], id: u8, outcomes: &[Outcome]) {
    for &outcome in outcomes {
        assert!(
            judge[usize::from(id)][outcome as usize] > 0,
            "0x{id:02X} never came out as {outcome:?}: {:?}",
            judge[usize::from(id)]
        );
    }
}

#[test]
fn sensible_messages_arrive_as_the_id_maps_say() {
    let tables = tables();
    let ids = server_ids();
    let seen = std::cell::RefCell::new(vec![[0u64; 3]; 256]);
    runner()
        .run(&streams(ids.len()), |stream| {
            let mut judge = Judge::new(tables.clone());
            // Plain, with the usual code, and with one of its own.
            let code = [&[0xAF, 0x81], &[4; 128][..]].concat();
            let starts: [&[u8]; 3] = [&[0xAF, 0], &[0xAF, 1], &code];
            assert_eq!(judge.server(starts[stream[0].1.len() % 3], true), [[0xAF, 0]]);
            assert!(judge.server(&[0xAF, 1], true).is_empty());
            // Each id once, in any order.
            let mut left = ids.clone();
            for (pick, bytes) in &stream {
                let id = left.swap_remove(pick.index(left.len()));
                judge.server(&valid(&tables, id, &mut Dice(bytes)), true);
            }
            // The next game can start.
            assert_eq!(judge.server(&[0xB0], true), [[0xB0]]);
            assert_eq!(judge.server(&[0x0B, 0, 9, 0, 0, 0], true).len(), 1);
            for (all, one) in seen.borrow_mut().iter_mut().zip(&judge.seen) {
                all.iter_mut().zip(one).for_each(|(all, one)| *all += one);
            }
            Ok(())
        })
        .unwrap();
    let seen = seen.into_inner();
    for id in ids {
        match id {
            // The number of a stat is narrower in all of them.
            0x1D..=0x20 | 0x3E | 0xA8 | 0xAA => assert_seen(&seen, id, &[Outcome::Moved, Outcome::Left]),
            0x7A | 0x7F => assert_seen(&seen, id, &[Outcome::Same, Outcome::Moved]),
            0x60 | 0x9E..=0xA2 | 0xAC => assert_seen(&seen, id, &[Outcome::Same, Outcome::Left]),
            0x28 | 0xA7 | 0xA9 => assert_seen(&seen, id, &[Outcome::Same]),
            // A long list seldom comes out unchanged; `every_row` has short ones that do.
            0x94 => assert_seen(&seen, id, &[Outcome::Left]),
            0x98 | 0xA4 => assert_seen(&seen, id, &[Outcome::Same, Outcome::Moved]),
            // Under median.map (v005), Warlock events are skipped and counted.
            0xE1 | 0xE2 => assert_seen(&seen, id, &[Outcome::Left]),
            _ if PLACES.iter().any(|place| place.0 == id) => assert_seen(&seen, id, &[Outcome::Same]),
            _ => assert_eq!(seen[usize::from(id)][1..], [0, 0], "0x{id:02X} only passes"),
        }
    }
    let moved: u64 = seen.iter().map(|outcomes| outcomes[1]).sum();
    let left: u64 = seen.iter().map(|outcomes| outcomes[2]).sum();
    println!("same {}, moved {moved}, left out {left}", seen.iter().map(|outcomes| outcomes[0]).sum::<u64>());
}

#[test]
fn any_bytes_do_no_harm_and_give_the_same_again() {
    let tables = tables();
    runner()
        .run(&prop::collection::vec((any::<u8>(), 0..4u8, prop::collection::vec(any::<u8>(), 0..140)), 1..24), |stream| {
            let [mut one, mut two] = [(); 2].map(|()| Judge::new(tables.clone()));
            for (id, kind, bytes) in &stream {
                let [a, b] = [&mut one, &mut two].map(|judge| match kind {
                    0 => judge.engine(&shape_client(*id, bytes), false),
                    1 => {
                        let length = (bytes.len() as u16).to_le_bytes();
                        judge.server(&[&[0xEC, 0xFF, 0xFF], &length[..], bytes].concat(), false)
                    }
                    2 => judge
                        .server(&valid(&tables, server_ids()[usize::from(*id) % server_ids().len()], &mut Dice(bytes)), false),
                    _ => judge.server(&shape(*id, bytes), false),
                });
                prop_assert_eq!(a, b);
            }
            prop_assert_eq!(one.world.skipped(), two.world.skipped());
            prop_assert_eq!(one.seen, two.seen);
            Ok(())
        })
        .unwrap();
}

#[test]
fn every_id_in_both_directions_with_plain_bytes() {
    for bytes in [&[][..], &[0; 140], &[0xFF; 140], &[1, 2, 5, 7, 16, 128, 254, 127, 0x3B, 0, 137, 0]] {
        for id in 0..=0xFF {
            let mut judge = Judge::new(tables());
            judge.server(&shape(id, bytes), false);
            assert!(server_rule(id) != Rule::Stop || judge.seen[usize::from(id)] == [0; 3], "0x{id:02X}");
            judge.engine(&shape_client(id, bytes), false);
        }
    }
}

#[test]
fn sensible_messages_reach_the_server() {
    let tables = tables();
    let ids: Vec<u8> = (0..=0xFF).filter(|&id| matches!(client_rule(id), Rule::Pass | Rule::Convert(_))).collect();
    runner()
        .run(&streams(ids.len()), |stream| {
            let mut judge = Judge::new(tables.clone());
            for (&id, (_, bytes)) in ids.iter().zip(&stream) {
                judge.engine(&valid_client(&tables, id, &mut Dice(bytes)), true);
            }
            Ok(())
        })
        .unwrap();
}

#[test]
fn every_row_of_every_table_moves_in_every_message_that_names_it() {
    every_row(&mut Judge::new(tables()));
}

#[test]
fn every_stat_moves_with_every_width_and_parameter() {
    every_stat(&mut Judge::new(tables()));
}

#[test]
fn every_monster_moves_with_every_part_and_name() {
    every_monster(&mut Judge::new(tables()));
}

#[test]
fn only_what_the_server_reads_as_the_players_command_is_kept_from_it() {
    let mut judge = Judge::new(tables());
    let long = [b'a'; 256];
    let texts: [(&[u8], bool); 7] = [
        (b"/players 8", false),
        (b" \t/PlayerS", false),
        ("\u{A0}/players".as_bytes(), false),
        (b" /players\x80", false),
        (b"\xC2\xA0/players\x80", true),
        (&long[1..], true),
        (&long, false),
    ];
    for (text, arrives) in texts {
        let said = [&[0x15, 1, 0], text, &[0, 0, 0]].concat();
        assert_eq!(judge.engine(&said, true).len(), usize::from(arrives), "{text:02X?}");
    }
}

#[test]
fn a_dead_mercenary_is_revived_once_and_a_living_one_never() {
    let mut judge = Judge::new(tables());
    let own = OWN.to_le_bytes();
    let ask = [0x62, 1, 0, 0, 0];
    let dead = [0x9B, 1, 0, 100, 0, 0, 0];
    let hired = [&[0x81, 7, 5, 0], &own[..], &[9, 0, 0, 0], &[0; 8]].concat();
    let answer = [0x2A; 15];
    let mut asks = |before: &[&[u8]]| {
        before.iter().for_each(|p| assert_eq!(judge.server(p, true).len(), 1));
        judge.engine(&ask, true).len()
    };
    assert_eq!(asks(&[]), 0, "nobody was hired");
    assert_eq!(asks(&[&dead]), 1);
    assert_eq!(asks(&[]), 0, "asked already");
    assert_eq!(asks(&[&answer]), 1, "the server said no, so once more");
    assert_eq!(asks(&[&hired]), 0, "alive");
    assert_eq!(asks(&[&answer]), 0, "still alive");
    assert_eq!(asks(&[&dead]), 1);
}
