//! Warlock 0xE1/0xE2 events on local channel 12, E0/E3 drops, and v005 median.map regression.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use std::sync::Arc;

use common::{Game, JOIN, NoItems, made_up_rows, tables};
use d2_gs::d2r::{Event, TerrorLevel, TerrorZone, WarlockMinion, WarlockState};
use d2_gs::unit_states::{StateMessage, StateStat};
use d2_tables::DataProfile;
use xplay_core::abi::{Reason, WARLOCK_CHANNEL, WARLOCK_MAX_PAYLOAD};
use xplay_core::maps::{Classic, MapBundle, Table};
use xplay_core::translate::{ModChannel, ServerMessage, Translator};
use xplay_world::{Tables, World};

const OWNER: u32 = 0x1122_3344;
const MOD_HEAD: usize = 5;

fn warlock_game() -> (Arc<Tables>, Game) {
    let maps = Arc::new(MapBundle::median_warlock().unwrap());
    let rows = made_up_rows(&maps);
    let t = Arc::new(Tables::new(maps, rows).unwrap());
    (t.clone(), Game { world: World::new(t, NoItems::default(), JOIN) })
}

fn unwrap_warlock_frame(frame: &[u8]) -> (u8, &[u8]) {
    assert_eq!(frame[0], 0xEC, "expected 0xEC frame: {frame:02X?}");
    assert_eq!(u16::from_le_bytes([frame[1], frame[2]]), WARLOCK_CHANNEL);
    let size = usize::from(u16::from_le_bytes([frame[3], frame[4]]));
    assert!((1..=WARLOCK_MAX_PAYLOAD).contains(&size));
    assert_eq!(frame.len(), MOD_HEAD + size);
    (frame[5], &frame[6..])
}

#[test]
fn warlock_e1_roster_handles_0_24_25_and_32_pets_and_skips_unmapped() {
    let (t, mut game) = warlock_game();
    let native_monsters = [742u16, 743, 744, 5];
    let native_skills = [373u16, 376, 377, 382];

    let make_minions = |n: usize| -> Vec<WarlockMinion> {
        (0..n)
            .map(|i| WarlockMinion {
                unit_id: 1000 + i as u32,
                class_id: native_monsters[i % native_monsters.len()],
                skill_id: native_skills[i % native_skills.len()],
                skill_level: 1 + (i % 20) as u8,
                bound: native_skills[i % native_skills.len()] == 382,
            })
            .collect()
    };

    for (count, want_frames) in [(0usize, 1usize), (24, 1), (25, 2), (32, 2)] {
        let minions = make_minions(count);
        let wire = Event::WarlockState(WarlockState { owner_id: OWNER, minions: minions.clone() }).encode().unwrap();
        let out = game.server(&wire);
        assert_eq!(out.len(), want_frames, "count={count}");

        let mut decoded = Vec::new();
        for (idx, frame) in out.iter().enumerate() {
            let (op, body) = unwrap_warlock_frame(frame);
            assert_eq!(op, 0xE1);
            assert_eq!(u32::from_le_bytes(body[0..4].try_into().unwrap()), OWNER);
            let chunk_count = usize::from(body[4]);
            assert_eq!(body[5], u8::from(idx == 0), "first flag count={count} idx={idx}");
            assert_eq!(body[6], u8::from(idx + 1 == want_frames), "last flag count={count} idx={idx}");
            assert_eq!(body.len(), 7 + 10 * chunk_count);
            for j in 0..chunk_count {
                let at = 7 + 10 * j;
                decoded.push((
                    u32::from_le_bytes(body[at..at + 4].try_into().unwrap()),
                    u16::from_le_bytes(body[at + 4..at + 6].try_into().unwrap()),
                    u16::from_le_bytes(body[at + 6..at + 8].try_into().unwrap()),
                    body[at + 8],
                    body[at + 9] != 0,
                ));
            }
        }
        let expected: Vec<_> = minions
            .iter()
            .map(|m| {
                (
                    m.unit_id,
                    t.classic(Table::MonStats, m.class_id.into()).unwrap(),
                    t.exact(Table::Skills, m.skill_id.into()).unwrap(),
                    m.skill_level,
                    m.bound,
                )
            })
            .collect();
        assert_eq!(decoded, expected, "count={count}");
    }
    assert!(game.world_is_quiet());

    // Unmapped monster (734 is dropped) and unmapped skill (357 is dropped) are skipped; remaining minion arrives.
    let mixed = Event::WarlockState(WarlockState {
        owner_id: OWNER,
        minions: vec![
            WarlockMinion { unit_id: 1, class_id: 734, skill_id: 373, skill_level: 1, bound: false },
            WarlockMinion { unit_id: 2, class_id: 742, skill_id: 357, skill_level: 2, bound: false },
            WarlockMinion { unit_id: 3, class_id: 742, skill_id: 373, skill_level: 5, bound: false },
        ],
    })
    .encode()
    .unwrap();
    let out = game.server(&mixed);
    assert_eq!(out.len(), 1);
    let (op, body) = unwrap_warlock_frame(&out[0]);
    assert_eq!(op, 0xE1);
    assert_eq!(body[4], 1);
    assert_eq!(u32::from_le_bytes(body[7..11].try_into().unwrap()), 3);
    assert_eq!(u16::from_le_bytes(body[11..13].try_into().unwrap()), 1822);
    assert_eq!(u16::from_le_bytes(body[13..15].try_into().unwrap()), 1038);
    assert_eq!(game.skipped(true, 0xE1), 2);
}

#[test]
fn warlock_e2_skill_success_handles_monster_max_target_and_all_four_skills() {
    let (t, mut game) = warlock_game();
    let targets = [0x89AB_CDEFu32, u32::MAX];
    for (idx, skill_id) in [379u16, 380, 381, 382].into_iter().enumerate() {
        let Classic::Same(classic_skill) = t.maps().to_classic(Table::Skills, skill_id.into()) else {
            panic!("skill {skill_id}");
        };
        for &target_id in &targets {
            let serial = (idx as u32) * 10 + 1 + u32::from(target_id == u32::MAX);
            let wire = Event::WarlockSkillSuccess { owner_id: OWNER, skill_id, serial, target_id }.encode().unwrap();
            let out = game.server(&wire);
            assert_eq!(out.len(), 1);
            let (op, body) = unwrap_warlock_frame(&out[0]);
            assert_eq!(op, 0xE2);
            assert_eq!(body.len(), 14);
            assert_eq!(u32::from_le_bytes(body[0..4].try_into().unwrap()), OWNER);
            assert_eq!(u16::from_le_bytes(body[4..6].try_into().unwrap()), classic_skill);
            assert_eq!(u32::from_le_bytes(body[6..10].try_into().unwrap()), serial);
            assert_eq!(u32::from_le_bytes(body[10..14].try_into().unwrap()), target_id);
        }
    }
    assert!(game.world_is_quiet());
}

#[test]
fn warlock_malformed_e1_and_e2_end_the_game_with_protocol_fault() {
    let (_, mut game) = warlock_game();
    let bad_e1_count = [0xE1, 1, 0, 0, 0, 33];
    let bad_e1_bound = [0xE1, 1, 0, 0, 0, 1, 2, 0, 0, 0, 3, 0, 4, 0, 5, 2];
    let bad_e2_skill = [0xE2, 1, 0, 0, 0, 0x7A, 1, 1, 0, 0, 0, 2, 0, 0, 0];
    let bad_e2_serial = [0xE2, 1, 0, 0, 0, 0x7B, 1, 0, 0, 0, 0, 2, 0, 0, 0];
    let short_e2 = [0xE2, 1, 0, 0, 0];
    for frame in [&bad_e1_count[..], &bad_e1_bound, &bad_e2_skill, &bad_e2_serial, &short_e2] {
        let fault = game.both(ServerMessage::Packet(frame)).unwrap_err();
        assert_eq!(fault.reason, Reason::Protocol, "{frame:02X?}");
    }
}

#[test]
fn e0_and_e3_are_dropped_and_counted_with_reason_in_both_editions() {
    let tz = Event::TerrorZone(TerrorZone {
        enabled: true,
        zone_id: 1,
        expires_at: 1000,
        levels: vec![TerrorLevel { level_id: 2, terror_level: 90 }],
    })
    .encode()
    .unwrap();
    let status = Event::MonsterStatus { unit_id: 99, level: 85, immunities: 0x05 }.encode().unwrap();

    for mut game in [Game::new(), warlock_game().1] {
        assert!(game.server(&tz).is_empty());
        assert!(game.server(&status).is_empty());
        let skipped = game.world.skipped();
        assert!(skipped.iter().any(|s| s.from_server && s.id == 0xE0 && s.count == 1 && s.why == "no 1.14d form"));
        assert!(skipped.iter().any(|s| s.from_server && s.id == 0xE3 && s.count == 1 && s.why == "no 1.14d form"));
    }
}

#[test]
fn median_map_v005_output_is_unchanged_for_recorded_stream() {
    let t = tables();
    let mut game = Game::new();
    let encode_state = |msg: &StateMessage| msg.encode_for_profile(DataProfile::D2r34Extended, |s| t.native_width(s)).unwrap();

    let e0 = Event::TerrorZone(TerrorZone { enabled: false, zone_id: 0, expires_at: 0, levels: vec![] }).encode().unwrap();
    let e1_empty = Event::WarlockState(WarlockState { owner_id: OWNER, minions: vec![] }).encode().unwrap();
    let e1_pets = Event::WarlockState(WarlockState {
        owner_id: OWNER,
        minions: vec![WarlockMinion { unit_id: 9, class_id: 742, skill_id: 373, skill_level: 10, bound: false }],
    })
    .encode()
    .unwrap();
    let e2 = Event::WarlockSkillSuccess { owner_id: OWNER, skill_id: 382, serial: 1, target_id: u32::MAX }.encode().unwrap();
    let e3 = Event::MonsterStatus { unit_id: 7, level: 50, immunities: 0x01 }.encode().unwrap();

    let narrow_on = encode_state(&StateMessage::On { unit_type: 0, unit_id: OWNER, state: 233 });
    let high_on = encode_state(&StateMessage::On { unit_type: 0, unit_id: OWNER, state: 255 });
    let warlock_state = encode_state(&StateMessage::On { unit_type: 0, unit_id: OWNER, state: 185 });
    let wide_warlock_state = encode_state(&StateMessage::On { unit_type: 0, unit_id: OWNER, state: 313 });
    let mixed_all = encode_state(&StateMessage::All {
        unit_type: 0,
        unit_id: OWNER,
        states: vec![(3, None), (185, Some(vec![StateStat { stat: 6, param: 0, value: 1 }])), (233, None)],
    });

    let mut emitted = Vec::new();
    for raw in [
        vec![0xAF, 1],
        vec![0x0B, 0, 0x44, 0x33, 0x22, 0x11],
        narrow_on,
        high_on,
        warlock_state,
        wide_warlock_state,
        mixed_all,
        e0,
        e1_empty,
        e1_pets,
        e2,
        e3,
    ] {
        let msg = if raw[0] == 0xEC {
            ServerMessage::Mod { channel: ModChannel::WideStates, payload: &raw[MOD_HEAD..] }
        } else {
            ServerMessage::Packet(&raw)
        };
        emitted.extend(game.both(msg).unwrap().0);
    }

    let expected_all = StateMessage::All { unit_type: 0, unit_id: OWNER, states: vec![(3, None), (211, None)] }
        .to_server_message(|s| t.width(s))
        .unwrap()
        .encode();
    let expected = vec![
        vec![0xAF, 0],
        vec![0x0B, 0, 0x44, 0x33, 0x22, 0x11],
        vec![0xA7, 0, 0x44, 0x33, 0x22, 0x11, 211],
        vec![0xA7, 0, 0x44, 0x33, 0x22, 0x11, 201],
        expected_all,
    ];
    assert_eq!(emitted, expected);
    assert!(emitted.iter().all(|f| f[0] != 0xEC));
    assert_eq!(game.skipped(true, 0xA7), 2);
    assert_eq!(game.skipped(true, 0xAA), 1);
    assert_eq!(game.skipped(true, 0xE0), 1);
    assert_eq!(game.skipped(true, 0xE1), 2);
    assert_eq!(game.skipped(true, 0xE2), 1);
    assert_eq!(game.skipped(true, 0xE3), 1);
}
