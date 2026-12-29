//! 0xAC and the messages that name a kind of monster, from the server's encoder to 1.14d bytes.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use std::sync::Arc;

use common::{Game, JOIN, NoItems, made_up_rows, tables};
use d2_gs::d2gs_messages::{ServerMessage as Wire, s2c};
use d2_gs::monsters::{
    AssignBits, AssignStop, AssignTables, MonsterClassId, SentStat, ServerUnitId, SuperUniqueId, UniqueInfo, decode_assign_bits,
    encode_assign_bits,
};
use d2_tables::DataProfile;
use xplay_core::abi::Reason;
use xplay_core::maps::{MapBundle, Table};
use xplay_core::translate::ServerMessage;
use xplay_world::{Tables, World};

const NONE: [Vec<u8>; 0] = [];
const NINE: DataProfile = DataProfile::D2r34Vanilla;
const TEN: DataProfile = DataProfile::D2r34Extended;

struct Realm<'a>(&'a Tables, DataProfile);
impl AssignTables for Realm<'_> {
    fn comp_info(&self, class: MonsterClassId, component: usize) -> Option<u32> {
        Some(self.0.native_look(class.0)?[component].into())
    }
    fn stat_send_bits(&self, stat: u16) -> Option<(u8, u8)> {
        self.0.native_width(stat).map(|w| (w.param_bits, w.bits))
    }
    fn data_profile(&self) -> DataProfile {
        self.1
    }
}

struct Old<'a>(&'a Tables);
impl AssignTables for Old<'_> {
    fn comp_info(&self, class: MonsterClassId, component: usize) -> Option<u32> {
        Some(self.0.look(class.0)?[component].into())
    }
    fn stat_send_bits(&self, stat: u16) -> Option<(u8, u8)> {
        self.0.width(stat).map(|w| (w.param_bits, w.bits))
    }
}

fn plain() -> AssignBits {
    AssignBits {
        mode: 1,
        components: None,
        unique: None,
        stored_owner: None,
        stats: vec![],
        padding_bits: 1,
        stop: AssignStop::Complete,
    }
}

fn stat(stat: u16, param: u32, value: u32) -> SentStat {
    SentStat { stat, param, value }
}

fn packet(class_id: u16, bits: Vec<u8>) -> Vec<u8> {
    Wire::AssignNpc(s2c::AssignNpc { unit_id: 0x4433_2211, class_id, x: 5000, y: 5100, life: 99, bits }).encode()
}

/// As the realm's server writes it.
fn native(t: &Tables, class: u16, bits: &AssignBits, list: DataProfile) -> Vec<u8> {
    packet(class, encode_assign_bits(MonsterClassId(class), bits, Some(&Realm(t, list))).unwrap())
}

/// What a 1.14d client reads: the class and the rest.
fn read(t: &Tables, sent: &[Vec<u8>]) -> (u16, AssignBits) {
    let [one] = sent else { panic!("{sent:?}") };
    assert_eq!(usize::from(one[12]), one.len());
    assert_eq!((&one[..5], &one[7..12]), (&[0xAC, 0x11, 0x22, 0x33, 0x44][..], &[0x88, 0x13, 0xEC, 0x13, 99][..]));
    let class = u16::from_le_bytes([one[5], one[6]]);
    let mut bits = decode_assign_bits(MonsterClassId(class), &one[13..], Some(&Old(t)));
    assert_eq!(bits.stop, AssignStop::Complete);
    assert!(bits.padding_bits <= 8);
    bits.padding_bits = 1;
    (class, bits)
}

#[test]
fn a_plain_monster_only_changes_its_number() {
    let (t, mut game) = (tables(), Game::new());
    for (class, low, high) in [(5, 5, 0), (751, 0xDE, 0x02), (742, 53, 0), (743, 11, 0), (744, 0x22, 0x02)] {
        let sent = game.server(&native(&t, class, &plain(), NINE));
        assert_eq!(sent, [[0xAC, 0x11, 0x22, 0x33, 0x44, low, high, 0x88, 0x13, 0xEC, 0x13, 99, 14, 1]], "{class}");
    }
    assert!(game.world_is_quiet());
}

#[test]
fn a_monster_that_only_d2r_has_is_left_out() {
    let mut game = Game::new();
    for class in [734, 750, 1839, 0xFFFF] {
        assert_eq!(game.server(&packet(class, vec![1])), NONE);
    }
    assert_eq!(game.skipped(true, 0xAC), 4);
}

#[test]
fn a_boss_keeps_everything_that_1_14d_knows() {
    let (t, mut game) = (tables(), Game::new());
    let boss = t.native(Table::SuperUniques, 60).unwrap();
    assert_ne!(boss, 60);
    let skill = t.native(Table::Skills, 1000).unwrap().into();
    let mut given = plain();
    given.components = Some(std::array::from_fn(|c| u8::from(t.native_look(751).unwrap()[c] > 1)));
    given.unique = Some(UniqueInfo {
        superunique: true,
        minion: true,
        superunique_id: Some(SuperUniqueId(boss)),
        umods: vec![1, 43, 5],
        name_seed: 0xBEEF,
        hireling_owner: Some(ServerUnitId(0xFEDC_BA98)),
        ..UniqueInfo::default()
    });
    given.stored_owner = Some(0x0765_4321);
    given.stats = vec![stat(6, 0, 0x7F), stat(378, 0, 300), stat(20, skill, 9), stat(203, 1, 1)];
    given.padding_bits = 0;
    let (class, got) = read(&t, &game.server(&native(&t, 751, &given, NINE)));
    let mut wanted = given.clone();
    wanted.unique.as_mut().unwrap().superunique_id = Some(SuperUniqueId(60));
    wanted.stats = vec![stat(6, 0, 0x7F), stat(200, 0, 300), stat(20, 1000, 9)];
    wanted.padding_bits = 1;
    assert_eq!((class, got), (734, wanted));
    assert_eq!(game.skipped(true, 0xAC), 1);
}

#[test]
fn parts_are_read_and_written_in_each_sides_width() {
    let (t, mut game) = (tables(), Game::new());
    let class = 1282;
    let row = t.classic(Table::MonStats, class).unwrap();
    let (old, new) = (t.native_look(class as u16).unwrap(), t.look(row).unwrap());
    assert_ne!(old, new);
    let mut given = plain();
    given.components = Some(std::array::from_fn(|c| old[c].saturating_sub(1)));
    given.stored_owner = Some(77);
    let (_, got) = read(&t, &game.server(&native(&t, class as u16, &given, NINE)));
    let choices = got.components.unwrap();
    for part in 0..16 {
        let choice = given.components.unwrap()[part];
        assert_eq!(choices[part], if choice < new[part] { choice } else { 0 }, "part {part}");
    }
    let changed = (0..16).filter(|&c| choices[c] != given.components.unwrap()[c]).count();
    assert!(changed > 0, "one that 1.14d does not have");
    assert_eq!(game.skipped(true, 0xAC), changed as u64);
    assert!(choices.iter().any(|&c| c != 0), "one that stays");
    assert_eq!(got.stored_owner, Some(77));
}

#[test]
fn a_monster_without_a_look_has_no_parts() {
    let maps = Arc::new(MapBundle::median().unwrap());
    let mut rows = made_up_rows(&maps);
    rows.monsters[1753] = 0xFFFF;
    let t = Arc::new(Tables::new(maps, rows).unwrap());
    let mut game = Game { world: World::new(t.clone(), NoItems::default(), JOIN) };
    let mut given = plain();
    given.components = Some([0; 16]);
    given.stored_owner = Some(5);
    let (class, got) = read(&t, &game.server(&native(&t, 1770, &given, NINE)));
    assert_eq!((class, got.components, got.stored_owner), (1753, None, Some(5)));
    assert_eq!(game.skipped(true, 0xAC), 1);
}

#[test]
fn a_modifier_that_1_14d_does_not_have_is_taken_out() {
    let (t, mut game) = (tables(), Game::new());
    let mut given = plain();
    given.unique = Some(UniqueInfo { unique: true, umods: vec![44, 7, 255, 43], ..UniqueInfo::default() });
    let (_, got) = read(&t, &game.server(&native(&t, 5, &given, NINE)));
    assert_eq!(got.unique.unwrap().umods, [7, 43]);
    assert_eq!(game.skipped(true, 0xAC), 2, "each one");
}

/// Mode 1, no parts, a boss with no flags; then one byte per modifier from bit 11 on.
fn with_modifiers(umods: &[u8], rest: &[u8]) -> Vec<u8> {
    let mut stream = vec![1 | 1 << 5, 0];
    for umod in umods.iter().chain(rest) {
        *stream.last_mut().unwrap() |= umod << 3;
        stream.push(umod >> 5);
    }
    stream
}

#[test]
fn a_monster_keeps_the_first_nine_modifiers() {
    let (t, mut game) = (tables(), Game::new());
    let umods = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 43];
    // The end of the modifiers, a name of 0xBEEF, and no owner and no stats.
    let (_, got) = read(&t, &game.server(&packet(5, with_modifiers(&umods, &[0, 0xEF, 0xBE]))));
    let unique = got.unique.unwrap();
    assert_eq!((&unique.umods[..], unique.name_seed), (&umods[..9], 0xBEEF));
    assert_eq!(game.skipped(true, 0xAC), 2);
    let endless = packet(5, with_modifiers(&[5; 40], &[]));
    assert_eq!(game.both(ServerMessage::Packet(&endless)).unwrap_err().reason, Reason::Protocol);
}

#[test]
fn a_monster_with_too_many_stats_comes_without_them() {
    let (t, mut game) = (tables(), Game::new());
    let mut given = plain();
    given.stats = vec![stat(6, 0, 0x7F); 16];
    given.padding_bits = 0;
    let mut bytes = native(&t, 5, &given, NINE);
    // Mode and flags are 8 bits and a stat 16, so the end mark starts at a byte.
    let end = bytes.len() - 2;
    bytes.splice(end..end, [6, 0xFE]);
    bytes[12] += 2;
    let (class, got) = read(&t, &game.server(&bytes));
    assert_eq!((class, got), (5, plain()));
    assert_eq!(game.skipped(true, 0xAC), 1);
}

#[test]
fn a_boss_that_1_14d_does_not_have_is_a_plain_unique_one() {
    let (t, mut game) = (tables(), Game::new());
    let mut given = plain();
    let unique = UniqueInfo { umods: vec![5, 9], name_seed: 7, minion: true, ..UniqueInfo::default() };
    given.unique = Some(UniqueInfo { superunique: true, superunique_id: Some(SuperUniqueId(83)), ..unique.clone() });
    let (_, got) = read(&t, &game.server(&native(&t, 5, &given, NINE)));
    assert_eq!(got.unique, Some(UniqueInfo { unique: true, ..unique }));
    assert_eq!(game.skipped(true, 0xAC), 1);
}

#[test]
fn an_empty_list_of_stats_may_leave_a_byte_of_zeros() {
    let mut game = Game::new();
    let monster = |end: &[u8]| [&[0xAC, 1, 0, 0, 0, 0x12, 4, 0x64, 0, 0xC8, 0, 0x80, 13 + end.len() as u8][..], end].concat();
    let wanted = [[0xAC, 1, 0, 0, 0, 0xB0, 3, 0x64, 0, 0xC8, 0, 0x80, 14, 1]];
    assert_eq!(game.server(&monster(&[1, 0])), wanted);
    assert_eq!(game.server(&monster(&[1])), wanted);
    assert!(game.world_is_quiet());
    for end in [&[1, 1][..], &[1, 0x80], &[1, 0, 0]] {
        assert_eq!(game.both(ServerMessage::Packet(&monster(end))).unwrap_err().reason, Reason::Protocol, "{end:?}");
    }
    // The end mark of a list that has a stat closes the message.
    let t = tables();
    let mut given = plain();
    given.stored_owner = Some(1);
    given.stats = vec![stat(6, 0, 3)];
    given.padding_bits = 8;
    let bytes = native(&t, 5, &given, NINE);
    assert_eq!(game.both(ServerMessage::Packet(&bytes)).unwrap_err().reason, Reason::Protocol);
}

#[test]
fn a_stat_list_is_read_whichever_width_its_numbers_have() {
    let t = tables();
    let skill = t.native(Table::Skills, 700).unwrap().into();
    for (given, wanted) in [
        (vec![stat(6, 0, 3)], vec![stat(6, 0, 3)]),
        (vec![stat(378, 0, 300), stat(6, 0, 3)], vec![stat(200, 0, 300), stat(6, 0, 3)]),
        (vec![stat(20, skill, 9), stat(31, 0, u32::MAX)], vec![stat(20, 700, 9), stat(31, 0, u32::MAX)]),
    ] {
        for list in [NINE, TEN] {
            let mut game = Game::new();
            let mut bits = plain();
            bits.stats = given.clone();
            bits.padding_bits = 0;
            let (_, got) = read(&t, &game.server(&native(&t, 5, &bits, list)));
            assert_eq!(got.stats, wanted, "{list:?}");
            assert_eq!(game.skipped(true, 0xAC), u64::from(list == TEN), "the other width is counted");
        }
    }
}

#[test]
fn the_most_that_a_monster_can_carry_fits() {
    let (t, mut game) = (tables(), Game::new());
    let mut given = plain();
    given.components = Some([0; 16]);
    given.unique = Some(UniqueInfo {
        superunique: true,
        superunique_id: Some(SuperUniqueId(1)),
        umods: vec![9; 9],
        hireling_owner: Some(ServerUnitId(1)),
        ..UniqueInfo::default()
    });
    given.stored_owner = Some(1);
    given.stats = vec![stat(95, 0xFFFF, u32::MAX); 16];
    given.padding_bits = 0;
    let (_, got) = read(&t, &game.server(&native(&t, 5, &given, NINE)));
    assert_eq!(got.stats, given.stats);
}

#[test]
fn a_monster_that_breaks_off_ends_the_game() {
    let mut game = Game::new();
    // A list of stats is said to follow; there is none.
    let fault = game.both(ServerMessage::Packet(&packet(5, vec![0x81]))).unwrap_err();
    assert_eq!(fault.reason, Reason::Protocol);
}

#[test]
fn a_pet_gets_both_numbers() {
    let mut game = Game::new();
    let pet = |add, pet_type, monstats| {
        Wire::PetUpdate(s2c::PetUpdate { add, pet_type, monstats, owner_id: 0x0403_0201, pet_id: 0x0807_0605 }).encode()
    };
    let sent = |add, kind, low, high| [[0x7A, add, kind, low, high, 1, 2, 3, 4, 5, 6, 7, 8]];
    assert_eq!(game.server(&pet(1, 7, 5)), sent(1, 7, 5, 0));
    assert_eq!(game.server(&pet(1, 22, 751)), sent(1, 20, 0xDE, 0x02));
    assert_eq!(game.server(&pet(1, 20, 742)), sent(1, 20, 53, 0));
    assert_eq!(game.server(&pet(1, 21, 744)), sent(1, 6, 0x22, 0x02));
    assert!(game.world_is_quiet());
    assert_eq!(game.server(&pet(1, 7, 734)), NONE);
    assert_eq!(game.server(&pet(1, 68, 5)), NONE);
    assert_eq!(game.skipped(true, 0x7A), 2);
    assert_eq!(game.server(&pet(0, 7, 734)), sent(0, 0, 0, 0), "a pet always goes");
}

#[test]
fn a_hireling_gets_both_numbers() {
    let mut game = Game::new();
    let merc = |pet_type, monstats| {
        let merc = s2c::AssignMerc { pet_type, monstats, owner_id: 1, pet_id: 2, name_seed: 3, name_string: 4 };
        Wire::AssignMerc(merc).encode()
    };
    let rest = [1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4, 0, 0, 0];
    assert_eq!(game.server(&merc(7, 751)), [[&[0x81, 7, 0xDE, 0x02][..], &rest].concat()]);
    assert_eq!(game.server(&merc(30, 338)), [[&[0x81, 28, 0x52, 0x01][..], &rest].concat()]);
    assert_eq!(game.server(&merc(7, 734)), NONE);
    assert_eq!(game.skipped(true, 0x81), 1);
}

#[test]
fn a_monster_named_alone_gets_its_number() {
    let mut game = Game::new();
    let minion = |monstats| Wire::MinionSpawn(s2c::MinionSpawn { unit_id: 9, monstats }).encode();
    assert_eq!(game.server(&minion(751)), [[0x98, 9, 0, 0, 0, 0xDE, 0x02]]);
    assert_eq!(game.server(&minion(0xFFFF)), [[0x98, 9, 0, 0, 0, 0xFF, 0xFF]], "none stays none");
    assert_eq!(game.server(&minion(734)), NONE);
    let load = |monstats| Wire::MonsterPrecache(s2c::MonsterPrecache { monstats }).encode();
    assert_eq!(game.server(&load(5)), [[0xA4, 5, 0]]);
    assert_eq!(game.server(&load(751)), [[0xA4, 0xDE, 0x02]]);
    assert_eq!(game.server(&load(743)), [[0xA4, 11, 0]]);
    assert_eq!(game.server(&load(750)), NONE);
    assert_eq!(game.server(&load(0xFFFF)), NONE);
    assert_eq!((game.skipped(true, 0x98), game.skipped(true, 0xA4)), (1, 2));
}
