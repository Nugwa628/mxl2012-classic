//! Tests for single-stat translation (`stats.rs`: 0x1D..=0x20, 0x3E, 0x9E..=0xA2).
// SPDX-License-Identifier: AGPL-3.0-or-later

mod common;

use common::Game;
use d2_gs::d2gs_messages::{ServerMessage, s2c};
use d2_gs::d2gs_send::{set_attribute_for_profile, stat_change_player_for_profile};
use d2_gs::item_commands::{ItemGuid, encode_item_stat_for_profile, parse_item_stat_for_profile};
use d2_tables::DataProfile;
use xplay_core::abi::Reason;
use xplay_core::maps::{Classic, Table};
use xplay_core::translate::ServerMessage as Msg;

#[test]
fn wide_control_and_player_stats_narrow_remap_and_drop_above_254() {
    let tables = common::tables();
    let mut game = Game::playing();

    // Equal stat below 255 (e.g. stat 0 strength).
    let s1d = set_attribute_for_profile(DataProfile::D2r34Extended, 0, 42).unwrap();
    let w1d = set_attribute_for_profile(DataProfile::Legacy114d, 0, 42).unwrap();
    assert_eq!(s1d.len(), 4);
    assert_eq!(w1d.len(), 3);
    assert_eq!(game.server(&s1d), vec![w1d]);

    let s1e = set_attribute_for_profile(DataProfile::D2r34Extended, 6, 300).unwrap();
    let w1e = set_attribute_for_profile(DataProfile::Legacy114d, 6, 300).unwrap();
    assert_eq!(s1e.len(), 5);
    assert_eq!(w1e.len(), 4);
    assert_eq!(game.server(&s1e), vec![w1e]);

    let s1f = set_attribute_for_profile(DataProfile::D2r34Extended, 14, 100_000).unwrap();
    let w1f = set_attribute_for_profile(DataProfile::Legacy114d, 14, 100_000).unwrap();
    assert_eq!(s1f.len(), 7);
    assert_eq!(w1f.len(), 6);
    assert_eq!(game.server(&s1f), vec![w1f]);

    let s20 = stat_change_player_for_profile(DataProfile::D2r34Extended, 0x20, 99, 14, 100_000).unwrap();
    let w20 = stat_change_player_for_profile(DataProfile::Legacy114d, 0x20, 99, 14, 100_000).unwrap();
    assert_eq!(s20.len(), 11);
    assert_eq!(w20.len(), 10);
    assert_eq!(game.server(&s20), vec![w20]);

    // Moved stat whose 1.14d id fits below 255: native 378 -> classic 200.
    assert_eq!(tables.maps().to_classic(Table::ItemStatCost, 378), Classic::Same(200));
    let moved = set_attribute_for_profile(DataProfile::D2r34Extended, 378, 5).unwrap();
    let moved_want = set_attribute_for_profile(DataProfile::Legacy114d, 200, 5).unwrap();
    assert_eq!(game.server(&moved), vec![moved_want]);

    let moved20 = stat_change_player_for_profile(DataProfile::D2r34Extended, 0x20, 7, 378, 12).unwrap();
    let moved20_want = stat_change_player_for_profile(DataProfile::Legacy114d, 0x20, 7, 200, 12).unwrap();
    assert_eq!(game.server(&moved20), vec![moved20_want]);

    // Moved stat whose 1.14d id is above 254 (e.g. native 402 -> classic 371): left out and counted.
    assert_eq!(tables.maps().to_classic(Table::ItemStatCost, 402), Classic::Same(371));
    assert!(game.server(&set_attribute_for_profile(DataProfile::D2r34Extended, 402, 1).unwrap()).is_empty());
    assert!(game.server(&set_attribute_for_profile(DataProfile::D2r34Extended, 402, 500).unwrap()).is_empty());
    assert!(game.server(&set_attribute_for_profile(DataProfile::D2r34Extended, 402, 100_000).unwrap()).is_empty());
    assert!(game.server(&stat_change_player_for_profile(DataProfile::D2r34Extended, 0x20, 7, 402, 1).unwrap()).is_empty());

    // D2R-only stat (e.g. 185): left out and counted.
    assert_eq!(tables.maps().to_classic(Table::ItemStatCost, 185), Classic::Dropped);
    assert!(game.server(&set_attribute_for_profile(DataProfile::D2r34Extended, 185, 1).unwrap()).is_empty());

    // Unknown native stat (outside realm table): left out and counted.
    let unknown = tables.maps().native_rows(Table::ItemStatCost) as u16;
    assert_eq!(tables.maps().to_classic(Table::ItemStatCost, unknown.into()), Classic::Unknown);
    let mut unk_pkt = vec![0x1D];
    unk_pkt.extend_from_slice(&unknown.to_le_bytes());
    unk_pkt.push(1);
    assert!(game.server(&unk_pkt).is_empty());

    assert_eq!(game.skipped(true, 0x1D), 3);
    assert_eq!(game.skipped(true, 0x1E), 1);
    assert_eq!(game.skipped(true, 0x1F), 1);
    assert_eq!(game.skipped(true, 0x20), 1);
}

#[test]
fn stat_12_level_is_checked_against_max_levels() {
    let mut game = Game::playing();
    // Made-up tables have max_levels = 150.
    let ok = set_attribute_for_profile(DataProfile::D2r34Extended, 12, 150).unwrap();
    let ok_want = set_attribute_for_profile(DataProfile::Legacy114d, 12, 150).unwrap();
    assert_eq!(game.server(&ok), vec![ok_want]);

    let too_high = set_attribute_for_profile(DataProfile::D2r34Extended, 12, 151).unwrap();
    assert!(game.server(&too_high).is_empty());
    assert_eq!(game.skipped(true, 0x1D), 1);

    let high_word = set_attribute_for_profile(DataProfile::D2r34Extended, 12, 300).unwrap();
    assert!(game.server(&high_word).is_empty());
    assert_eq!(game.skipped(true, 0x1E), 1);

    let negative_dword = vec![0x1F, 12, 0, 0xFF, 0xFF, 0xFF, 0xFF];
    assert!(game.server(&negative_dword).is_empty());
    assert_eq!(game.skipped(true, 0x1F), 1);

    let player_too_high = stat_change_player_for_profile(DataProfile::D2r34Extended, 0x20, 5, 12, 200).unwrap();
    assert!(game.server(&player_too_high).is_empty());
    assert_eq!(game.skipped(true, 0x20), 1);
}

#[test]
fn item_stat_update_0x3e_converts_stat_param_and_keeps_equipped_bit() {
    let tables = common::tables();
    let mut game = Game::new();

    // Test 8-bit, 16-bit, and 32-bit item GUIDs with both equipped = false and equipped = true.
    for (guid, equipped, native_stat, classic_stat) in [
        (7u32, false, 70u16, 70u16),
        (7u32, true, 70u16, 70u16),
        (0x1234u32, true, 378u16, 200u16),
        (0x1234_5678u32, true, 402u16, 371u16),
        (0x1234_5678u32, false, 402u16, 371u16),
    ] {
        let native =
            encode_item_stat_for_profile(ItemGuid(guid), equipped, native_stat, 500, 0, DataProfile::D2r34Extended).unwrap();
        let want = encode_item_stat_for_profile(ItemGuid(guid), equipped, classic_stat, 500, 0, DataProfile::Legacy114d).unwrap();
        assert!(want.len() >= 7);
        let got = game.server(&native);
        assert_eq!(got, vec![want], "guid=0x{guid:X} equipped={equipped} stat={native_stat}");
        let parsed = parse_item_stat_for_profile(&got[0], DataProfile::Legacy114d).unwrap();
        assert_eq!(parsed.item, ItemGuid(guid));
        assert_eq!(parsed.stat, classic_stat);
        assert_eq!(parsed.value, 500);
    }

    // Stat with a moved skill parameter: stat 151 (aura) carries a skill id in layer.
    let moved_skill_classic = 400u16;
    let moved_skill_native = tables.native(Table::Skills, moved_skill_classic.into()).unwrap();
    let native_aura =
        encode_item_stat_for_profile(ItemGuid(42), true, 151, 12, moved_skill_native, DataProfile::D2r34Extended).unwrap();
    let want_aura =
        encode_item_stat_for_profile(ItemGuid(42), true, 151, 12, moved_skill_classic, DataProfile::Legacy114d).unwrap();
    assert_eq!(game.server(&native_aura), vec![want_aura]);

    // D2R-only skill in parameter is dropped.
    let d2r_only_skill = 357u16;
    assert_eq!(tables.maps().to_classic(Table::Skills, d2r_only_skill.into()), Classic::Dropped);
    let dropped_param =
        encode_item_stat_for_profile(ItemGuid(42), false, 151, 12, d2r_only_skill, DataProfile::D2r34Extended).unwrap();
    assert!(game.server(&dropped_param).is_empty());

    // D2R-only stat is dropped.
    let dropped_stat = encode_item_stat_for_profile(ItemGuid(42), false, 185, 1, 0, DataProfile::D2r34Extended).unwrap();
    assert!(game.server(&dropped_stat).is_empty());

    // Unknown native stat is dropped.
    let unknown = tables.maps().native_rows(Table::ItemStatCost) as u16;
    let unknown_stat = encode_item_stat_for_profile(ItemGuid(42), false, unknown, 1, 0, DataProfile::D2r34Extended).unwrap();
    assert!(game.server(&unknown_stat).is_empty());
    assert_eq!(game.skipped(true, 0x3E), 3);

    // Unreadable bitstream in a valid-length 0x3E is a Protocol Fault.
    let broken = vec![0x3E, 5, 0xFF, 0xFF, 0xFF];
    let fault = game.both(Msg::Packet(&broken)).unwrap_err();
    assert_eq!(fault.reason, Reason::Protocol);
}

#[test]
fn merc_one_byte_stats_pass_shared_and_drop_native_only() {
    let mut game = Game::new();

    let shared = [
        ServerMessage::MercStatByte(s2c::MercStatByte { stat: 12, unit_id: 10, value: 50 }).encode(),
        ServerMessage::MercStatWord(s2c::MercStatWord { stat: 6, unit_id: 10, value: 1200 }).encode(),
        ServerMessage::MercStatDword(s2c::MercStatDword { stat: 13, unit_id: 10, value: 999_999 }).encode(),
        ServerMessage::MercAddExpByte(s2c::MercAddExpByte { stat: 13, unit_id: 10, value: 80 }).encode(),
        ServerMessage::MercAddExpWord(s2c::MercAddExpWord { stat: 13, unit_id: 10, value: 8000 }).encode(),
    ];
    for frame in &shared {
        assert_eq!(game.server(frame), vec![frame.clone()], "shared 0x{:02X}", frame[0]);
    }

    // Native-only stats below 256 (e.g. 185, 200, 213) are dropped across 0x9E..=0xA2.
    let native_only = [
        ServerMessage::MercStatByte(s2c::MercStatByte { stat: 185, unit_id: 10, value: 1 }).encode(),
        ServerMessage::MercStatWord(s2c::MercStatWord { stat: 189, unit_id: 10, value: 2 }).encode(),
        ServerMessage::MercStatDword(s2c::MercStatDword { stat: 200, unit_id: 10, value: 3 }).encode(),
        ServerMessage::MercAddExpByte(s2c::MercAddExpByte { stat: 206, unit_id: 10, value: 4 }).encode(),
        ServerMessage::MercAddExpWord(s2c::MercAddExpWord { stat: 213, unit_id: 10, value: 5 }).encode(),
    ];
    for (id, frame) in [0x9Eu8, 0x9F, 0xA0, 0xA1, 0xA2].into_iter().zip(&native_only) {
        assert_eq!(frame[0], id);
        assert!(game.server(frame).is_empty(), "native-only 0x{id:02X}");
        assert_eq!(game.skipped(true, id), 1);
    }

    // Level above class 0 maximum (150) is dropped.
    let bad_level = ServerMessage::MercStatByte(s2c::MercStatByte { stat: 12, unit_id: 10, value: 151 }).encode();
    assert!(game.server(&bad_level).is_empty());
    assert_eq!(game.skipped(true, 0x9E), 2);
}
