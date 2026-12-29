//! The messages that name a skill or a missile, from the server's encoder to 1.14d bytes.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use std::sync::Arc;

use common::{Game, JOIN, NoItems, made_up_rows, tables};
use d2_gs::d2gs_messages::{ServerMessage as Wire, s2c};
use d2_gs::skill_casts::CastPacket;
use xplay_core::maps::{Classic, MapBundle, Table};
use xplay_world::tables::SkillRow;
use xplay_world::{Tables, World};

const NONE: [Vec<u8>; 0] = [];
/// Skill 429 is 357 for 1.14d.
const MOVED: u16 = 429;
const NOW: [u8; 2] = [0x65, 0x01];
/// Only D2R has it, and nothing stands in for it.
const GONE: u16 = 357;
const UNKNOWN: u16 = 1111;
/// Skills that only D2R has, and what stands in for them: a summoning, a bolt, a swing.
const STAND_INS: [(u16, u16); 7] = [(373, 401), (395, 533), (391, 0), (392, 242), (381, 685), (375, 429), (422, 239)];

fn game_with(skill: usize, row: SkillRow) -> Game {
    let maps = Arc::new(MapBundle::median().unwrap());
    let mut rows = made_up_rows(&maps);
    rows.skills[skill] = row;
    Game { world: World::new(Arc::new(Tables::new(maps, rows).unwrap()), NoItems::default(), JOIN) }
}

fn level(skill: u16) -> Vec<u8> {
    Wire::ItemOskill(s2c::ItemOskill { unit_type: 0, remove: 1, unit_id: 9, skill, level: 20, bonus_level: 3, pad_0b: 0 })
        .encode()
}
fn quantity(skill: u16) -> Vec<u8> {
    let item = s2c::ItemSkill { unit_type: 0, pad_02: 0, unit_id: 9, skill, quantity: 5, pad_0a: 0, is_corpse: 0 };
    Wire::ItemSkill(item).encode()
}
fn hand(skill: u16) -> Vec<u8> {
    Wire::SetSkill(s2c::SetSkill { unit_type: 0, unit_id: 9, hand: 1, skill, owner_id: 77 }).encode()
}
/// 0x4C, or 0x99 from an item.
fn on_unit(queued: bool, unit_type: u8, skill: u16) -> Vec<u8> {
    let (level, target_type, target_id, item_effect) = (20, 1, 8, 1);
    CastPacket::OnUnit { queued, unit_type, unit_id: 9, skill, level, target_type, target_id, item_effect }.encode()
}
/// 0x4D, or 0x9A from an item.
fn at_point(queued: bool, unit_type: u8, skill: u32) -> Vec<u8> {
    let (level, x, y, item_effect) = (20, 0x0201, 0x0403, 1);
    CastPacket::AtPoint { queued, unit_type, unit_id: 9, skill, level, x, y, item_effect }.encode()
}
/// 0xA5.
fn stop(skill: u16) -> Vec<u8> {
    Wire::QueueSkillStop(s2c::QueueSkillStop { unit_type: 1, unit_id: 9, skill }).encode()
}
fn event(param: u8, skill: u16) -> Vec<u8> {
    let event =
        s2c::QueueSkillEvent { param, skill, level: 2, unit_type: 0, unit_id: 9, target_type: 1, target_id: 8, x: 7, y: 6 };
    Wire::QueueSkillEvent(event).encode()
}
fn skills(list: &[(u16, u8)]) -> Vec<u8> {
    let skills = list.iter().map(|&(skill, level)| s2c::SkillLevel { skill, level }).collect();
    Wire::BaseSkillLevels(s2c::BaseSkillLevels { unit_id: 0x0403_0201, skills }).encode()
}
fn missile(missile: u16) -> Vec<u8> {
    let new = s2c::Missile {
        zero_01: 0,
        missile,
        x: 1,
        y: 2,
        first_x: 3,
        first_y: 4,
        current_frame: 5,
        unit_type: 1,
        unit_id: 9,
        level: 6,
        pierce: 7,
    };
    Wire::Missile(new).encode()
}

/// `given` with 1.14d's number for [`MOVED`] at `at`.
fn moved(given: &[u8], at: usize) -> [Vec<u8>; 1] {
    let mut out = given.to_vec();
    out[at..at + 2].copy_from_slice(&NOW);
    [out]
}

#[test]
fn a_skill_gets_its_1_14d_number() {
    let mut game = Game::new();
    for (given, at) in [
        (level(MOVED), 7),
        (quantity(MOVED), 7),
        (hand(MOVED), 7),
        (on_unit(false, 0, MOVED), 6),
        (on_unit(true, 1, MOVED), 6),
        (at_point(false, 0, MOVED.into()), 6),
        (at_point(true, 1, MOVED.into()), 6),
        (stop(MOVED), 6),
        (event(1, MOVED), 2),
    ] {
        assert_eq!(game.server(&given), moved(&given, at), "0x{:02X}", given[0]);
    }
    for given in [level(5), quantity(5), hand(5), on_unit(false, 0, 5), at_point(false, 0, 5), stop(5), event(1, 5)] {
        assert_eq!(game.server(&given), [given.as_slice()], "0x{:02X}", given[0]);
    }
    assert!(game.world_is_quiet());
}

#[test]
fn a_skill_that_only_d2r_has_is_left_out() {
    assert_eq!(tables().maps().to_classic(Table::Skills, GONE.into()), Classic::Dropped);
    for skill in [GONE, UNKNOWN, 0xFFFF] {
        let mut game = Game::new();
        for given in [
            level(skill),
            quantity(skill),
            on_unit(false, 0, skill),
            on_unit(true, 0, skill),
            at_point(false, 1, skill.into()),
            at_point(true, 1, skill.into()),
            stop(skill),
            event(1, skill),
        ] {
            assert_eq!(game.server(&given), NONE, "0x{:02X} {skill}", given[0]);
            assert_eq!(game.skipped(true, given[0]), 1);
        }
    }
    // The low half alone would be a skill.
    assert_eq!(Game::new().server(&at_point(true, 1, 0x1_0005)), NONE);
}

#[test]
fn a_cast_that_only_d2r_has_is_shown_as_its_stand_in() {
    let mut game = Game::new();
    for (native, classic) in STAND_INS {
        for cast in [|skill| on_unit(false, 0, skill), |skill| on_unit(true, 0, skill)] {
            assert_eq!(game.server(&cast(native)), [cast(classic)]);
        }
        for queued in [false, true] {
            assert_eq!(game.server(&at_point(queued, 0, native.into())), [at_point(queued, 0, classic.into())]);
        }
    }
    assert!(game.world_is_quiet());
}

#[test]
fn a_stand_in_is_no_skill_that_the_player_has() {
    for (native, _) in STAND_INS {
        let mut game = Game::new();
        for given in [level(native), quantity(native), stop(native), event(1, native), skills(&[(native, 2)])] {
            assert_eq!(game.server(&given), NONE, "0x{:02X} {native}", given[0]);
        }
        assert_eq!(game.server(&hand(native)), game.server(&hand(GONE)));
    }
}

#[test]
fn a_hand_with_a_skill_that_only_d2r_has_holds_the_attack() {
    let mut game = Game::new();
    assert_eq!(game.server(&hand(GONE)), [[0x23, 0, 9, 0, 0, 0, 1, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF]]);
    assert_eq!(game.skipped(true, 0x23), 1);
    assert_eq!(game.server(&hand(UNKNOWN)), NONE);
}

#[test]
fn a_shrine_is_no_skill() {
    let mut game = Game::new();
    for player in [u32::from(GONE), 5000, 0xFFFF_FFF0] {
        let given = at_point(false, 2, player);
        assert_eq!(game.server(&given), [given.as_slice()]);
    }
}

#[test]
fn a_player_never_gets_an_animation_that_players_do_not_have() {
    for (anim, starts, shown) in [(19, true, true), (20, true, false), (255, true, false), (20, false, true)] {
        let mut game = game_with(5, SkillRow { anim, charges: false, starts });
        for given in [on_unit(false, 0, 5), at_point(false, 0, 5)] {
            assert_eq!(game.server(&given).len(), usize::from(anim < 20), "0x{:02X} {anim}", given[0]);
        }
        for given in [on_unit(true, 0, 5), at_point(true, 0, 5)] {
            assert_eq!(game.server(&given).len(), usize::from(shown), "0x{:02X} {anim}", given[0]);
        }
        for given in [on_unit(false, 1, 5), at_point(false, 1, 5), on_unit(true, 1, 5), at_point(true, 1, 5)] {
            assert_eq!(game.server(&given), [given.as_slice()], "a monster may");
        }
    }
}

#[test]
fn a_hotkey_keeps_its_hand_and_loses_a_skill_that_1_14d_does_not_have() {
    let mut game = Game::new();
    let key = |skill, hand| Wire::SkillHotkey(s2c::SkillHotkey { slot: 3, skill, hand, item_id: 0x0403_0201 }).encode();
    let sent = |low, high| [[0x7B, 3, low, high, 1, 2, 3, 4]];
    assert_eq!(game.server(&key(5, 0)), sent(5, 0));
    assert_eq!(game.server(&key(MOVED, 8)), sent(0x65, 0x81));
    for skill in [GONE, UNKNOWN, 0xFFF] {
        assert_eq!(game.server(&key(skill, 8)), sent(0xFF, 0x8F), "{skill}");
    }
    assert_eq!(game.skipped(true, 0x7B), 2, "an empty one is nothing lost");
}

#[test]
fn a_heros_skills_lose_those_that_1_14d_does_not_have() {
    let mut game = Game::new();
    let sent = game.server(&skills(&[(5, 1), (GONE, 2), (MOVED, 3), (UNKNOWN, 4)]));
    assert_eq!(sent, [[0x94, 2, 1, 2, 3, 4, 5, 0, 1, 0x65, 0x01, 3]]);
    assert_eq!(game.skipped(true, 0x94), 2);
    assert_eq!(game.server(&skills(&[(GONE, 2)])), NONE, "the engine waits for ever on an empty one");
    assert_eq!(game.skipped(true, 0x94), 4, "the skill and the message");
    assert_eq!(game.server(&skills(&[])), NONE);
    assert_eq!(game.skipped(true, 0x94), 5);
}

#[test]
fn a_hero_with_more_skills_than_one_message_holds_gets_two() {
    let list: Vec<_> = (0..255).map(|skill| (skill, 1)).collect();
    let sent = Game::new().server(&skills(&list));
    assert_eq!(sent, [skills(&list[..168]), skills(&list[168..])]);
    assert!(sent.iter().all(|one| one.len() <= 512));
}

#[test]
fn charges_are_one_to_three() {
    // Skill 7 has charges here, 8 has not.
    let mut game = Game::new();
    for param in [1, 2, 3] {
        assert_eq!(game.server(&event(param, 7)), [event(param, 7)]);
    }
    for param in [0, 4, 255] {
        assert_eq!(game.server(&event(param, 7)), NONE);
        assert_eq!(game.server(&event(param, 8)), [event(param, 8)]);
    }
    assert_eq!(game.skipped(true, 0xA3), 3);
}

#[test]
fn a_missile_gets_its_1_14d_number() {
    let mut game = Game::playing();
    assert_eq!(game.server(&missile(5)), [missile(5)]);
    assert_eq!(game.server(&missile(742)), [missile(684)]);
    assert_eq!(game.server(&missile(699)), [missile(620)], "a sigil is a glow on the ground");
    assert_eq!(game.server(&missile(2727)), NONE);
    assert_eq!(game.skipped(true, 0x73), 1);
}
