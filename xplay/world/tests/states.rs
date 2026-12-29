//! 0xA7 to 0xAA and the wide states, from the server's encoder to 1.14d bytes.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use std::sync::Arc;

use common::{Game, JOIN, NoItems, made_up_rows, tables};
use d2_gs::unit_states::{SendWidth, StateMessage, StateStat, decode_state_message};
use d2_tables::DataProfile;
use xplay_core::abi::Reason;
use xplay_core::maps::{Classic, MapBundle, Table};
use xplay_core::translate::{ModChannel, ServerMessage};
use xplay_world::tables::StatRow;
use xplay_world::{Tables, World};

const NONE: [Vec<u8>; 0] = [];
const UNIT: u32 = 0x4433_2211;
/// States from 255 up travel in a mod message: opcode, channel and length come before the payload.
const MOD_HEAD: usize = 5;

fn on(unit_type: u8, state: u16) -> StateMessage {
    StateMessage::On { unit_type, unit_id: UNIT, state }
}
fn off(unit_type: u8, state: u16) -> StateMessage {
    StateMessage::Off { unit_type, unit_id: UNIT, state }
}
fn set(unit_type: u8, state: u16, stats: Vec<StateStat>) -> StateMessage {
    StateMessage::Set { unit_type, unit_id: UNIT, state, stats }
}
fn all(unit_type: u8, states: Vec<(u16, Option<Vec<StateStat>>)>) -> StateMessage {
    StateMessage::All { unit_type, unit_id: UNIT, states }
}
fn stat(stat: u16, param: u32, value: i32) -> StateStat {
    StateStat { stat, param, value }
}

/// The message as the realm's server writes it, through the translation.
fn send(game: &mut Game, t: &Tables, message: &StateMessage) -> Vec<Vec<u8>> {
    let bytes = message.encode_for_profile(DataProfile::D2r34Extended, |s| t.native_width(s)).unwrap();
    if bytes[0] == 0xEC {
        let message = ServerMessage::Mod { channel: ModChannel::WideStates, payload: &bytes[MOD_HEAD..] };
        game.both(message).unwrap().0
    } else {
        game.server(&bytes)
    }
}

/// What a 1.14d client reads from the only message.
fn read(t: &Tables, sent: &[Vec<u8>]) -> StateMessage {
    let [one] = sent else { panic!("{sent:?}") };
    let (message, length) = decode_state_message(one, |s| t.width(s)).unwrap();
    assert_eq!(length, one.len());
    message
}

fn native(t: &Tables, table: Table, classic: u32) -> u16 {
    t.native(table, classic).unwrap()
}

#[test]
fn a_state_goes_on_and_off_under_its_1_14d_number() {
    let (t, mut game) = (tables(), Game::new());
    assert_eq!(send(&mut game, &t, &on(0, 3)), [[0xA7, 0, 0x11, 0x22, 0x33, 0x44, 3]]);
    assert_eq!(send(&mut game, &t, &off(1, 3)), [[0xA9, 1, 0x11, 0x22, 0x33, 0x44, 3]]);
    assert_eq!(send(&mut game, &t, &on(0, 233)), [[0xA7, 0, 0x11, 0x22, 0x33, 0x44, 211]]);
    assert_eq!(send(&mut game, &t, &off(1, 254)), [[0xA9, 1, 0x11, 0x22, 0x33, 0x44, 200]]);
    assert!(game.world_is_quiet());
}

#[test]
fn a_state_that_only_d2r_has_is_left_out() {
    let (t, mut game) = (tables(), Game::new());
    for state in [185, 231] {
        assert_eq!(send(&mut game, &t, &on(0, state)), NONE);
        assert_eq!(send(&mut game, &t, &off(0, state)), NONE);
        assert_eq!(send(&mut game, &t, &set(0, state, vec![stat(6, 0, 1)])), NONE);
    }
    for state in [302, 313, 314, 511] {
        assert_eq!(send(&mut game, &t, &on(0, state)), NONE);
    }
    assert_eq!([0xA7, 0xA8, 0xA9].map(|id| game.skipped(true, id)), [6, 2, 2]);
}

#[test]
fn the_stats_of_a_state_get_nine_bit_numbers_and_the_other_end_mark() {
    let (t, mut game) = (tables(), Game::new());
    let sent = send(&mut game, &t, &set(0, 233, vec![stat(6, 0, -5)]));
    // Stat 6: 9 bits of number, 7 of value (1 + 6 % 32, signed), then nine ones.
    assert_eq!(sent, [[0xA8, 0, 0x11, 0x22, 0x33, 0x44, 12, 211, 0x06, 0xF6, 0xFF, 0x01]]);
    let skill = native(&t, Table::Skills, 1000).into();
    let given = vec![stat(6, 0, 63), stat(378, 0, 500), stat(402, 0, 1), stat(20, skill, 7)];
    let wanted = vec![stat(6, 0, 63), stat(200, 0, 500), stat(371, 0, 1), stat(20, 1000, 7)];
    assert_eq!(read(&t, &send(&mut game, &t, &set(1, 3, given))), set(1, 3, wanted));
    assert!(game.world_is_quiet());
}

#[test]
fn a_state_whose_stats_are_all_left_out_is_only_on() {
    let (t, mut game) = (tables(), Game::new());
    let alone = send(&mut game, &t, &set(0, 3, vec![stat(203, 5, 1), stat(361, 0, 1)]));
    assert_eq!(alone, [[0xA7, 0, 0x11, 0x22, 0x33, 0x44, 3]]);
    assert_eq!(game.skipped(true, 0xA8), 2);
    assert_eq!(send(&mut game, &t, &set(0, 3, vec![])), [[0xA7, 0, 0x11, 0x22, 0x33, 0x44, 3]]);
    let some = send(&mut game, &t, &set(0, 3, vec![stat(203, 5, 1), stat(6, 0, 2), stat(20, 357, 0)]));
    assert_eq!(read(&t, &some), set(0, 3, vec![stat(6, 0, 2)]));
}

/// A game whose stats 350 and 355 have the widths of the real tables.
fn game_with_ids() -> (Arc<Tables>, Game) {
    let maps = Arc::new(MapBundle::median().unwrap());
    let mut rows = made_up_rows(&maps);
    for (row, bits) in [(350, 9), (355, 16)] {
        rows.stats[row] = StatRow { send: SendWidth { bits, param_bits: 0, signed: false }, encode: 0 };
    }
    let t = Arc::new(Tables::new(maps, rows).unwrap());
    (t.clone(), Game { world: World::new(t, NoItems::default(), JOIN) })
}

#[test]
fn a_skill_in_a_stats_value_gets_its_number() {
    let (t, mut game) = game_with_ids();
    let sent = game.server(&[0xA8, 0, 1, 0, 0, 0, 0x0C, 0x29, 0x5E, 0xB5, 0xE6, 0x7F]);
    assert_eq!(sent, [[0xA8, 0, 1, 0, 0, 0, 0x0C, 0x29, 0x5E, 0xCB, 0xFE, 0x07]]);
    assert_eq!(read(&t, &send(&mut game, &t, &set(0, 3, vec![stat(350, 0, 569)]))), set(0, 3, vec![stat(350, 0, 511)]));
    let given = all(1, vec![(3, Some(vec![stat(350, 0, 429)]))]);
    assert_eq!(read(&t, &send(&mut game, &t, &given)), all(1, vec![(3, Some(vec![stat(350, 0, 357)]))]));
    let wide = send(&mut game, &t, &set(0, 260, vec![stat(350, 0, 429)]));
    assert!(matches!(read(&t, &wide), StateMessage::Set { stats, .. } if stats == [stat(350, 0, 357)]));
    assert!(game.world_is_quiet());
}

#[test]
fn a_skill_that_does_not_fit_or_does_not_exist_is_left_out() {
    let (t, mut game) = game_with_ids();
    // 886 is 512 there, 391 a stand-in, 360 only the realm's and 1500 nobody's.
    for (at, skill) in [886, 391, 360, 1500].into_iter().enumerate() {
        let sent = send(&mut game, &t, &set(0, 3, vec![stat(350, 0, skill), stat(6, 0, 1)]));
        assert_eq!(read(&t, &sent), set(0, 3, vec![stat(6, 0, 1)]), "{skill}");
        assert_eq!(game.skipped(true, 0xA8), at as u64 + 1);
    }
}

#[test]
fn a_monster_turns_into_its_1_14d_number() {
    let (t, mut game) = game_with_ids();
    for (class, wanted) in [(5, 5), (751, 734), (743, 11)] {
        let sent = send(&mut game, &t, &set(1, 142, vec![stat(355, 0, class)]));
        assert_eq!(read(&t, &sent), set(1, 142, vec![stat(355, 0, wanted)]));
        // In any other state this is no monster.
        let other = set(1, 3, vec![stat(355, 0, class)]);
        assert_eq!(read(&t, &send(&mut game, &t, &other)), other);
    }
    assert!(game.world_is_quiet());
    let sent = send(&mut game, &t, &set(1, 142, vec![stat(355, 0, 734)]));
    assert_eq!(read(&t, &sent), on(1, 142), "without the stat the engine changes nothing");
    assert_eq!(game.skipped(true, 0xA8), 1);
}

#[test]
fn a_state_with_too_many_stats_loses_the_last_ones() {
    let (t, mut game) = (tables(), Game::new());
    // State 255 with stat 31 (10 bits, and 32 of value) a hundred times. No encoder makes one that long.
    let fields = [(31u32, 10), (7, 32)].repeat(100).into_iter().chain([(0x3FF, 10)]);
    let bits: Vec<_> = fields.flat_map(|(value, width)| (0..width).map(move |bit| value >> bit & 1)).collect();
    let mut payload = vec![0xA8, 0, 0x11, 0x22, 0x33, 0x44, 255, 0];
    payload.extend(bits.chunks(8).map(|byte| byte.iter().rev().fold(0, |all, &bit| all << 1 | bit as u8)));
    let message = ServerMessage::Mod { channel: ModChannel::WideStates, payload: &payload };
    let sent = game.both(message).unwrap().0;
    // 47 stats of 41 bits, the end mark and the 8 bytes before them are 250 bytes.
    let StateMessage::Set { stats, .. } = read(&t, &sent) else { panic!("{sent:?}") };
    assert_eq!(stats, [stat(31, 0, 7); 47]);
    assert_eq!(game.skipped(true, 0xA8), 53);
}

#[test]
fn a_stat_of_32_bits_keeps_all_of_them() {
    let (t, mut game) = (tables(), Game::new());
    // 31 is not signed, 63 is.
    for (number, value) in [(31, -1), (31, i32::MIN), (63, -1), (63, i32::MIN), (63, i32::MAX)] {
        let message = set(0, 3, vec![stat(number, 0, value)]);
        assert_eq!(read(&t, &send(&mut game, &t, &message)), message);
    }
    assert!(game.world_is_quiet());
}

#[test]
fn a_stat_without_a_1_14d_width_is_left_out() {
    let maps = Arc::new(MapBundle::median().unwrap());
    let mut rows = made_up_rows(&maps);
    // Only the realm sends this one: its engine would stop reading there.
    rows.stats[350].send.bits = 0;
    let t = Arc::new(Tables::new(maps, rows).unwrap());
    let mut game = Game { world: World::new(t.clone(), NoItems::default(), JOIN) };
    let sent = send(&mut game, &t, &set(0, 3, vec![stat(350, 0, 9), stat(6, 0, 2)]));
    assert_eq!(read(&t, &sent), set(0, 3, vec![stat(6, 0, 2)]));
}

#[test]
fn every_state_of_a_unit_comes_at_once() {
    let (t, mut game) = (tables(), Game::new());
    let given = all(
        1,
        vec![
            (3, None),
            (186, None),
            (187, Some(vec![stat(6, 0, 1)])),
            (232, Some(vec![stat(378, 0, 0), stat(203, 1, 1), stat(6, 0, -64)])),
            (250, Some(vec![stat(360, 1, 1)])),
            (254, Some(vec![])),
        ],
    );
    let sent = send(&mut game, &t, &given);
    let wanted = all(1, vec![(3, None), (186, Some(vec![stat(200, 0, 0), stat(6, 0, -64)])), (196, None), (200, None)]);
    assert_eq!(read(&t, &sent), wanted);
    assert_eq!(sent, [wanted.to_server_message(|s| t.width(s)).unwrap().encode()]);
    assert_eq!(game.skipped(true, 0xAA), 4);
}

#[test]
fn a_unit_without_any_state_left_still_loses_its_old_ones() {
    let (t, mut game) = (tables(), Game::new());
    let empty = [[0xAA, 0, 0x11, 0x22, 0x33, 0x44, 8, 0xFF]];
    assert_eq!(send(&mut game, &t, &all(0, vec![])), empty);
    assert_eq!(send(&mut game, &t, &all(0, vec![(185, None), (231, Some(vec![stat(6, 0, 1)]))])), empty);
}

#[test]
fn only_what_has_states_in_1_14d_gets_them() {
    let (t, mut game) = (tables(), Game::new());
    for unit_type in [2, 3, 5, 6, 255] {
        assert_eq!(send(&mut game, &t, &on(unit_type, 4)), NONE);
        assert_eq!(send(&mut game, &t, &on(unit_type, 260)), NONE);
        assert_eq!(send(&mut game, &t, &all(unit_type, vec![(4, None)])), NONE);
    }
    assert_eq!(send(&mut game, &t, &all(4, vec![(4, None)])), NONE);
    // An item may have the even ones here.
    assert_eq!(send(&mut game, &t, &on(4, 4)), [[0xA7, 4, 0x11, 0x22, 0x33, 0x44, 4]]);
    assert_eq!(send(&mut game, &t, &off(4, 5)), NONE);
    // 240 is 185 there and 235 is 220: the 1.14d number counts.
    assert_eq!(send(&mut game, &t, &on(4, 240)), NONE);
    assert_eq!(send(&mut game, &t, &on(4, 235)), [[0xA7, 4, 0x11, 0x22, 0x33, 0x44, 220]]);
}

#[test]
fn each_of_the_47_high_states_arrives() {
    let (t, mut game) = (tables(), Game::new());
    let mut seen = Vec::new();
    for state in 255..=301 {
        let Classic::Same(row) = t.maps().to_classic(Table::States, state) else { panic!("{state}") };
        let (state, byte) = (state as u16, row as u8);
        assert_eq!(send(&mut game, &t, &on(0, state)), [[0xA7, 0, 0x11, 0x22, 0x33, 0x44, byte]]);
        assert_eq!(send(&mut game, &t, &off(1, state)), [[0xA9, 1, 0x11, 0x22, 0x33, 0x44, byte]]);
        let sent = send(&mut game, &t, &set(0, state, vec![stat(6, 0, 9), stat(98, 40, 2), stat(378, 0, 0)]));
        assert_eq!(read(&t, &sent), set(0, row, vec![stat(6, 0, 9), stat(98, 40, 2), stat(200, 0, 0)]), "{state}");
        let empty = send(&mut game, &t, &set(0, state, vec![stat(361, 0, 1)]));
        assert_eq!(empty, [[0xA7, 0, 0x11, 0x22, 0x33, 0x44, byte]]);
        seen.push(row);
    }
    assert_eq!((seen.len(), seen[0], seen[46]), (47, 201, 253));
    seen.sort_unstable();
    seen.dedup();
    assert_eq!(seen.len(), 47);
}

#[test]
fn a_list_that_breaks_off_ends_the_game() {
    let mut game = Game::new();
    let no_end = [0xA8, 0, 1, 0, 0, 0, 10, 3, 0x06, 0x00];
    let no_such_stat = [0xA8, 0, 1, 0, 0, 0, 12, 3, 0xFE, 0x03, 0, 0];
    let no_last_state = [0xAA, 0, 1, 0, 0, 0, 8, 3];
    for packet in [&no_end[..], &no_such_stat, &no_last_state] {
        assert_eq!(game.both(ServerMessage::Packet(packet)).unwrap_err().reason, Reason::Protocol);
    }
    let low = [0xA7, 0, 1, 0, 0, 0, 254, 0];
    let short = [0xA7, 0, 1, 0, 0, 0, 255];
    let other = [0xAC, 0, 1, 0, 0, 0, 255, 0];
    for payload in [&[][..], &low, &short, &other] {
        let message = ServerMessage::Mod { channel: ModChannel::WideStates, payload };
        assert_eq!(game.both(message).unwrap_err().reason, Reason::Protocol, "{payload:?}");
    }
}
