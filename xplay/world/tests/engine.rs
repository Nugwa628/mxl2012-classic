//! Tests for client-to-server translation (`engine.rs`).
// SPDX-License-Identifier: AGPL-3.0-or-later

mod common;

use common::{Game, JOIN};
use d2_gs::d2gs_messages::{CLIENT_WIDTHS, ClientMessage, ClientOwnerLayout, ServerMessage, c2s, s2c};
use xplay_core::maps::Table;
use xplay_world::rules::{Rule, client_rule};

#[test]
fn every_pass_message_from_the_engine_goes_through_byte_for_byte() {
    const PASS_IDS: &[u8] = &[
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15,
        0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x20, 0x21, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A,
        0x2F, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x3A, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x44, 0x46, 0x47, 0x48,
        0x49, 0x4B, 0x4C, 0x4F, 0x50, 0x53, 0x54, 0x58, 0x59, 0x5D, 0x5E, 0x5F, 0x60, 0x61, 0x62, 0x63, 0x69, 0x6B, 0x6D,
    ];
    let expected: Vec<u8> = (0..=u8::MAX).filter(|&id| client_rule(id) == Rule::Pass).collect();
    assert_eq!(PASS_IDS, expected.as_slice(), "all 79 pass rows of PACKETS-C2S.md");

    let mut game = Game::new();
    // Mark own mercenary dead so 0x62 is allowed in the pass table.
    game.server(&ServerMessage::GameHandshake(s2c::GameHandshake { unit_type: 0, unit_id: 1 }).encode());
    game.server(&ServerMessage::MercReviveCost(s2c::MercReviveCost { name_id: 42, cost: 1000 }).encode());

    for &id in PASS_IDS {
        let frame = match id {
            0x14 => ClientMessage::OverheadMessage(c2s::OverheadMessage {
                chat_type: 0,
                language: 0,
                message: b"hello".to_vec(),
                target: Vec::new(),
                extra: Vec::new(),
            })
            .encode(),
            0x15 => ClientMessage::Chat(c2s::Chat {
                chat_type: 1,
                language: 0,
                message: b"hello".to_vec(),
                target: Vec::new(),
                extra: Vec::new(),
            })
            .encode(),
            0x18 => ClientMessage::ItemToBuffer(c2s::ItemToBuffer { item_id: 7, x: 1, y: 2, page: 0 }).encode(),
            0x32 => ClientMessage::NpcBuy(c2s::NpcBuy {
                npc_id: 10,
                item_id: 20,
                transaction_type: 0,
                item_mode: 0,
                multibuy: false,
                cost: 500,
            })
            .encode(),
            0x49 => ClientMessage::Waypoint(c2s::Waypoint { waypoint_id: 9, area: 1 }).encode(),
            0x4F => ClientMessage::UiButton(c2s::UiButton { button: 2, param_high: 0, param_low: 0 }).encode(),
            0x62 => ClientMessage::ResurrectMerc(c2s::ResurrectMerc { npc_id: 5 }).encode(),
            0x6D => ClientOwnerLayout::Ping(c2s::Ping { tick: 1234, delay: 56, warden: 0 }).encode(),
            _ => {
                let width = usize::try_from(CLIENT_WIDTHS[usize::from(id)]).unwrap();
                let mut buf = vec![0u8; width];
                buf[0] = id;
                for (i, b) in buf.iter_mut().enumerate().skip(1) {
                    *b = (i as u8).wrapping_mul(3);
                }
                buf
            }
        };
        assert_eq!(game.engine(&frame), vec![frame.clone()], "pass C2S 0x{id:02X}");
    }
}

#[test]
fn chat_and_overhead_with_ff_or_over_255_bytes_are_refused() {
    let mut game = Game::new();
    for id in [0x14u8, 0x15] {
        let mut with_ff = vec![id, 1, 0];
        with_ff.extend_from_slice(b"hi\xFFthere\0\0\0");
        assert!(game.engine(&with_ff).is_empty(), "0x{id:02X} with 0xFF");

        let mut target_ff = vec![id, 1, 0];
        target_ff.extend_from_slice(b"hi\0bob\xFF\0\0");
        assert!(game.engine(&target_ff).is_empty(), "0x{id:02X} target with 0xFF");

        let mut too_long = vec![id, 1, 0];
        too_long.extend(std::iter::repeat_n(b'a', 256));
        too_long.extend_from_slice(b"\0\0\0");
        assert!(game.engine(&too_long).is_empty(), "0x{id:02X} over 255 bytes");

        let mut exact_255 = vec![id, 1, 0];
        exact_255.extend(std::iter::repeat_n(b'a', 255));
        exact_255.extend_from_slice(b"\0\0\0");
        assert_eq!(game.engine(&exact_255), vec![exact_255], "0x{id:02X} 255 bytes allowed");
    }
    assert_eq!(game.skipped(false, 0x14), 3);
    assert_eq!(game.skipped(false, 0x15), 3);
}

#[test]
fn public_players_command_is_refused_in_any_case_but_whispers_pass() {
    let mut game = Game::new();
    for text in [b"/players 8".as_slice(), b"  /PlAyErS 4", b"\t/PLAYERS", b"/players auto"] {
        let msg = ClientMessage::Chat(c2s::Chat {
            chat_type: 1,
            language: 0,
            message: text.to_vec(),
            target: Vec::new(),
            extra: Vec::new(),
        })
        .encode();
        assert!(game.engine(&msg).is_empty(), "{:?}", std::str::from_utf8(text));
    }
    assert_eq!(game.skipped(false, 0x15), 4);

    // Whisper to a named target is not public and passes.
    let whisper = ClientMessage::Chat(c2s::Chat {
        chat_type: 1,
        language: 0,
        message: b"/players 8".to_vec(),
        target: b"Friend".to_vec(),
        extra: Vec::new(),
    })
    .encode();
    assert_eq!(game.engine(&whisper), vec![whisper]);

    // Overhead 0x14 starting with /players is not a chat command and passes.
    let overhead = ClientMessage::OverheadMessage(c2s::OverheadMessage {
        chat_type: 0,
        language: 0,
        message: b"/players 8".to_vec(),
        target: Vec::new(),
        extra: Vec::new(),
    })
    .encode();
    assert_eq!(game.engine(&overhead), vec![overhead]);
}

#[test]
fn item_to_buffer_allows_only_pages_0_2_3_4() {
    let mut game = Game::new();
    for page in [0, 2, 3, 4] {
        let msg = ClientMessage::ItemToBuffer(c2s::ItemToBuffer { item_id: 1, x: 0, y: 0, page }).encode();
        assert_eq!(game.engine(&msg), vec![msg], "page {page}");
    }
    for page in [1, 5, 6, 7, 99] {
        let msg = ClientMessage::ItemToBuffer(c2s::ItemToBuffer { item_id: 1, x: 0, y: 0, page }).encode();
        assert!(game.engine(&msg).is_empty(), "page {page} refused");
    }
    assert_eq!(game.skipped(false, 0x18), 5);
}

#[test]
fn npc_buy_allows_only_transaction_0_and_2() {
    let mut game = Game::new();
    for tx in [0, 2] {
        let msg = ClientMessage::NpcBuy(c2s::NpcBuy {
            npc_id: 1,
            item_id: 2,
            transaction_type: tx,
            item_mode: 0,
            multibuy: false,
            cost: 10,
        })
        .encode();
        assert_eq!(game.engine(&msg), vec![msg], "tx {tx}");
    }
    for tx in [1, 3, 4, 0xFFFF] {
        let msg = ClientMessage::NpcBuy(c2s::NpcBuy {
            npc_id: 1,
            item_id: 2,
            transaction_type: tx,
            item_mode: 0,
            multibuy: false,
            cost: 10,
        })
        .encode();
        assert!(game.engine(&msg).is_empty(), "tx {tx} refused");
    }
    assert_eq!(game.skipped(false, 0x32), 4);
}

#[test]
fn waypoint_refuses_area_137() {
    let mut game = Game::new();
    let ok = ClientMessage::Waypoint(c2s::Waypoint { waypoint_id: 1, area: 120 }).encode();
    assert_eq!(game.engine(&ok), vec![ok]);
    let bad = ClientMessage::Waypoint(c2s::Waypoint { waypoint_id: 1, area: 137 }).encode();
    assert!(game.engine(&bad).is_empty());
    assert_eq!(game.skipped(false, 0x49), 1);
}

#[test]
fn ui_button_allows_known_buttons_and_refuses_offline_stash_and_unknown() {
    let mut game = Game::new();
    for button in [2, 3, 4, 7, 8, 0x12, 0x13, 0x14, 0x17, 0x18] {
        let msg = ClientMessage::UiButton(c2s::UiButton { button, param_high: 1, param_low: 2 }).encode();
        assert_eq!(game.engine(&msg), vec![msg], "button 0x{button:X}");
    }
    for button in (0x100..=0x107).chain([0, 1, 5, 6, 9, 0x11, 0x15, 0x19, 0xFFFF]) {
        let msg = ClientMessage::UiButton(c2s::UiButton { button, param_high: 0, param_low: 0 }).encode();
        assert!(game.engine(&msg).is_empty(), "button 0x{button:X} refused");
    }
    assert_eq!(game.skipped(false, 0x4F), 17);
}

#[test]
fn resurrect_merc_passes_only_when_own_mercenary_is_dead() {
    let mut game = Game::new();
    let revive = ClientMessage::ResurrectMerc(c2s::ResurrectMerc { npc_id: 77 }).encode();

    // Initially no dead mercenary.
    assert!(game.engine(&revive).is_empty());

    // Own player joins with a living mercenary via 0x81.
    game.server(&ServerMessage::GameHandshake(s2c::GameHandshake { unit_type: 0, unit_id: 10 }).encode());
    game.server(
        &ServerMessage::AssignMerc(s2c::AssignMerc {
            pet_type: 7,
            monstats: 271,
            owner_id: 10,
            pet_id: 500,
            name_seed: 1,
            name_string: 2,
        })
        .encode(),
    );
    assert!(game.engine(&revive).is_empty());

    // Mercenary dies: server sends 0x9B (name_id != 0xFFFF) and 0x7A(add=0).
    game.server(&ServerMessage::MercReviveCost(s2c::MercReviveCost { name_id: 2, cost: 2500 }).encode());
    game.server(
        &ServerMessage::PetUpdate(s2c::PetUpdate { add: 0, pet_type: 0, monstats: 0, owner_id: 0, pet_id: 500 }).encode(),
    );
    assert_eq!(game.engine(&revive), vec![revive.clone()]);

    // A second one before the answer would delete the living mercenary and its items.
    assert!(game.engine(&revive).is_empty());
    // No gold: it is still dead and may be asked for again.
    game.server(
        &ServerMessage::NpcTransaction(s2c::NpcTransaction { transaction_type: 0, result: 9, pad_03: 0, unit_id: 0, gold: 0 })
            .encode(),
    );

    // Another player's mercenary assignment does not clear our dead mercenary state.
    game.server(
        &ServerMessage::AssignMerc(s2c::AssignMerc {
            pet_type: 7,
            monstats: 271,
            owner_id: 20,
            pet_id: 600,
            name_seed: 1,
            name_string: 3,
        })
        .encode(),
    );
    assert_eq!(game.engine(&revive), vec![revive.clone()]);

    // Server revives own mercenary via 0x81: 0x62 must be refused even before 0x9B(0xFFFF, 0).
    game.server(
        &ServerMessage::AssignMerc(s2c::AssignMerc {
            pet_type: 7,
            monstats: 271,
            owner_id: 10,
            pet_id: 500,
            name_seed: 1,
            name_string: 2,
        })
        .encode(),
    );
    assert!(game.engine(&revive).is_empty());

    // Dies again, then cleared by 0x9B(0xFFFF, 0) on hiring a replacement.
    game.server(&ServerMessage::MercReviveCost(s2c::MercReviveCost { name_id: 2, cost: 2500 }).encode());
    assert_eq!(game.engine(&revive), vec![revive.clone()]);
    game.server(&ServerMessage::MercReviveCost(s2c::MercReviveCost { name_id: 0xFFFF, cost: 0 }).encode());
    assert!(game.engine(&revive).is_empty());
}

#[test]
fn ping_zeros_its_last_word() {
    let mut game = Game::new();
    let ping = ClientOwnerLayout::Ping(c2s::Ping { tick: 0x1122_3344, delay: 0x5566_7788, warden: 0xDEAD_BEEF }).encode();
    let want = ClientOwnerLayout::Ping(c2s::Ping { tick: 0x1122_3344, delay: 0x5566_7788, warden: 0 }).encode();
    assert_eq!(game.engine(&ping), vec![want]);
}

#[test]
fn skill_and_monster_c2s_messages_convert_to_native_and_drop_unmapped() {
    let tables = common::tables();
    let mut game = Game::new();

    // Find an equal and a moved skill.
    let equal_skill = 6u16;
    assert_eq!(tables.native(Table::Skills, equal_skill.into()), Some(equal_skill));
    let moved_skill = 400u16;
    let moved_skill_native = tables.native(Table::Skills, moved_skill.into()).unwrap();
    assert_ne!(moved_skill_native, moved_skill);
    let unknown_skill = tables.maps().classic_rows(Table::Skills) as u16;
    assert_eq!(tables.native(Table::Skills, unknown_skill.into()), None);

    // 0x3B skill_point
    assert_eq!(
        game.engine(&ClientMessage::SkillPoint(c2s::SkillPoint { skill: equal_skill }).encode()),
        vec![ClientMessage::SkillPoint(c2s::SkillPoint { skill: equal_skill }).encode()]
    );
    assert_eq!(
        game.engine(&ClientMessage::SkillPoint(c2s::SkillPoint { skill: moved_skill }).encode()),
        vec![ClientMessage::SkillPoint(c2s::SkillPoint { skill: moved_skill_native }).encode()]
    );
    assert!(game.engine(&ClientMessage::SkillPoint(c2s::SkillPoint { skill: unknown_skill }).encode()).is_empty());
    assert_eq!(game.skipped(false, 0x3B), 1);

    // 0x3C select_skill
    assert_eq!(
        game.engine(&ClientMessage::SelectSkill(c2s::SelectSkill { skill: equal_skill, hand: 0x8000, source: 9 }).encode()),
        vec![ClientMessage::SelectSkill(c2s::SelectSkill { skill: equal_skill, hand: 0x8000, source: 9 }).encode()]
    );
    assert_eq!(
        game.engine(&ClientMessage::SelectSkill(c2s::SelectSkill { skill: moved_skill, hand: 0, source: u32::MAX }).encode()),
        vec![ClientMessage::SelectSkill(c2s::SelectSkill { skill: moved_skill_native, hand: 0, source: u32::MAX }).encode()]
    );
    assert!(
        game.engine(&ClientMessage::SelectSkill(c2s::SelectSkill { skill: unknown_skill, hand: 0, source: 0 }).encode())
            .is_empty()
    );
    assert_eq!(game.skipped(false, 0x3C), 1);

    // 0x51 bind_hotkey (keeps bit 15 and 0x7FFF clear value)
    assert_eq!(
        game.engine(
            &ClientMessage::BindHotkey(c2s::BindHotkey { skill: equal_skill, left: false, hotkey: 1, item_id: 2 }).encode()
        ),
        vec![ClientMessage::BindHotkey(c2s::BindHotkey { skill: equal_skill, left: false, hotkey: 1, item_id: 2 }).encode()]
    );
    assert_eq!(
        game.engine(
            &ClientMessage::BindHotkey(c2s::BindHotkey { skill: moved_skill, left: true, hotkey: 3, item_id: 4 }).encode()
        ),
        vec![
            ClientMessage::BindHotkey(c2s::BindHotkey { skill: moved_skill_native, left: true, hotkey: 3, item_id: 4 }).encode()
        ]
    );
    let clear_left =
        ClientMessage::BindHotkey(c2s::BindHotkey { skill: 0x7FFF, left: true, hotkey: 5, item_id: u32::MAX }).encode();
    assert_eq!(game.engine(&clear_left), vec![clear_left]);
    let clear_right =
        ClientMessage::BindHotkey(c2s::BindHotkey { skill: 0x7FFF, left: false, hotkey: 5, item_id: u32::MAX }).encode();
    assert_eq!(game.engine(&clear_right), vec![clear_right]);
    assert!(
        game.engine(
            &ClientMessage::BindHotkey(c2s::BindHotkey { skill: unknown_skill, left: true, hotkey: 0, item_id: 0 }).encode()
        )
        .is_empty()
    );
    assert_eq!(game.skipped(false, 0x51), 1);

    // 0x4D play_npc_message (monster class)
    let equal_mon = 100u16;
    assert_eq!(tables.native(Table::MonStats, equal_mon.into()), Some(equal_mon));
    let moved_mon = 800u16;
    let moved_mon_native = tables.native(Table::MonStats, moved_mon.into()).unwrap();
    assert_ne!(moved_mon_native, moved_mon);
    let unknown_mon = tables.maps().classic_rows(Table::MonStats) as u16;
    assert_eq!(tables.native(Table::MonStats, unknown_mon.into()), None);

    assert_eq!(
        game.engine(&ClientMessage::PlayNpcMessage(c2s::PlayNpcMessage { monstats: equal_mon }).encode()),
        vec![ClientMessage::PlayNpcMessage(c2s::PlayNpcMessage { monstats: equal_mon }).encode()]
    );
    assert_eq!(
        game.engine(&ClientMessage::PlayNpcMessage(c2s::PlayNpcMessage { monstats: moved_mon }).encode()),
        vec![ClientMessage::PlayNpcMessage(c2s::PlayNpcMessage { monstats: moved_mon_native }).encode()]
    );
    assert!(game.engine(&ClientMessage::PlayNpcMessage(c2s::PlayNpcMessage { monstats: unknown_mon }).encode()).is_empty());
    assert_eq!(game.skipped(false, 0x4D), 1);
}

#[test]
fn join_game_is_rebuilt_from_join_ticket_with_engine_locale() {
    let mut game = Game::new();
    let engine_join = ClientMessage::JoinGame(c2s::JoinGame {
        token: 0xAAAA_BBBB,
        game_id: 0xCCCC,
        class_id: 5,
        version: 13,
        product_constant: 0xED5D_CC50,
        join_constant: 0x1234_5678,
        locale: 3,
        client_name: b"WrongName\0\0\0\0\0\0\0".to_vec(),
    })
    .encode();
    let expected = ClientMessage::JoinGame(c2s::JoinGame {
        token: JOIN.token,
        game_id: JOIN.game_id,
        class_id: JOIN.class_id,
        version: 14,
        product_constant: 0xED5F_CC50,
        join_constant: 0x91A5_19B6,
        locale: 3,
        client_name: JOIN.name.to_vec(),
    })
    .encode();
    assert_eq!(game.engine(&engine_join), vec![expected]);
}
