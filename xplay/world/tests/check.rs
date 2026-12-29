//! Tests for the last-line 1.14d safety checks (`check.rs`, ported from HostMessages.cpp).
// SPDX-License-Identifier: AGPL-3.0-or-later

mod common;

use std::sync::Arc;

use common::{Game, JOIN, NoItems, made_up_rows};
use d2_gs::d2gs_messages::{ServerMessage, ServerOwnerLayout, s2c};
use d2_gs::d2gs_send::{ChatStart, chat_start};
use xplay_core::abi::Reason;
use xplay_core::maps::MapBundle;
use xplay_core::translate::ServerMessage as Msg;
use xplay_world::{Tables, World};

#[test]
fn unit_type_checks_allow_valid_and_drop_invalid_types() {
    let mut game = Game::new();

    // HasUnitType messages: 0..4 pass, 5 (warp, except 0x0A) and >= 6 are dropped.
    let ok_sound = ServerMessage::PlaySound(s2c::PlaySound { unit_type: 1, unit_id: 5, sound: 1 }).encode();
    let warp_sound = ServerMessage::PlaySound(s2c::PlaySound { unit_type: 5, unit_id: 5, sound: 1 }).encode();
    let oob_sound = ServerMessage::PlaySound(s2c::PlaySound { unit_type: 6, unit_id: 5, sound: 1 }).encode();
    assert_eq!(game.server(&ok_sound), vec![ok_sound]);
    assert!(game.server(&warp_sound).is_empty());
    assert!(game.server(&oob_sound).is_empty());
    assert_eq!(game.skipped(true, 0x2C), 2);

    // 0x0A allows WARP (5) but drops >= 6.
    let ok_rm = ServerMessage::RemoveUnit(s2c::RemoveUnit { unit_type: 5, unit_id: 7 }).encode();
    let bad_rm = ServerMessage::RemoveUnit(s2c::RemoveUnit { unit_type: 6, unit_id: 7 }).encode();
    assert_eq!(game.server(&ok_rm), vec![ok_rm]);
    assert!(game.server(&bad_rm).is_empty());

    // 0x09 requires WARP (5), 0x8A requires MONSTER (1), 0x0B requires PLAYER (0) and only once.
    let ok_warp = ServerMessage::AssignWarp(s2c::AssignWarp { unit_type: 5, unit_id: 1, class_id: 0, x: 10, y: 20 }).encode();
    let bad_warp = ServerMessage::AssignWarp(s2c::AssignWarp { unit_type: 1, unit_id: 1, class_id: 0, x: 10, y: 20 }).encode();
    assert_eq!(game.server(&ok_warp), vec![ok_warp]);
    assert!(game.server(&bad_warp).is_empty());

    let ok_hail = ServerMessage::NpcWantsInteract(s2c::NpcWantsInteract { unit_type: 1, unit_id: 5 }).encode();
    let bad_hail = ServerMessage::NpcWantsInteract(s2c::NpcWantsInteract { unit_type: 0, unit_id: 5 }).encode();
    assert_eq!(game.server(&ok_hail), vec![ok_hail]);
    assert!(game.server(&bad_hail).is_empty());

    let bad_hs = ServerMessage::GameHandshake(s2c::GameHandshake { unit_type: 1, unit_id: 1 }).encode();
    assert!(game.server(&bad_hs).is_empty());
    let ok_hs = ServerMessage::GameHandshake(s2c::GameHandshake { unit_type: 0, unit_id: 1 }).encode();
    assert_eq!(game.server(&ok_hs), vec![ok_hs.clone()]);
    assert!(game.server(&ok_hs).is_empty(), "second 0x0B dropped");
}

#[test]
fn colors_difficulty_act_level_cutscene_environment_and_modifiers_are_checked() {
    let mut game = Game::playing();

    // 0x01 difficulty < 3
    let ok_diff = ServerMessage::GameFlags(s2c::GameFlags { difficulty: 2, arena_flags: 0, expansion: 1, ladder: 0 }).encode();
    let bad_diff = ServerMessage::GameFlags(s2c::GameFlags { difficulty: 3, arena_flags: 0, expansion: 1, ladder: 0 }).encode();
    assert_eq!(game.server(&ok_diff), vec![ok_diff]);
    assert!(game.server(&bad_diff).is_empty());

    // 0x03 act < 5, town_area < 137 (138 dropped; 137 is Reason::Area Fault)
    let ok_act = ServerMessage::LoadAct(s2c::LoadAct { act: 4, game_seed: 1, town_area: 109, object_seed: 2 }).encode();
    let bad_act = ServerMessage::LoadAct(s2c::LoadAct { act: 5, game_seed: 1, town_area: 1, object_seed: 2 }).encode();
    let bad_town = ServerMessage::LoadAct(s2c::LoadAct { act: 0, game_seed: 1, town_area: 138, object_seed: 2 }).encode();
    assert_eq!(game.server(&ok_act), vec![ok_act]);
    assert!(game.server(&bad_act).is_empty());
    assert!(game.server(&bad_town).is_empty());

    // 0x07 / 0x08 area in 1..=136
    let ok_rm = ServerMessage::RoomRemove(s2c::RoomRemove { x: 1, y: 2, area: 136 }).encode();
    let zero_rm = ServerMessage::RoomRemove(s2c::RoomRemove { x: 1, y: 2, area: 0 }).encode();
    let oob_rm = ServerMessage::RoomRemove(s2c::RoomRemove { x: 1, y: 2, area: 137 }).encode();
    assert_eq!(game.server(&ok_rm), vec![ok_rm]);
    assert!(game.server(&zero_rm).is_empty());
    assert!(game.server(&oob_rm).is_empty());

    // 0x26 color < 19 for types 1, 4, 7; >= 19 allowed for other types; unit_type < 6
    let ok_chat = chat_start(&ChatStart {
        message_type: 1,
        language: 0,
        sub_type: 2,
        guid: 0,
        message_color: 18,
        color: 0,
        name: b"A",
        message: b"hi",
    })
    .unwrap();
    let bad_chat_color = chat_start(&ChatStart {
        message_type: 1,
        language: 0,
        sub_type: 2,
        guid: 0,
        message_color: 19,
        color: 0,
        name: b"A",
        message: b"hi",
    })
    .unwrap();
    let other_type_color = chat_start(&ChatStart {
        message_type: 2,
        language: 0,
        sub_type: 2,
        guid: 0,
        message_color: 25,
        color: 0,
        name: b"A",
        message: b"hi",
    })
    .unwrap();
    let bad_chat_unit = chat_start(&ChatStart {
        message_type: 1,
        language: 0,
        sub_type: 6,
        guid: 0,
        message_color: 0,
        color: 0,
        name: b"A",
        message: b"hi",
    })
    .unwrap();
    assert_eq!(game.server(&ok_chat), vec![ok_chat]);
    assert!(game.server(&bad_chat_color).is_empty());
    assert_eq!(game.server(&other_type_color), vec![other_type_color]);
    assert!(game.server(&bad_chat_unit).is_empty());

    // 0x5A color < 19 except types 12 and 14
    let make_5a = |event_type: u8, color: u8| {
        let mut payload = vec![0u8; 38];
        payload[0] = color;
        ServerMessage::GameEvent(s2c::GameEvent { event_type, payload }).encode()
    };
    assert_eq!(game.server(&make_5a(2, 18)), vec![make_5a(2, 18)]);
    assert!(game.server(&make_5a(2, 19)).is_empty());
    assert_eq!(game.server(&make_5a(12, 99)), vec![make_5a(12, 99)]);
    assert_eq!(game.server(&make_5a(14, 99)), vec![make_5a(14, 99)]);

    // 0x52 quest steps < 15, 0x5D state < 15, 0x89 quest event < 20
    let ok_qlog = ServerMessage::QuestLog(s2c::QuestLog { quests: vec![14; 41] }).encode();
    let mut bad_q = vec![14; 41];
    bad_q[20] = 15;
    let bad_qlog = ServerMessage::QuestLog(s2c::QuestLog { quests: bad_q }).encode();
    assert_eq!(game.server(&ok_qlog), vec![ok_qlog]);
    assert!(game.server(&bad_qlog).is_empty());

    let ok_5d = ServerMessage::QuestItemState(s2c::QuestItemState { quest: 1, flags: 0, state: 14, value: 0 }).encode();
    let bad_5d = ServerMessage::QuestItemState(s2c::QuestItemState { quest: 1, flags: 0, state: 15, value: 0 }).encode();
    assert_eq!(game.server(&ok_5d), vec![ok_5d]);
    assert!(game.server(&bad_5d).is_empty());

    let ok_89 = ServerMessage::UniqueEvent(s2c::UniqueEvent { event: 19 }).encode();
    let bad_89 = ServerMessage::UniqueEvent(s2c::UniqueEvent { event: 20 }).encode();
    assert_eq!(game.server(&ok_89), vec![ok_89]);
    assert!(game.server(&bad_89).is_empty());

    // 0x61 cutscene < 8
    let ok_61 = ServerMessage::Cinematic(s2c::Cinematic { cinematic: 7 }).encode();
    let bad_61 = ServerMessage::Cinematic(s2c::Cinematic { cinematic: 8 }).encode();
    assert_eq!(game.server(&ok_61), vec![ok_61]);
    assert!(game.server(&bad_61).is_empty());

    // 0x53 environment index < 6 and ticks >= 0
    let ok_53 = ServerMessage::ActTimer(s2c::ActTimer { index: 5, ticks: 0, eclipse: 0 }).encode();
    let bad_53_idx = ServerMessage::ActTimer(s2c::ActTimer { index: 6, ticks: 0, eclipse: 0 }).encode();
    let bad_53_ticks = ServerMessage::ActTimer(s2c::ActTimer { index: 0, ticks: -1, eclipse: 0 }).encode();
    assert_eq!(game.server(&ok_53), vec![ok_53]);
    assert!(game.server(&bad_53_idx).is_empty());
    assert!(game.server(&bad_53_ticks).is_empty());

    // 0x57 monster unique_mods[0..3] < 44
    let ok_57 = ServerMessage::MonsterKind(s2c::MonsterKind {
        unit_id: 5,
        unit_type: 1,
        name_seed: 1,
        unique_mods: vec![43, 43, 43, 99],
        champion: 0,
    })
    .encode();
    let bad_57 = ServerMessage::MonsterKind(s2c::MonsterKind {
        unit_id: 5,
        unit_type: 1,
        name_seed: 1,
        unique_mods: vec![1, 44, 0, 0],
        champion: 0,
    })
    .encode();
    assert_eq!(game.server(&ok_57), vec![ok_57]);
    assert!(game.server(&bad_57).is_empty());
}

#[test]
fn waypoint_cube_hotkey_missile_owner_and_preset_talk_are_checked() {
    let mut game = Game::playing();

    // 0x63 waypoint signature in {0, 0x101, 0x102}
    for sig in [0u16, 0x101, 0x102] {
        let ok = ServerMessage::WaypointMenu(s2c::WaypointMenu { unit_id: 1, data: vec![sig, 0, 0, 0, 0, 0, 0, 0] }).encode();
        assert_eq!(game.server(&ok), vec![ok]);
    }
    let bad_wp = ServerMessage::WaypointMenu(s2c::WaypointMenu { unit_id: 1, data: vec![0x103, 0, 0, 0, 0, 0, 0, 0] }).encode();
    assert!(game.server(&bad_wp).is_empty());

    // 0x58 cube action in {0, 1, 4, 5, 6, 7}
    for action in [0u8, 1, 4, 5, 6, 7] {
        let ok = ServerMessage::UnitActionResult(s2c::UnitActionResult { unit_id: 1, action, success: 1 }).encode();
        assert_eq!(game.server(&ok), vec![ok]);
    }
    for action in [2u8, 3, 8, 255] {
        let bad = ServerMessage::UnitActionResult(s2c::UnitActionResult { unit_id: 1, action, success: 1 }).encode();
        assert!(game.server(&bad).is_empty());
    }

    // 0x7B hotkey slot < 16
    let ok_hk = ServerMessage::SkillHotkey(s2c::SkillHotkey { slot: 15, skill: 5, hand: 0, item_id: 0 }).encode();
    let bad_hk = ServerMessage::SkillHotkey(s2c::SkillHotkey { slot: 16, skill: 5, hand: 0, item_id: 0 }).encode();
    assert_eq!(game.server(&ok_hk), vec![ok_hk]);
    assert!(game.server(&bad_hk).is_empty());

    // 0x73 missile owner unit_type < 6
    let mk_missile = |unit_type| {
        ServerMessage::Missile(s2c::Missile {
            zero_01: 0,
            missile: 5,
            x: 1,
            y: 2,
            first_x: 3,
            first_y: 4,
            current_frame: 0,
            unit_type,
            unit_id: 9,
            level: 1,
            pierce: 0,
        })
        .encode()
    };
    assert_eq!(game.server(&mk_missile(5)), vec![mk_missile(5)]);
    assert!(game.server(&mk_missile(6)).is_empty());

    // 0x27 preset talk: monster count < 8; non-monster/non-object needs prior overhead buffer
    let mut bad_clear = vec![0u8; 40];
    bad_clear[0] = 0x27;
    bad_clear[1] = 0;
    assert!(game.server(&bad_clear).is_empty());

    let mut bad_count = vec![0u8; 40];
    bad_count[0] = 0x27;
    bad_count[1] = 1;
    bad_count[6] = 8;
    assert!(game.server(&bad_count).is_empty());

    let mut ok_talk = vec![0u8; 40];
    ok_talk[0] = 0x27;
    ok_talk[1] = 1;
    ok_talk[6] = 7;
    assert_eq!(game.server(&ok_talk), vec![ok_talk]);
    assert_eq!(game.server(&bad_clear), vec![bad_clear]);
}

#[test]
fn unit_messages_monster_messages_path_types_and_object_modes_are_checked() {
    // Configure object 5 with only modes 0 and 1 enabled (mask 0b0000_0011).
    let maps = Arc::new(MapBundle::median().unwrap());
    let mut rows = made_up_rows(&maps);
    rows.objects[5] = 0b0000_0011;
    let mut game = Game { world: World::new(Arc::new(Tables::new(maps, rows).unwrap()), NoItems::default(), JOIN) };

    // Spawn object 5 at GUID 77 with mode 1 (allowed), then check 0x0E with mode 1 vs mode 2.
    let obj51 = ServerMessage::WorldObject(s2c::WorldObject {
        unit_type: 2,
        unit_id: 77,
        object: 5,
        x: 10,
        y: 20,
        object_param: 1,
        interact_type: 0,
    })
    .encode();
    assert_eq!(game.server(&obj51), vec![obj51]);

    let ok_obj_0e =
        ServerOwnerLayout::ObjectState(s2c::ObjectState { unit_type: 2, unit_id: 77, message: 3, targetable: 1, anim_mode: 1 })
            .encode();
    let bad_obj_mode =
        ServerOwnerLayout::ObjectState(s2c::ObjectState { unit_type: 2, unit_id: 77, message: 3, targetable: 1, anim_mode: 2 })
            .encode();
    let bad_obj_0c =
        ServerOwnerLayout::UnitHit(s2c::UnitHit { unit_type: 2, unit_id: 77, message: 3, hit_class: 0, life: 0 }).encode();
    assert_eq!(game.server(&ok_obj_0e), vec![ok_obj_0e]);
    assert!(game.server(&bad_obj_mode).is_empty());
    assert!(game.server(&bad_obj_0c).is_empty());

    // 0x0C..=0x10 player messages, item modes, target_type, non-moving move
    let ok_player_0c =
        ServerOwnerLayout::UnitHit(s2c::UnitHit { unit_type: 0, unit_id: 1, message: 0, hit_class: 0, life: 100 }).encode();
    let bad_player_0c =
        ServerOwnerLayout::UnitHit(s2c::UnitHit { unit_type: 0, unit_id: 1, message: 3, hit_class: 0, life: 100 }).encode();
    assert_eq!(game.server(&ok_player_0c), vec![ok_player_0c]);
    assert!(game.server(&bad_player_0c).is_empty());

    let bad_item_mode =
        ServerOwnerLayout::ObjectState(s2c::ObjectState { unit_type: 4, unit_id: 1, message: 2, targetable: 0, anim_mode: 7 })
            .encode();
    assert!(game.server(&bad_item_mode).is_empty());

    let bad_move_obj = ServerMessage::PlayerMove(s2c::PlayerMove {
        unit_type: 2,
        unit_id: 77,
        flags: 3,
        target_x: 1,
        target_y: 1,
        hit_class: 0,
        x: 1,
        y: 1,
    })
    .encode();
    assert!(game.server(&bad_move_obj).is_empty());

    let bad_target_10 = ServerOwnerLayout::PlayerToTarget(s2c::PlayerToTarget {
        unit_type: 1,
        unit_id: 5,
        flags: 1,
        target_type: 6,
        target_id: 1,
        x: 1,
        y: 1,
    })
    .encode();
    assert!(game.server(&bad_target_10).is_empty());

    // 0x67 / 0x68 path types (0x65 Duriel's leap allowed; 4, 10, 14, >= 17 dropped) & monster messages
    let mk_67 = |message, path_type| {
        ServerMessage::NpcMove(s2c::NpcMove {
            unit_id: 5,
            message,
            x: 10,
            y: 20,
            life: 100,
            hit_class: 0,
            path_type,
            velocity: 4,
            max_distance: 2,
        })
        .encode()
    };
    assert_eq!(game.server(&mk_67(1, 0x65)), vec![mk_67(1, 0x65)]);
    assert_eq!(game.server(&mk_67(29, 16)), vec![mk_67(29, 16)]);
    for bad_path in [4u8, 10, 14, 17, 0x64] {
        assert!(game.server(&mk_67(1, bad_path)).is_empty(), "path {bad_path}");
    }
    for bad_msg in [0x15u8, 0x16, 30] {
        assert!(game.server(&mk_67(bad_msg, 1)).is_empty(), "msg {bad_msg}");
    }

    // 0x68 target_type >= 6 dropped
    let bad_68 = ServerMessage::NpcMoveToTarget(s2c::NpcMoveToTarget {
        unit_id: 5,
        message: 1,
        x: 10,
        y: 20,
        target_type: 6,
        target_id: 1,
        life: 100,
        hit_class: 0,
        path_type: 1,
        velocity: 4,
        max_distance: 2,
    })
    .encode();
    assert!(game.server(&bad_68).is_empty());
}

#[test]
fn warp_batch_positions_guids_and_f7_blocked_opcodes_are_checked() {
    let mut game = Game::new();

    // 0x15 warp: non-moving unit or zero coordinate dropped
    let ok_15 = ServerMessage::Reassign(s2c::Reassign { unit_type: 0, unit_id: 1, x: 10, y: 20, reassign: 1 }).encode();
    let bad_15_zero = ServerMessage::Reassign(s2c::Reassign { unit_type: 0, unit_id: 1, x: 0, y: 20, reassign: 1 }).encode();
    let bad_15_obj = ServerMessage::Reassign(s2c::Reassign { unit_type: 2, unit_id: 1, x: 10, y: 20, reassign: 1 }).encode();
    assert_eq!(game.server(&ok_15), vec![ok_15]);
    assert!(game.server(&bad_15_zero).is_empty());
    assert!(game.server(&bad_15_obj).is_empty());

    // 0x16 batch positions: count 0 or truncated or non-moving entry dropped
    let bad_16_count = vec![0x16, 13, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0];
    let bad_16_type = vec![0x16, 13, 0, 1, 2, 1, 0, 0, 0, 1, 0, 1, 0];
    assert!(game.server(&bad_16_count).is_empty());
    assert!(game.server(&bad_16_type).is_empty());

    // GUID -1 dropped on 0x09, 0x51, 0x59, 0x5C; respawning own player in 0x59 dropped
    let bad_5c = ServerMessage::PlayerLeft(s2c::PlayerLeft { unit_id: u32::MAX }).encode();
    assert!(game.server(&bad_5c).is_empty());
    game.server(&ServerMessage::GameHandshake(s2c::GameHandshake { unit_type: 0, unit_id: 42 }).encode());
    let respawn_own = ServerMessage::CreatePlayer(s2c::CreatePlayer {
        unit_id: 42,
        class_id: 1,
        name: b"Self\0\0\0\0\0\0\0\0\0\0\0\0".to_vec(),
        x: 10,
        y: 20,
    })
    .encode();
    assert!(game.server(&respawn_own).is_empty());

    // F7: 0x2B ends with Protocol Fault; 0xA6 (refused) and 0xAE (dropped) never reach the engine.
    let p2b = [0x2Bu8; 16];
    assert_eq!(game.both(Msg::Packet(&p2b)).unwrap_err().reason, Reason::Protocol);

    let pa6 = [0xA6u8, 0, 6, 0, 0, 0];
    assert!(game.server(&pa6).is_empty());
    assert_eq!(game.skipped(true, 0xA6), 1);

    let pae = [0xAEu8, 0, 0];
    assert!(game.server(&pae).is_empty());
    assert_eq!(game.skipped(true, 0xAE), 1);

    // 0x9C and 0x9D are handed to the ItemTranslator.
    let mut item_9c = vec![0u8; 16];
    item_9c[0] = 0x9C;
    item_9c[2] = 16;
    assert_eq!(game.server(&item_9c), vec![item_9c]);
    let mut item_9d = vec![0u8; 20];
    item_9d[0] = 0x9D;
    item_9d[2] = 20;
    assert_eq!(game.server(&item_9d), vec![item_9d]);
}

#[test]
fn casts_progress_and_assign_npc_unit_and_target_types_and_guid_are_checked() {
    use d2_gs::skill_casts::CastPacket;

    let mut game = Game::playing();

    // 0x4C, 0x99: moving caster + target_type < 6 passes; non-moving caster (object/item) or target_type >= 6 dropped.
    for queued in [false, true] {
        let ok = CastPacket::OnUnit {
            queued,
            unit_type: 1,
            unit_id: 9,
            skill: 5,
            level: 1,
            target_type: 5,
            target_id: 8,
            item_effect: 0,
        }
        .encode();
        assert_eq!(game.server(&ok), vec![ok]);

        for bad_caster in [2u8, 4, 5, 6] {
            let bad = CastPacket::OnUnit {
                queued,
                unit_type: bad_caster,
                unit_id: 9,
                skill: 5,
                level: 1,
                target_type: 1,
                target_id: 8,
                item_effect: 0,
            }
            .encode();
            assert!(game.server(&bad).is_empty(), "queued={queued} caster={bad_caster}");
        }

        let bad_target = CastPacket::OnUnit {
            queued,
            unit_type: 1,
            unit_id: 9,
            skill: 5,
            level: 1,
            target_type: 6,
            target_id: 8,
            item_effect: 0,
        }
        .encode();
        assert!(game.server(&bad_target).is_empty(), "queued={queued} target=6");
    }

    // 0x4D: object (2) is a shrine (allowed); item (4) and warp (5) are dropped.
    let shrine_4d =
        CastPacket::AtPoint { queued: false, unit_type: 2, unit_id: 9, skill: 123, level: 1, x: 10, y: 20, item_effect: 0 }
            .encode();
    assert_eq!(game.server(&shrine_4d), vec![shrine_4d]);
    for bad_caster in [4u8, 5, 6] {
        let bad = CastPacket::AtPoint {
            queued: false,
            unit_type: bad_caster,
            unit_id: 9,
            skill: 5,
            level: 1,
            x: 10,
            y: 20,
            item_effect: 0,
        }
        .encode();
        assert!(game.server(&bad).is_empty(), "0x4D caster={bad_caster}");
    }

    // 0x9A: moving caster passes; object (2) and item (4) cannot cast and are dropped.
    let ok_9a =
        CastPacket::AtPoint { queued: true, unit_type: 0, unit_id: 9, skill: 5, level: 1, x: 10, y: 20, item_effect: 0 }.encode();
    assert_eq!(game.server(&ok_9a), vec![ok_9a]);
    for bad_caster in [2u8, 4, 5, 6] {
        let bad = CastPacket::AtPoint {
            queued: true,
            unit_type: bad_caster,
            unit_id: 9,
            skill: 5,
            level: 1,
            x: 10,
            y: 20,
            item_effect: 0,
        }
        .encode();
        assert!(game.server(&bad).is_empty(), "0x9A caster={bad_caster}");
    }

    // 0xA3: moving caster + target_type < 6 passes; non-moving caster or target_type >= 6 dropped.
    let ok_a3 = ServerMessage::QueueSkillEvent(s2c::QueueSkillEvent {
        param: 1,
        skill: 8,
        level: 1,
        unit_type: 0,
        unit_id: 9,
        target_type: 5,
        target_id: 8,
        x: 1,
        y: 2,
    })
    .encode();
    assert_eq!(game.server(&ok_a3), vec![ok_a3]);
    let bad_a3_caster = ServerMessage::QueueSkillEvent(s2c::QueueSkillEvent {
        param: 1,
        skill: 8,
        level: 1,
        unit_type: 2,
        unit_id: 9,
        target_type: 1,
        target_id: 8,
        x: 1,
        y: 2,
    })
    .encode();
    let bad_a3_target = ServerMessage::QueueSkillEvent(s2c::QueueSkillEvent {
        param: 1,
        skill: 8,
        level: 1,
        unit_type: 0,
        unit_id: 9,
        target_type: 6,
        target_id: 8,
        x: 1,
        y: 2,
    })
    .encode();
    assert!(game.server(&bad_a3_caster).is_empty());
    assert!(game.server(&bad_a3_target).is_empty());

    // 0xA5: moving caster passes; non-moving caster (object/item) dropped.
    let ok_a5 = ServerMessage::QueueSkillStop(s2c::QueueSkillStop { unit_type: 1, unit_id: 9, skill: 5 }).encode();
    let bad_a5 = ServerMessage::QueueSkillStop(s2c::QueueSkillStop { unit_type: 2, unit_id: 9, skill: 5 }).encode();
    assert_eq!(game.server(&ok_a5), vec![ok_a5]);
    assert!(game.server(&bad_a5).is_empty());

    // 0xAC: valid unit_id passes; unit_id 0xFFFFFFFF is dropped.
    let mut ok_ac = vec![0u8; 14];
    ok_ac[0] = 0xAC;
    ok_ac[1..5].copy_from_slice(&10u32.to_le_bytes());
    ok_ac[5..7].copy_from_slice(&1u16.to_le_bytes());
    ok_ac[7..9].copy_from_slice(&10u16.to_le_bytes());
    ok_ac[9..11].copy_from_slice(&20u16.to_le_bytes());
    ok_ac[11] = 100;
    ok_ac[12] = 14;
    assert_eq!(game.server(&ok_ac), vec![ok_ac.clone()]);

    let mut bad_ac_guid = ok_ac;
    bad_ac_guid[1..5].copy_from_slice(&u32::MAX.to_le_bytes());
    assert!(game.server(&bad_ac_guid).is_empty());
    assert_eq!(game.skipped(true, 0xAC), 1);
}

#[test]
fn what_needs_the_own_player_waits_for_it_and_never_loses_it() {
    let early: [&[u8]; 4] = [&[0x19, 5], &[0x1D, 0, 0, 5], &[0x5F, 1, 0, 0, 0], &[0x58, 1, 0, 0, 0, 5, 1]];
    for p in early {
        let mut game = Game::new();
        assert!(game.server(p).is_empty(), "0x{:02X} without a player", p[0]);
        assert_eq!(game.skipped(true, p[0]), 1);
        assert_eq!(Game::playing().server(p).len(), 1, "0x{:02X} with a player", p[0]);
    }

    let mut gone = vec![0x0A, 0];
    gone.extend_from_slice(&common::OWN.to_le_bytes());
    let mut game = Game::playing();
    assert!(game.server(&gone).is_empty());
    let other = [0x0A, 0, 9, 0, 0, 0];
    assert_eq!(game.server(&other), vec![other.to_vec()]);
}

#[test]
fn a_use_cursor_is_one_of_the_engines_pictures_or_cleared() {
    for (picture, skill, passes) in [(0u8, 0u8, true), (9, 0, true), (0xFF, 0xFF, true), (10, 0, false), (0xFF, 0, false)] {
        let p = [0x3F, picture, 1, 0, 0, 0, skill, skill];
        assert_eq!(Game::playing().server(&p).len(), usize::from(passes), "picture {picture}, skill {skill:#x}");
    }
}
