//! Tests for server-to-client plain and pass translation (`plain.rs`).
// SPDX-License-Identifier: AGPL-3.0-or-later

mod common;

use common::Game;
use d2_gs::d2gs_messages::{SERVER_WIDTHS, ServerMessage, ServerOwnerLayout, c2s, s2c};
use d2_gs::d2gs_send::{ChatStart, chat_start};
use xplay_core::abi::Reason;
use xplay_core::maps::{Classic, Table};
use xplay_core::translate::{Output, ServerMessage as Msg, Translator};
use xplay_world::rules::{Rule, server_rule};

fn valid_s2c_pass(id: u8) -> Vec<u8> {
    match id {
        0x01 => ServerMessage::GameFlags(s2c::GameFlags { difficulty: 1, arena_flags: 0, expansion: 1, ladder: 1 }).encode(),
        0x03 => ServerMessage::LoadAct(s2c::LoadAct { act: 0, game_seed: 1, town_area: 1, object_seed: 2 }).encode(),
        0x07 => ServerMessage::RoomAdd(s2c::RoomAdd { x: 10, y: 20, area: 1 }).encode(),
        0x08 => ServerMessage::RoomRemove(s2c::RoomRemove { x: 10, y: 20, area: 1 }).encode(),
        0x09 => ServerMessage::AssignWarp(s2c::AssignWarp { unit_type: 5, unit_id: 1, class_id: 2, x: 10, y: 20 }).encode(),
        0x0A => ServerMessage::RemoveUnit(s2c::RemoveUnit { unit_type: 1, unit_id: 99 }).encode(),
        0x0B => ServerMessage::GameHandshake(s2c::GameHandshake { unit_type: 0, unit_id: 1 }).encode(),
        0x0C => {
            ServerOwnerLayout::UnitHit(s2c::UnitHit { unit_type: 1, unit_id: 5, message: 1, hit_class: 0, life: 100 }).encode()
        }
        0x0D => ServerOwnerLayout::PlayerHit(s2c::PlayerHit {
            unit_type: 1,
            unit_id: 5,
            hit_class: 1,
            x: 10,
            y: 20,
            hit_type: 0,
            life: 100,
        })
        .encode(),
        0x0E => {
            ServerOwnerLayout::ObjectState(s2c::ObjectState { unit_type: 1, unit_id: 5, message: 1, targetable: 0, anim_mode: 0 })
                .encode()
        }
        0x0F => ServerMessage::PlayerMove(s2c::PlayerMove {
            unit_type: 1,
            unit_id: 5,
            flags: 1,
            target_x: 10,
            target_y: 20,
            hit_class: 0,
            x: 9,
            y: 19,
        })
        .encode(),
        0x10 => ServerOwnerLayout::PlayerToTarget(s2c::PlayerToTarget {
            unit_type: 1,
            unit_id: 5,
            flags: 1,
            target_type: 0,
            target_id: 1,
            x: 9,
            y: 19,
        })
        .encode(),
        0x15 => ServerMessage::Reassign(s2c::Reassign { unit_type: 0, unit_id: 1, x: 10, y: 20, reassign: 1 }).encode(),
        0x16 => {
            let mut p = vec![0x16, 13, 0, 1, 0];
            p.extend_from_slice(&1u32.to_le_bytes());
            p.extend_from_slice(&10u16.to_le_bytes());
            p.extend_from_slice(&20u16.to_le_bytes());
            p
        }
        0x26 => ServerMessage::Chat(s2c::Chat {
            chat_type: 1,
            language: 0,
            unit_type: 2,
            unit_id: 0,
            message_color: 0,
            name_color: 0,
            name: b"Hero".to_vec(),
            message: b"hello".to_vec(),
        })
        .encode(),
        0x27 => {
            let mut p = Vec::with_capacity(40);
            p.extend_from_slice(&[0x27, 1]);
            p.extend_from_slice(&5u32.to_le_bytes());
            p.push(1);
            p.resize(40, 0);
            p
        }
        0x28 => ServerMessage::QuestInfo(s2c::QuestInfo { unit_type: 6, unit_id: 0, terminate_type: 0, data: vec![0xAA; 96] })
            .encode(),
        0x2C => ServerMessage::PlaySound(s2c::PlaySound { unit_type: 0, unit_id: 1, sound: 0x19 }).encode(),
        0x42 => ServerMessage::ClearCursor(s2c::ClearCursor { unit_type: 0, unit_id: 1 }).encode(),
        0x47 => ServerMessage::Relator1(s2c::Relator1 { unit_type: 0, zero_02: 0, unit_id: 1, zero_07: 0 }).encode(),
        0x48 => ServerMessage::Relator2(s2c::Relator2 { unit_type: 0, zero_02: 0, unit_id: 1, zero_07: 0 }).encode(),
        0x52 => ServerMessage::QuestLog(s2c::QuestLog { quests: vec![1; 41] }).encode(),
        0x53 => ServerMessage::ActTimer(s2c::ActTimer { index: 2, ticks: 100, eclipse: 0 }).encode(),
        0x57 => ServerMessage::MonsterKind(s2c::MonsterKind {
            unit_id: 5,
            unit_type: 1,
            name_seed: 7,
            unique_mods: vec![1, 2, 3, 0],
            champion: 0,
        })
        .encode(),
        0x58 => ServerMessage::UnitActionResult(s2c::UnitActionResult { unit_id: 5, action: 0, success: 1 }).encode(),
        0x5C => ServerMessage::PlayerLeft(s2c::PlayerLeft { unit_id: 2 }).encode(),
        0x5E => ServerMessage::QuestIntroFlags(s2c::QuestIntroFlags { flags: vec![1; 37] }).encode(),
        0x61 => ServerMessage::Cinematic(s2c::Cinematic { cinematic: 1 }).encode(),
        0x63 => ServerMessage::WaypointMenu(s2c::WaypointMenu { unit_id: 9, data: vec![0x0102, 1, 0, 0, 0, 0, 0, 0] }).encode(),
        0x67 => ServerMessage::NpcMove(s2c::NpcMove {
            unit_id: 5,
            message: 1,
            x: 10,
            y: 20,
            life: 100,
            hit_class: 0,
            path_type: 1,
            velocity: 4,
            max_distance: 2,
        })
        .encode(),
        0x68 => ServerMessage::NpcMoveToTarget(s2c::NpcMoveToTarget {
            unit_id: 5,
            message: 1,
            x: 10,
            y: 20,
            target_type: 0,
            target_id: 1,
            life: 100,
            hit_class: 0,
            path_type: 1,
            velocity: 4,
            max_distance: 2,
        })
        .encode(),
        0x69 => ServerMessage::NpcState(s2c::NpcState { unit_id: 5, message: 1, x: 10, y: 20, life: 100, hit_class: 0 }).encode(),
        0x6A => {
            ServerMessage::NpcAtTarget(s2c::NpcAtTarget { unit_id: 5, message: 1, target_type: 0, target_id: 1, direction: 2 })
                .encode()
        }
        0x6B => ServerMessage::NpcAction(s2c::NpcAction {
            unit_id: 5,
            message: 1,
            target_x: 10,
            target_y: 20,
            life: 100,
            hit_class: 0,
            x: 9,
            y: 19,
        })
        .encode(),
        0x6C => ServerMessage::NpcAttack(s2c::NpcAttack {
            unit_id: 5,
            message: 1,
            target_type: 0,
            target_id: 1,
            life: 100,
            x: 9,
            y: 19,
        })
        .encode(),
        0x6D => ServerMessage::NpcStop(s2c::NpcStop { unit_id: 5, x: 10, y: 20, life: 100 }).encode(),
        0x76 => ServerMessage::PlayerInProximity(s2c::PlayerInProximity { unit_type: 0, unit_id: 1 }).encode(),
        0x7C => ServerMessage::UseScroll(s2c::UseScroll { unit_type: 4, item_id: 7 }).encode(),
        0x7D => ServerMessage::SetItemState(s2c::SetItemState { unit_type: 4, unit_id: 1, item_id: 7, flag: 1, set: 1 }).encode(),
        0x89 => ServerMessage::UniqueEvent(s2c::UniqueEvent { event: 1 }).encode(),
        0x8A => ServerMessage::NpcWantsInteract(s2c::NpcWantsInteract { unit_type: 1, unit_id: 5 }).encode(),
        0x8E => vec![0x8E, 1, 7, 0, 0, 0, 9, 0, 0, 0],
        0x92 => ServerMessage::TradeUnit(s2c::TradeUnit { unit_type: 0, unit_id: 1 }).encode(),
        0xAB => ServerMessage::UnitHeal(s2c::UnitHeal { unit_type: 1, unit_id: 5, life: 64 }).encode(),
        _ => {
            let width = SERVER_WIDTHS.get(usize::from(id)).copied().and_then(|w| usize::try_from(w).ok()).unwrap_or(1);
            let mut buf = Vec::with_capacity(width);
            buf.push(id);
            for i in 1..width {
                buf.push((i as u8).wrapping_mul(3));
            }
            buf
        }
    }
}

#[test]
fn every_pass_message_from_the_server_goes_through_byte_for_byte() {
    const PASS_IDS: &[u8] = &[
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x15, 0x16, 0x18,
        0x19, 0x1A, 0x1B, 0x1C, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2C, 0x42, 0x47, 0x48, 0x4E, 0x4F, 0x50, 0x52, 0x53, 0x57, 0x58,
        0x5C, 0x5E, 0x5F, 0x61, 0x62, 0x63, 0x65, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79,
        0x7C, 0x7D, 0x7E, 0x82, 0x89, 0x8A, 0x8B, 0x8C, 0x8D, 0x8E, 0x8F, 0x90, 0x91, 0x92, 0x95, 0x96, 0x97, 0x9B, 0xAB, 0xB0,
        0xB4,
    ];
    let expected: Vec<u8> = (0..=u8::MAX).filter(|&id| server_rule(id) == Rule::Pass).collect();
    assert_eq!(PASS_IDS, expected.as_slice(), "all 81 pass rows of PACKETS.md");

    for &id in PASS_IDS {
        let mut game = if id == 0x0B { Game::new() } else { Game::playing() };
        let frame = valid_s2c_pass(id);
        assert_eq!(game.server(&frame), vec![frame.clone()], "pass S2C 0x{id:02X}");
    }
}

#[test]
fn a_new_object_with_the_number_of_a_closed_portal_is_open() {
    let mut game = Game::playing();
    game.server(&[0x51, 2, 9, 0, 0, 0, 0x3B, 0, 10, 0, 20, 0, 0, 137]);
    let click = [0x13, 2, 0, 0, 0, 9, 0, 0, 0];
    assert!(game.engine(&click).is_empty());
    game.server(&[0x51, 2, 9, 0, 0, 0, 5, 0, 10, 0, 20, 0, 0, 0]);
    assert_eq!(game.engine(&click), vec![click.to_vec()]);
}

#[test]
fn overlay_0x11_maps_equal_moved_and_drops_d2r_only_and_unknown() {
    let tables = common::tables();
    let mut game = Game::new();

    let equal = 1u16;
    assert_eq!(tables.maps().to_classic(Table::Overlay, equal.into()), Classic::Same(equal));
    let moved_native = (0..tables.maps().native_rows(Table::Overlay) as u32)
        .find(|&n| matches!(tables.maps().to_classic(Table::Overlay, n), Classic::Same(c) if u32::from(c) != n))
        .unwrap() as u16;
    let moved_classic = tables.classic(Table::Overlay, moved_native.into()).unwrap();
    let d2r_only = (0..tables.maps().native_rows(Table::Overlay) as u32)
        .find(|&n| tables.maps().to_classic(Table::Overlay, n) == Classic::Dropped)
        .unwrap() as u16;
    let unknown = tables.maps().native_rows(Table::Overlay) as u16;

    let mk = |overlay| ServerOwnerLayout::UnitOverlay(s2c::UnitOverlay { unit_type: 0, unit_id: 1, overlay }).encode();
    assert_eq!(game.server(&mk(equal)), vec![mk(equal)]);
    assert_eq!(game.server(&mk(moved_native)), vec![mk(moved_classic)]);
    assert!(game.server(&mk(d2r_only)).is_empty());
    assert!(game.server(&mk(unknown)).is_empty());
    assert_eq!(game.skipped(true, 0x11), 2);
}

#[test]
fn use_stackable_item_0x3f_never_drops_for_skill_and_keeps_ffff() {
    let tables = common::tables();
    let mut game = Game::new();

    let moved_classic = 400u16;
    let moved_native = tables.native(Table::Skills, moved_classic.into()).unwrap();
    let d2r_only = 357u16;
    assert_eq!(tables.maps().to_classic(Table::Skills, d2r_only.into()), Classic::Dropped);
    let unknown = tables.maps().native_rows(Table::Skills) as u16;

    let mk = |cursor, skill| ServerMessage::UseStackableItem(s2c::UseStackableItem { cursor, item_id: 7, skill }).encode();

    assert_eq!(game.server(&mk(1, 6)), vec![mk(1, 6)]);
    assert_eq!(game.server(&mk(1, moved_native)), vec![mk(1, moved_classic)]);
    assert_eq!(game.server(&mk(1, d2r_only)), vec![mk(1, 0)]);
    assert_eq!(game.server(&mk(1, unknown)), vec![mk(1, 0)]);
    assert_eq!(game.server(&mk(0xFF, 0xFFFF)), vec![mk(0xFF, 0xFFFF)]);
    assert_eq!(game.server(&mk(2, 0xFFFF)), vec![mk(2, 0xFFFF)]);
    assert_eq!(game.skipped(true, 0x3F), 0);
}

#[test]
fn world_object_0x51_tracks_class_drops_native_only_and_followups_and_forgets_on_0x0a() {
    let tables = common::tables();
    let mut game = Game::playing();

    // Shared object passes and is remembered.
    let chest = ServerMessage::WorldObject(s2c::WorldObject {
        unit_type: 2,
        unit_id: 100,
        object: 5,
        x: 10,
        y: 20,
        object_param: 0,
        interact_type: 0,
    })
    .encode();
    assert_eq!(game.server(&chest), vec![chest]);

    // 0x60 on a non-portal object (class 5, chest) is left out (F7).
    let bad_portal = ServerMessage::TownPortalState(s2c::TownPortalState { flags: 0, area: 1, unit_id: 100 }).encode();
    assert!(game.server(&bad_portal).is_empty());
    assert_eq!(game.skipped(true, 0x60), 1);

    // After 0x0A forgets object 100, the GUID is forgotten.
    let remove = ServerMessage::RemoveUnit(s2c::RemoveUnit { unit_type: 2, unit_id: 100 }).encode();
    assert_eq!(game.server(&remove), vec![remove]);
    let portal_reused = ServerMessage::WorldObject(s2c::WorldObject {
        unit_type: 2,
        unit_id: 100,
        object: 0x3B,
        x: 10,
        y: 20,
        object_param: 0,
        interact_type: 1,
    })
    .encode();
    assert_eq!(game.server(&portal_reused), vec![portal_reused]);
    assert_eq!(game.server(&bad_portal), vec![bad_portal]);

    // Native-only object (573..586) is left out and remembered; 0x0E, 0x60, 0x82 and 0x0A for it are left out.
    let d2r_only_obj = 573u16;
    assert_eq!(tables.maps().to_classic(Table::Objects, d2r_only_obj.into()), Classic::Dropped);
    let native_only = ServerMessage::WorldObject(s2c::WorldObject {
        unit_type: 2,
        unit_id: 200,
        object: d2r_only_obj,
        x: 10,
        y: 20,
        object_param: 0,
        interact_type: 0,
    })
    .encode();
    assert!(game.server(&native_only).is_empty());
    assert_eq!(game.skipped(true, 0x51), 1);

    let obj_state =
        ServerOwnerLayout::ObjectState(s2c::ObjectState { unit_type: 2, unit_id: 200, message: 3, targetable: 1, anim_mode: 1 })
            .encode();
    assert!(game.server(&obj_state).is_empty());
    assert_eq!(game.skipped(true, 0x0E), 1);

    let tp_state = ServerMessage::TownPortalState(s2c::TownPortalState { flags: 0, area: 1, unit_id: 200 }).encode();
    assert!(game.server(&tp_state).is_empty());
    assert_eq!(game.skipped(true, 0x60), 2);

    let tp_owner = ServerMessage::PortalOwner(s2c::PortalOwner {
        owner_id: 1,
        owner_name: b"Hero\0\0\0\0\0\0\0\0\0\0\0\0".to_vec(),
        portal_id: 200,
        target_portal_id: u32::MAX,
    })
    .encode();
    assert!(game.server(&tp_owner).is_empty());
    assert_eq!(game.skipped(true, 0x82), 1);

    // 0x0A forgets the dropped object so the set does not grow without bound.
    let remove_dropped = ServerMessage::RemoveUnit(s2c::RemoveUnit { unit_type: 2, unit_id: 200 }).encode();
    assert!(game.server(&remove_dropped).is_empty());
    assert_eq!(game.skipped(true, 0x0A), 1);
    assert_eq!(game.server(&remove_dropped), vec![remove_dropped]);

    // Mode >= 8 is rejected.
    let bad_mode = ServerMessage::WorldObject(s2c::WorldObject {
        unit_type: 2,
        unit_id: 300,
        object: 5,
        x: 10,
        y: 20,
        object_param: 8,
        interact_type: 0,
    })
    .encode();
    assert!(game.server(&bad_mode).is_empty());
    assert_eq!(game.skipped(true, 0x51), 2);
}

#[test]
fn portal_to_area_137_is_shown_as_closed_and_clicking_sends_system_notice() {
    let mut game = Game::new();

    // 0x51 portal (0x3B) targeting area 137 is shown (with interact_type 0) and remembered as closed.
    let p51 = ServerMessage::WorldObject(s2c::WorldObject {
        unit_type: 2,
        unit_id: 400,
        object: 0x3B,
        x: 30,
        y: 40,
        object_param: 0,
        interact_type: 137,
    })
    .encode();
    let p51_shown = ServerMessage::WorldObject(s2c::WorldObject {
        unit_type: 2,
        unit_id: 400,
        object: 0x3B,
        x: 30,
        y: 40,
        object_param: 0,
        interact_type: 0,
    })
    .encode();
    assert_eq!(game.server(&p51), vec![p51_shown]);

    // Clicking the closed portal drops C2S 0x13 and sends a 0x26 system chat notice to the engine.
    let click = d2_gs::d2gs_messages::ClientMessage::Interact(c2s::Interact { unit_type: 2, unit_id: 400 }).encode();
    let mut out = Output::default();
    game.world.engine_message(&click, &mut out).unwrap();
    assert!(out.to_server.is_empty());
    let expected_notice = chat_start(&ChatStart {
        message_type: 0x04,
        language: 0,
        sub_type: 0x02,
        guid: 0,
        message_color: 0x04,
        color: 0,
        name: b"",
        message: b"This area exists only in Diablo II: Resurrected.",
    })
    .unwrap();
    assert_eq!(out.to_engine.iter().map(<[u8]>::to_vec).collect::<Vec<_>>(), vec![expected_notice.clone()]);
    assert_eq!(game.skipped(false, 0x13), 1);

    // 0x60 setting area 137 on another portal (0x3C) is dropped and also marks it closed.
    let p51_open = ServerMessage::WorldObject(s2c::WorldObject {
        unit_type: 2,
        unit_id: 401,
        object: 0x3C,
        x: 30,
        y: 40,
        object_param: 0,
        interact_type: 1,
    })
    .encode();
    assert_eq!(game.server(&p51_open), vec![p51_open]);
    let p60_137 = ServerMessage::TownPortalState(s2c::TownPortalState { flags: 0, area: 137, unit_id: 401 }).encode();
    assert!(game.server(&p60_137).is_empty());
    assert_eq!(game.skipped(true, 0x60), 1);

    let click_401 = d2_gs::d2gs_messages::ClientMessage::Interact(c2s::Interact { unit_type: 2, unit_id: 401 }).encode();
    out.clear();
    game.world.engine_message(&click_401, &mut out).unwrap();
    assert!(out.to_server.is_empty());
    assert_eq!(out.to_engine.iter().map(<[u8]>::to_vec).collect::<Vec<_>>(), vec![expected_notice]);

    // Removing the portal via 0x0A forgets its closed state.
    game.server(&ServerMessage::RemoveUnit(s2c::RemoveUnit { unit_type: 2, unit_id: 400 }).encode());
    assert_eq!(game.engine(&click), vec![click]);
}

#[test]
fn warlock_class_7_is_mapped_in_0x59_and_0x5b_and_0x5b_validates_two_texts_and_guild_tag() {
    let mut game = Game::new();

    // 0x59 class 7 -> 2 (F7).
    let p59_warlock = ServerMessage::CreatePlayer(s2c::CreatePlayer {
        unit_id: 50,
        class_id: 7,
        name: b"Warlock\0\0\0\0\0\0\0\0\0".to_vec(),
        x: 10,
        y: 20,
    })
    .encode();
    let p59_necro = ServerMessage::CreatePlayer(s2c::CreatePlayer {
        unit_id: 50,
        class_id: 2,
        name: b"Warlock\0\0\0\0\0\0\0\0\0".to_vec(),
        x: 10,
        y: 20,
    })
    .encode();
    assert_eq!(game.server(&p59_warlock), vec![p59_necro]);

    // Unknown class 8 is dropped.
    let p59_unk = ServerMessage::CreatePlayer(s2c::CreatePlayer {
        unit_id: 51,
        class_id: 8,
        name: b"Bad\0\0\0\0\0\0\0\0\0\0\0\0\0".to_vec(),
        x: 10,
        y: 20,
    })
    .encode();
    assert!(game.server(&p59_unk).is_empty());
    assert_eq!(game.skipped(true, 0x59), 1);

    // 0x5B class 7 -> 2 with two texts (guild_tag <= 3, guild_name <= 27, total >= 36).
    let make_5b = |class_id: u8, tag: &[u8], guild: &[u8]| {
        let mut p = Vec::new();
        p.push(0x5B);
        p.extend_from_slice(&0u16.to_le_bytes());
        p.extend_from_slice(&50u32.to_le_bytes());
        p.push(class_id);
        p.extend_from_slice(b"Warlock\0\0\0\0\0\0\0\0\0");
        p.extend_from_slice(&10u16.to_le_bytes());
        p.extend_from_slice(&0xFFFFu16.to_le_bytes());
        p.extend_from_slice(&0u16.to_le_bytes());
        p.extend_from_slice(&0u16.to_le_bytes());
        p.extend_from_slice(&0u16.to_le_bytes());
        p.extend_from_slice(tag);
        p.extend_from_slice(guild);
        let len = p.len() as u16;
        p[1..3].copy_from_slice(&len.to_le_bytes());
        p
    };

    let p5b_warlock = make_5b(7, b"ABC\0", b"Guild\0");
    let p5b_necro = make_5b(2, b"ABC\0", b"Guild\0");
    assert_eq!(game.server(&p5b_warlock), vec![p5b_necro]);

    // 0x5B with guild tag of 4 characters is dropped.
    assert!(game.server(&make_5b(2, b"ABCD\0", b"Guild\0")).is_empty());
    // 0x5B with only one text (< 36 bytes or missing second NUL) is dropped.
    assert!(game.server(&make_5b(2, b"\0", b"")).is_empty());
    assert!(game.server(&make_5b(2, b"", b"")).is_empty());
    assert_eq!(game.skipped(true, 0x5B), 3);

    // 0x5C forgets the player cleanly.
    let left = ServerMessage::PlayerLeft(s2c::PlayerLeft { unit_id: 50 }).encode();
    assert_eq!(game.server(&left), vec![left]);
}

#[test]
fn game_event_0x5a_maps_killer_classes_and_drops_0x13_and_above() {
    let tables = common::tables();
    let mut game = Game::new();

    let make_5a = |event_type: u8, color: u8, param: u32, param_byte: u8| {
        let mut payload = vec![0u8; 38];
        payload[0] = color;
        payload[1..5].copy_from_slice(&param.to_le_bytes());
        payload[5] = param_byte;
        payload[6..11].copy_from_slice(b"Hero\0");
        ServerMessage::GameEvent(s2c::GameEvent { event_type, payload }).encode()
    };

    // Monster killer: moved monstats maps to 1.14d.
    let moved_classic = 800u16;
    let moved_native = tables.native(Table::MonStats, moved_classic.into()).unwrap();
    assert_eq!(game.server(&make_5a(6, 4, u32::from(moved_native), 1)), vec![make_5a(6, 4, u32::from(moved_classic), 1)]);

    // Monster killer with param == -1 stays.
    let minus_one = make_5a(6, 4, u32::MAX, 1);
    assert_eq!(game.server(&minus_one), vec![minus_one]);

    // Object killer: shared passes; D2R-only object (>= 573) becomes param_byte = 0 with empty killer name.
    let shared_obj = make_5a(6, 4, 11, 2);
    assert_eq!(game.server(&shared_obj), vec![shared_obj]);
    let d2r_obj = make_5a(6, 4, 573, 2);
    let safe_slain = make_5a(6, 4, 0, 0);
    assert_eq!(game.server(&d2r_obj), vec![safe_slain]);

    // Event type 0x13 and above are dropped.
    assert!(game.server(&make_5a(0x13, 0, 0, 0)).is_empty());
    assert!(game.server(&make_5a(0x17, 0, 0, 0)).is_empty());
    assert_eq!(game.skipped(true, 0x5A), 3);
}

#[test]
fn game_event_0x5a_with_a_name_that_does_not_end_is_dropped() {
    let mut game = Game::new();
    let event = |event_type: u8, arg_type: u8, name1: &[u8; 16], name2: &[u8; 16]| {
        let payload = [&[1, 0, 0, 0, 0, arg_type], &name1[..], &name2[..]].concat();
        ServerMessage::GameEvent(s2c::GameEvent { event_type, payload }).encode()
    };
    let (longest, endless) = (b"AAAAAAAAAAAAAAA\0", b"AAAAAAAAAAAAAAAA");
    let whole = event(2, 0, longest, longest);
    assert_eq!(game.server(&whole), vec![whole]);
    // The last two lose the killer's name on the way, which must not make them good.
    let cases = [
        (2, 0, endless, longest),
        (2, 0, longest, endless),
        (12, 0, endless, endless),
        (6, 2, longest, endless),
        (6, 2, endless, longest),
    ];
    for (dropped, (event_type, arg_type, name1, name2)) in (1..).zip(cases) {
        let mut p = event(event_type, arg_type, name1, name2);
        if event_type == 6 {
            p[3..7].copy_from_slice(&573u32.to_le_bytes());
        }
        assert!(game.server(&p).is_empty(), "{p:02X?}");
        assert_eq!(game.skipped(true, 0x5A), dropped);
    }
}

#[test]
fn new_player_0x59_with_a_name_that_does_not_end_is_dropped() {
    let mut game = Game::new();
    let player = |class_id: u8, name: &[u8; 16]| {
        let (unit_id, name) = (60, name.to_vec());
        ServerMessage::CreatePlayer(s2c::CreatePlayer { unit_id, class_id, name, x: 0x1388, y: 0x1388 }).encode()
    };
    let whole = player(0, b"AAAAAAAAAAAAAAA\0");
    assert_eq!(game.server(&whole), vec![whole]);
    // The second class is one that 1.14d shows as another.
    for (dropped, class_id) in (1..).zip([0, 7]) {
        assert!(game.server(&player(class_id, b"AAAAAAAAAAAAAAAA")).is_empty(), "class {class_id}");
        assert_eq!(game.skipped(true, 0x59), dropped);
    }
}

#[test]
fn corpse_assign_0x8e_passes_only_with_0_or_1() {
    let mut game = Game::new();
    let assign = |assign: u8| [0x8E, assign, 7, 0, 0, 0, 9, 0, 0, 0];
    for good in [0, 1] {
        assert_eq!(game.server(&assign(good)), vec![assign(good)]);
    }
    for (dropped, bad) in (1..).zip([2, 0x80, 0xFF]) {
        assert!(game.server(&assign(bad)).is_empty(), "{bad}");
        assert_eq!(game.skipped(true, 0x8E), dropped);
    }
}

#[test]
fn quest_item_state_0x5d_maps_sound_only_for_quest_0x21_flags_0x10() {
    let tables = common::tables();
    let mut game = Game::new();

    let moved_native = (0..tables.maps().native_rows(Table::Sounds) as u32)
        .find(|&n| matches!(tables.maps().to_classic(Table::Sounds, n), Classic::Same(c) if u32::from(c) != n))
        .unwrap() as u16;
    let moved_classic = tables.classic(Table::Sounds, moved_native.into()).unwrap();
    let d2r_only = (0..tables.maps().native_rows(Table::Sounds) as u32)
        .find(|&n| tables.maps().to_classic(Table::Sounds, n) == Classic::Dropped)
        .unwrap() as u16;

    let mk = |quest, flags, value| ServerMessage::QuestItemState(s2c::QuestItemState { quest, flags, state: 0, value }).encode();

    // Quest 0x21, flags 0x10: map sound; drop D2R-only.
    assert_eq!(game.server(&mk(0x21, 0x10, 1)), vec![mk(0x21, 0x10, 1)]);
    assert_eq!(game.server(&mk(0x21, 0x10, moved_native)), vec![mk(0x21, 0x10, moved_classic)]);
    assert!(game.server(&mk(0x21, 0x10, d2r_only)).is_empty());
    assert_eq!(game.skipped(true, 0x5D), 1);

    // Other quest or other flags: value is NOT a sound row and passes unchanged.
    assert_eq!(game.server(&mk(0x21, 0x00, d2r_only)), vec![mk(0x21, 0x00, d2r_only)]);
    assert_eq!(game.server(&mk(0x17, 0x10, d2r_only)), vec![mk(0x17, 0x10, d2r_only)]);
}

#[test]
fn early_0x28_type_1_is_rewritten_to_type_6_preserving_quests_and_passes_after_0x27() {
    let mut game = Game::new();
    let quests = vec![0x5Au8; 96];
    let p28_type1 =
        ServerMessage::QuestInfo(s2c::QuestInfo { unit_type: 1, unit_id: 70, terminate_type: 1, data: quests.clone() }).encode();
    let p28_type6 =
        ServerMessage::QuestInfo(s2c::QuestInfo { unit_type: 6, unit_id: 0, terminate_type: 0, data: quests }).encode();

    // Early 0x28 type 1 before 0x0B / 0x27 becomes type 6 (F7): quest record kept, no WrongNpc fault.
    assert_eq!(game.server(&p28_type1), vec![p28_type6.clone()]);
    assert_eq!(game.skipped(true, 0x28), 1);

    // After 0x0B and a merc level-up hover 0x27 (count=1, menu=3), gpOverHeadStrc is still null -> still type 6.
    game.server(&ServerMessage::GameHandshake(s2c::GameHandshake { unit_type: 0, unit_id: 1 }).encode());
    let mut hover_27 = vec![0u8; 40];
    hover_27[0] = 0x27;
    hover_27[1] = 1;
    hover_27[6] = 1;
    hover_27[8] = 3;
    assert_eq!(game.server(&hover_27), vec![hover_27]);
    assert_eq!(game.server(&p28_type1), vec![p28_type6.clone()]);

    // After a real NPC dialog 0x27 (unit_type=1, count=1, menu=0), 0x28 type 1 passes verbatim so the NPC menu opens.
    let mut npc_27 = vec![0u8; 40];
    npc_27[0] = 0x27;
    npc_27[1] = 1;
    npc_27[6] = 1;
    npc_27[8] = 0;
    assert_eq!(game.server(&npc_27), vec![npc_27]);
    assert_eq!(game.server(&p28_type1), vec![p28_type1.clone()]);

    // After C2S 0x30 closes the NPC dialog, a subsequent 0x28 type 1 falls back to type 6 again.
    let cancel = d2_gs::d2gs_messages::ClientMessage::NpcCancel(c2s::NpcCancel { unit_type: 1, unit_id: 70 }).encode();
    assert_eq!(game.engine(&cancel), vec![cancel]);
    assert_eq!(game.server(&p28_type1), vec![p28_type6]);
}

#[test]
fn area_137_in_0x7f_maps_to_120_and_in_0x03_or_0x07_faults_with_reason_area() {
    let mut game = Game::new();

    let p7f_137 =
        ServerMessage::AllyPartyInfo(s2c::AllyPartyInfo { is_player: 1, life_percent: 100, unit_id: 2, area: 137 }).encode();
    let p7f_120 =
        ServerMessage::AllyPartyInfo(s2c::AllyPartyInfo { is_player: 1, life_percent: 100, unit_id: 2, area: 120 }).encode();
    assert_eq!(game.server(&p7f_137), vec![p7f_120.clone()]);
    assert_eq!(game.server(&p7f_120), vec![p7f_120]);

    let p03_137 = ServerMessage::LoadAct(s2c::LoadAct { act: 4, game_seed: 1, town_area: 137, object_seed: 2 }).encode();
    assert_eq!(game.both(Msg::Packet(&p03_137)).unwrap_err().reason, Reason::Area);

    let p07_137 = ServerMessage::RoomAdd(s2c::RoomAdd { x: 10, y: 20, area: 137 }).encode();
    assert_eq!(game.both(Msg::Packet(&p07_137)).unwrap_err().reason, Reason::Area);
}
