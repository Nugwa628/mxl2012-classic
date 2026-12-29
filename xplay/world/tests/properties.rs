//! Property tests for xplay/world: no panics, valid 1.14d framing, no stop ids, table bounds, determinism, bounded memory.
// SPDX-License-Identifier: AGPL-3.0-or-later

#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

use std::sync::{Arc, OnceLock};

use d2_gs::d2gs_messages::{CLIENT_WIDTHS, FrameLen, SERVER_WIDTHS, c2s_frame_len, s2c_frame_len, s2c_frame_len_for_profile};
use d2_gs::item_commands::parse_item_stat_for_profile;
use d2_gs::monsters::{AssignTables, MonsterClassId, decode_assign_bits};
use d2_gs::unit_states::{SendWidth, StateMessage, decode_state_message_for_profile};
use d2_tables::DataProfile;
use proptest::prelude::*;
use xplay_core::maps::{MapBundle, Table};
use xplay_core::translate::{Fault, ItemTranslator, ModChannel, Output, ServerMessage, Translator};
use xplay_world::rules::{Rule, client_rule, server_rule};
use xplay_world::tables::{SkillRow, StatRow};
use xplay_world::{EngineTables, Join, Tables, World};

const WITH_PARAM: [usize; 4] = [83, 98, 151, 188];
const JOIN: Join = Join { token: 0x1122_3344, game_id: 0x5566, class_id: 1, name: *b"Prop\0\0\0\0\0\0\0\0\0\0\0\0" };

#[derive(Default)]
struct DiscardItems;

impl ItemTranslator for DiscardItems {
    fn item_message(&mut self, _: &[u8], _: &mut Output) -> Result<(), Fault> {
        Ok(())
    }
    fn may_pass(&mut self, _: &mut Output) -> Result<bool, Fault> {
        Ok(true)
    }
    fn item_removed(&mut self, _: u32) {}
    fn code_to_native(&self, code: [u8; 4]) -> [u8; 4] {
        code
    }
    fn code_to_classic(&self, code: [u8; 4]) -> [u8; 4] {
        code
    }
    fn idle(&mut self, _: u64, _: &mut Output) -> Result<(), Fault> {
        Ok(())
    }
    fn reset(&mut self) {}
}

fn shared_tables() -> Arc<Tables> {
    static TABLES: OnceLock<Arc<Tables>> = OnceLock::new();
    TABLES
        .get_or_init(|| {
            let maps = Arc::new(MapBundle::median().unwrap());
            let rows = |table| maps.classic_rows(table);
            let engine = EngineTables {
                stats: (0..rows(Table::ItemStatCost))
                    .map(|n| StatRow {
                        send: SendWidth {
                            bits: 1 + (n % 32) as u8,
                            param_bits: if n % 5 == 0 || WITH_PARAM.contains(&n) { 16 } else { 0 },
                            signed: n % 3 == 0,
                        },
                        encode: [20, 25, 30].iter().position(|&stat| stat == n).map_or(0, |at| at as u8 + 1),
                    })
                    .collect(),
                monsters: (0..rows(Table::MonStats)).map(|n| (n % rows(Table::MonStats2)) as u16).collect(),
                looks: (0..rows(Table::MonStats2)).map(|n| std::array::from_fn(|c| ((n + c) % 9) as u8)).collect(),
                skills: (0..rows(Table::Skills))
                    .map(|n| SkillRow { anim: (n % 20) as u8, charges: n % 7 == 0, starts: n % 2 == 0 })
                    .collect(),
                objects: vec![0xFF; rows(Table::Objects)],
                item_states: (0..rows(Table::States)).map(|n| n % 2 == 0).collect(),
                max_levels: vec![150; rows(Table::CharStats)],
            };
            Arc::new(Tables::new(maps, engine).unwrap())
        })
        .clone()
}

struct ClassicAssign<'a> {
    tables: &'a Tables,
}

impl AssignTables for ClassicAssign<'_> {
    fn comp_info(&self, class: MonsterClassId, component: usize) -> Option<u32> {
        let look_idx = usize::from(*self.tables.engine().monsters.get(usize::from(class.0))?);
        let look = self.tables.engine().looks.get(look_idx)?;
        Some(u32::from(*look.get(component)?))
    }

    fn stat_send_bits(&self, stat: u16) -> Option<(u8, u8)> {
        let w = self.tables.engine().stats.get(usize::from(stat))?.send;
        Some((w.param_bits, w.bits))
    }
}

fn u16_le(p: &[u8], at: usize) -> u16 {
    u16::from_le_bytes([p[at], p[at + 1]])
}

fn u32_le(p: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([p[at], p[at + 1], p[at + 2], p[at + 3]])
}

fn assert_engine_frame_valid(frame: &[u8], tables: &Tables) {
    assert!(!frame.is_empty(), "empty engine frame");
    assert!(frame.len() <= 512, "engine frame too long: {} bytes", frame.len());
    assert_eq!(
        s2c_frame_len(frame),
        FrameLen::Complete(frame.len()),
        "1.14d sizer disagrees on 0x{:02X} ({} bytes): {frame:02X?}",
        frame[0],
        frame.len()
    );
    let id = frame[0];
    assert_ne!(server_rule(id), Rule::Stop, "engine frame has stop id 0x{id:02X}");
    assert_ne!(server_rule(id), Rule::Refuse, "engine frame has refused id 0x{id:02X}");
    assert_ne!(server_rule(id), Rule::Drop, "engine frame has dropped id 0x{id:02X}");
    assert!(id < 0xB5, "engine frame id 0x{id:02X} >= 0xB5");

    let rows = |t: Table| tables.maps().classic_rows(t);
    match id {
        0x03 => {
            assert!(frame[1] < 5, "0x03 act {}", frame[1]);
            assert!(usize::from(u16_le(frame, 6)) < 137, "0x03 area {}", u16_le(frame, 6));
        }
        0x07 | 0x08 => assert!((1..137).contains(&usize::from(frame[5])), "0x{id:02X} area {}", frame[5]),
        0x11 => assert!(usize::from(u16_le(frame, 6)) < rows(Table::Overlay), "0x11 overlay out of table"),
        0x1D..=0x1F => assert!(usize::from(frame[1]) < rows(Table::ItemStatCost), "0x{id:02X} stat {}", frame[1]),
        0x20 => assert!(usize::from(frame[5]) < rows(Table::ItemStatCost), "0x20 stat {}", frame[5]),
        0x21..=0x23 => assert!(usize::from(u16_le(frame, 7)) < rows(Table::Skills), "0x{id:02X} skill out of table"),
        0x3E => {
            let parsed = parse_item_stat_for_profile(frame, DataProfile::Legacy114d)
                .unwrap_or_else(|| panic!("invalid classic 0x3E: {frame:02X?}"));
            assert!(usize::from(parsed.stat) < rows(Table::ItemStatCost), "0x3E stat {}", parsed.stat);
        }
        0x3F => {
            let sk = u16_le(frame, 6);
            assert!(sk == u16::MAX || usize::from(sk) < rows(Table::Skills), "0x3F skill {sk}");
        }
        0x4C => assert!(usize::from(u16_le(frame, 6)) < rows(Table::Skills), "0x4C skill out of table"),
        0x4D if frame[1] != 2 => {
            let sk = u32_le(frame, 6);
            assert!((sk as usize) < rows(Table::Skills), "0x4D skill {sk}");
        }
        0x51 => assert!(usize::from(u16_le(frame, 6)) < rows(Table::Objects), "0x51 object out of table"),
        0x59 => assert!(usize::from(frame[5]) < rows(Table::CharStats), "0x59 class {}", frame[5]),
        0x5A if frame[1] == 6 => match frame[7] {
            1 => {
                let m = u32_le(frame, 3);
                assert!(m == u32::MAX || (m as usize) < rows(Table::MonStats), "0x5A monster {m}");
            }
            2 => assert!((u32_le(frame, 3) as usize) < rows(Table::Objects), "0x5A object {}", u32_le(frame, 3)),
            _ => {}
        },
        0x5B => assert!(usize::from(frame[7]) < rows(Table::CharStats), "0x5B class {}", frame[7]),
        0x5D if frame[1] == 0x21 && frame[2] == 0x10 => {
            assert!(usize::from(u16_le(frame, 4)) < rows(Table::Sounds), "0x5D sound out of table");
        }
        0x60 => assert_ne!(frame[2], 137, "0x60 leaked area 137"),
        0x73 => assert!(usize::from(u16_le(frame, 5)) < rows(Table::Missiles), "0x73 missile out of table"),
        0x7A => {
            assert!(usize::from(frame[2]) < rows(Table::PetType), "0x7A pet type {}", frame[2]);
            assert!(usize::from(u16_le(frame, 3)) < rows(Table::MonStats), "0x7A monster out of table");
        }
        0x7B => {
            let sk = u16_le(frame, 2) & 0x0FFF;
            if sk != 0x0FFF {
                assert!(usize::from(sk) < rows(Table::Skills), "0x7B skill {sk}");
            }
        }
        0x7F => assert_ne!(u16_le(frame, 8), 137, "0x7F leaked area 137"),
        0x81 => {
            assert!(usize::from(frame[1]) < rows(Table::PetType), "0x81 pet type {}", frame[1]);
            assert!(usize::from(u16_le(frame, 2)) < rows(Table::MonStats), "0x81 monster out of table");
        }
        0x94 => {
            for i in 0..usize::from(frame[1]) {
                assert!(usize::from(u16_le(frame, 6 + 3 * i)) < rows(Table::Skills), "0x94 skill out of table");
            }
        }
        0x98 => {
            let m = u16_le(frame, 5);
            assert!(m == u16::MAX || usize::from(m) < rows(Table::MonStats), "0x98 monster {m}");
        }
        0x99 | 0x9A => assert!(usize::from(u16_le(frame, 6)) < rows(Table::Skills), "0x{id:02X} skill out of table"),
        0x9E..=0xA2 => assert!(usize::from(frame[1]) < rows(Table::ItemStatCost), "0x{id:02X} stat {}", frame[1]),
        0xA3 => assert!(usize::from(u16_le(frame, 2)) < rows(Table::Skills), "0xA3 skill out of table"),
        0xA4 => assert!(usize::from(u16_le(frame, 1)) < rows(Table::MonStats), "0xA4 monster out of table"),
        0xA5 => assert!(usize::from(u16_le(frame, 6)) < rows(Table::Skills), "0xA5 skill out of table"),
        0xA7..=0xAA => {
            let (decoded, consumed) = decode_state_message_for_profile(frame, DataProfile::Legacy114d, |s| {
                tables.engine().stats.get(usize::from(s)).map(|r| r.send)
            })
            .unwrap_or_else(|e| panic!("invalid classic state 0x{id:02X}: {e:?} ({frame:02X?})"));
            assert_eq!(consumed, frame.len(), "classic state 0x{id:02X} length mismatch");
            match decoded {
                StateMessage::On { state, .. } | StateMessage::Off { state, .. } => {
                    assert!(usize::from(state) < rows(Table::States), "0x{id:02X} state {state}");
                }
                StateMessage::Set { state, stats, .. } => {
                    assert!(usize::from(state) < rows(Table::States), "0xA8 state {state}");
                    for s in stats {
                        assert!(usize::from(s.stat) < rows(Table::ItemStatCost), "0xA8 stat {}", s.stat);
                    }
                }
                StateMessage::All { states, .. } => {
                    for (state, maybe_stats) in states {
                        assert!(usize::from(state) < rows(Table::States), "0xAA state {state}");
                        if let Some(stats) = maybe_stats {
                            for s in stats {
                                assert!(usize::from(s.stat) < rows(Table::ItemStatCost), "0xAA stat {}", s.stat);
                            }
                        }
                    }
                }
            }
        }
        0xAC => {
            let class = u16_le(frame, 5);
            assert!(usize::from(class) < rows(Table::MonStats), "0xAC monster {class}");
            let assign = ClassicAssign { tables };
            let bits = decode_assign_bits(MonsterClassId(class), &frame[13..], Some(&assign));
            if let Some(su) = bits.unique.and_then(|u| u.superunique_id) {
                assert!(usize::from(su.0) < rows(Table::SuperUniques), "0xAC superunique {}", su.0);
            }
            for s in bits.stats {
                assert!(usize::from(s.stat) < rows(Table::ItemStatCost), "0xAC stat {}", s.stat);
            }
        }
        _ => {}
    }
}

fn assert_server_frame_valid(frame: &[u8]) {
    assert_eq!(c2s_frame_len(frame), FrameLen::Complete(frame.len()), "C2S sizer disagrees on {frame:02X?}");
}

fn fill_bytes(buf: &mut [u8], src: &[u8]) {
    for (i, dst) in buf.iter_mut().enumerate() {
        *dst = src.get(i).copied().unwrap_or(0);
    }
}

fn native_server_frame(id: u8, payload: &[u8]) -> Vec<u8> {
    if id >= 0xE0 {
        let mut out = Vec::with_capacity(1 + payload.len().min(64));
        out.push(id);
        out.extend_from_slice(&payload[..payload.len().min(64)]);
        return out;
    }
    let width = SERVER_WIDTHS.get(usize::from(id)).copied().unwrap_or(0);
    if width == 0 {
        let mut out = Vec::with_capacity(1 + payload.len().min(32));
        out.push(id);
        out.extend_from_slice(&payload[..payload.len().min(32)]);
        return out;
    }
    let fixed = match id {
        0x1D => Some(4usize),
        0x1E => Some(5),
        0x1F => Some(7),
        0x20 => Some(11),
        _ if width > 0 => Some(width as usize),
        _ => None,
    };
    if let Some(len) = fixed {
        let mut buf = vec![0u8; len];
        buf[0] = id;
        fill_bytes(&mut buf[1..], payload);
        return buf;
    }
    let frame = match id {
        0x16 => {
            let count = 1 + (payload.first().copied().unwrap_or(0) % 15) as usize;
            let len = 5 + 8 * count;
            let mut buf = vec![0u8; len];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[1..3].copy_from_slice(&(len as u16).to_le_bytes());
            buf[4] = count as u8;
            buf
        }
        0x26 => {
            let mut buf = vec![0u8; 10];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            let split = payload.len().min(32) / 2;
            for &b in payload.get(..split).unwrap_or(&[]) {
                if b != 0 {
                    buf.push(b);
                }
            }
            buf.push(0);
            for &b in payload.get(split..payload.len().min(64)).unwrap_or(&[]) {
                if b != 0 {
                    buf.push(b);
                }
            }
            buf.push(0);
            buf
        }
        0x3E => {
            let len = 2 + (payload.len().min(60));
            let mut buf = vec![0u8; len];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[1] = len as u8;
            buf
        }
        0x5B => {
            let len = 36 + (payload.len().min(48));
            let mut buf = vec![0u8; len];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[1..3].copy_from_slice(&(len as u16).to_le_bytes());
            buf
        }
        0x94 => {
            let count = (payload.first().copied().unwrap_or(0) % 24) as usize;
            let len = 6 + 3 * count;
            let mut buf = vec![0u8; len];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[1] = count as u8;
            buf
        }
        0x9C => {
            let len = 14 + payload.len().min(64);
            let mut buf = vec![0u8; len];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[2] = len as u8;
            buf
        }
        0x9D => {
            let len = 19 + payload.len().min(64);
            let mut buf = vec![0u8; len];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[2] = len as u8;
            buf
        }
        0xA6 => {
            let len = 4 + payload.len().min(64);
            let mut buf = vec![0u8; len];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[2..4].copy_from_slice(&(len as u16).to_le_bytes());
            buf
        }
        0xA8 | 0xAA => {
            let len = 7 + payload.len().min(96);
            let mut buf = vec![0u8; len];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[6] = len as u8;
            buf
        }
        0xAC => {
            let len = 13 + payload.len().min(96);
            let mut buf = vec![0u8; len];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[12] = len as u8;
            buf
        }
        0xAE => {
            let body = payload.len().min(64);
            let mut buf = vec![0u8; 3 + body];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[1..3].copy_from_slice(&(body as u16).to_le_bytes());
            buf
        }
        0xAF => {
            let body = payload.first().copied().unwrap_or(0).min(64) as usize;
            let len = if body == 0 { 2 } else { 1 + body };
            let mut buf = vec![0u8; len];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[1] = body as u8;
            buf
        }
        0xB3 => {
            let body = 1 + payload.len().min(64);
            let mut buf = vec![0u8; 7 + body];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[1] = body as u8;
            buf
        }
        _ => {
            let mut buf = vec![id];
            buf.extend_from_slice(&payload[..payload.len().min(32)]);
            buf
        }
    };
    if !(frame[0] == 0x94 && frame[1] == 0) {
        assert_eq!(
            s2c_frame_len_for_profile(&frame, DataProfile::D2r34Extended),
            FrameLen::Complete(frame.len()),
            "test generator produced bad native length for 0x{id:02X}"
        );
    }
    frame
}

fn client_frame(id: u8, payload: &[u8]) -> Vec<u8> {
    let width = CLIENT_WIDTHS.get(usize::from(id)).copied().unwrap_or(0);
    if width > 0 {
        let mut buf = vec![0u8; width as usize];
        buf[0] = id;
        fill_bytes(&mut buf[1..], payload);
        return buf;
    }
    if id == 0x15 {
        let mut buf = vec![0x15, payload.first().copied().unwrap_or(1), 0];
        for &b in payload.get(1..payload.len().min(40)).unwrap_or(&[]) {
            if b != 0 {
                buf.push(b);
            }
        }
        buf.extend_from_slice(&[0, 0, 0]);
        return buf;
    }
    let mut buf = vec![id];
    buf.extend_from_slice(&payload[..payload.len().min(32)]);
    buf
}

#[derive(Clone, Debug)]
enum Step {
    Server(u8, Vec<u8>),
    Wide(Vec<u8>),
    Client(u8, Vec<u8>),
}

fn step_strategy() -> impl Strategy<Value = Step> {
    prop_oneof![
        6 => (any::<u8>(), prop::collection::vec(any::<u8>(), 0..96)).prop_map(|(id, p)| Step::Server(id, p)),
        2 => prop::collection::vec(any::<u8>(), 0..96).prop_map(Step::Wide),
        2 => (any::<u8>(), prop::collection::vec(any::<u8>(), 0..48)).prop_map(|(id, p)| Step::Client(id, p)),
    ]
}

type StepResult = (Result<(), Fault>, Vec<Vec<u8>>, Vec<Vec<u8>>);

fn run_step(world: &mut World<DiscardItems>, step: &Step) -> StepResult {
    let mut out = Output::default();
    let res = match step {
        Step::Server(id, payload) => {
            let frame = native_server_frame(*id, payload);
            world.server_message(ServerMessage::Packet(&frame), &mut out)
        }
        Step::Wide(payload) => world.server_message(ServerMessage::Mod { channel: ModChannel::WideStates, payload }, &mut out),
        Step::Client(id, payload) => {
            let frame = client_frame(*id, payload);
            world.engine_message(&frame, &mut out)
        }
    };
    let to_engine = out.to_engine.iter().map(<[u8]>::to_vec).collect();
    let to_server = out.to_server.iter().map(<[u8]>::to_vec).collect();
    (res, to_engine, to_server)
}

proptest! {
    #![proptest_config(ProptestConfig { cases: 512, failure_persistence: None, ..ProptestConfig::default() })]

    #[test]
    fn every_server_id_any_bytes_preserves_invariants_and_determinism(
        id in any::<u8>(),
        payload in prop::collection::vec(any::<u8>(), 0..96),
    ) {
        let tables = shared_tables();
        let frame = native_server_frame(id, &payload);
        let mut w1 = World::new(tables.clone(), DiscardItems, JOIN);
        let mut w2 = World::new(tables.clone(), DiscardItems, JOIN);
        let mut out1 = Output::default();
        let mut out2 = Output::default();
        let r1 = w1.server_message(ServerMessage::Packet(&frame), &mut out1);
        let r2 = w2.server_message(ServerMessage::Packet(&frame), &mut out2);
        prop_assert_eq!(r1.is_ok(), r2.is_ok());
        if let (Err(e1), Err(e2)) = (&r1, &r2) {
            prop_assert_eq!(e1.reason, e2.reason);
            prop_assert_eq!(e1.what, e2.what);
        }
        let e1: Vec<Vec<u8>> = out1.to_engine.iter().map(<[u8]>::to_vec).collect();
        let e2: Vec<Vec<u8>> = out2.to_engine.iter().map(<[u8]>::to_vec).collect();
        let s1: Vec<Vec<u8>> = out1.to_server.iter().map(<[u8]>::to_vec).collect();
        let s2: Vec<Vec<u8>> = out2.to_server.iter().map(<[u8]>::to_vec).collect();
        prop_assert_eq!(&e1, &e2);
        prop_assert_eq!(&s1, &s2);
        prop_assert_eq!(w1.skipped(), w2.skipped());
        for f in &e1 {
            assert_engine_frame_valid(f, &tables);
        }
        for f in &s1 {
            assert_server_frame_valid(f);
        }
    }

    #[test]
    fn mixed_stream_preserves_invariants_and_determinism(
        steps in prop::collection::vec(step_strategy(), 1..24),
    ) {
        let tables = shared_tables();
        let mut w1 = World::new(tables.clone(), DiscardItems, JOIN);
        let mut w2 = World::new(tables.clone(), DiscardItems, JOIN);
        for step in &steps {
            let (r1, e1, s1) = run_step(&mut w1, step);
            let (r2, e2, s2) = run_step(&mut w2, step);
            prop_assert_eq!(r1.is_ok(), r2.is_ok());
            prop_assert_eq!(&e1, &e2);
            prop_assert_eq!(&s1, &s2);
            for f in &e1 {
                assert_engine_frame_valid(f, &tables);
            }
            for f in &s1 {
                assert_server_frame_valid(f);
            }
        }
        prop_assert_eq!(w1.skipped(), w2.skipped());
    }
}

#[test]
fn sweep_all_256_ids_both_directions() {
    let tables = shared_tables();
    let samples: [&[u8]; 4] =
        [&[], &[0; 96], &[0xFF; 96], &[0x01, 0x02, 0x05, 0x07, 0x10, 0x80, 0xFE, 0x7F, 0x3B, 0x00, 0x89, 0x00]];
    for id in 0..=u8::MAX {
        for sample in samples {
            let mut w = World::new(tables.clone(), DiscardItems, JOIN);
            let mut out = Output::default();
            let sframe = native_server_frame(id, sample);
            let res = w.server_message(ServerMessage::Packet(&sframe), &mut out);
            if server_rule(id) == Rule::Stop {
                assert!(res.is_err(), "stop server id 0x{id:02X} must return Err");
            }
            for f in out.to_engine.iter() {
                assert_engine_frame_valid(f, &tables);
            }
            let mut out_c = Output::default();
            let cframe = client_frame(id, sample);
            let _ = w.engine_message(&cframe, &mut out_c);
            for f in out_c.to_engine.iter() {
                assert_engine_frame_valid(f, &tables);
            }
            for f in out_c.to_server.iter() {
                assert_server_frame_valid(f);
            }
            if client_rule(id) == Rule::Stop || client_rule(id) == Rule::Refuse || client_rule(id) == Rule::Drop {
                assert!(out_c.to_server.is_empty(), "non-forwarded C2S id 0x{id:02X} reached server");
            }
        }
    }
}

#[test]
fn unit_memory_does_not_grow_without_bound() {
    let tables = shared_tables();
    let drop_obj = (0..tables.maps().native_rows(Table::Objects) as u32)
        .find(|&n| tables.maps().to_classic(Table::Objects, n) == xplay_core::maps::Classic::Dropped)
        .unwrap() as u16;

    // Exceeding 65,536 distinct players via 0x59 must fault instead of growing unbounded.
    let mut w = World::new(tables.clone(), DiscardItems, JOIN);
    let mut faulted = false;
    for guid in 1u32..=70_000 {
        let mut p = [0u8; 26];
        p[0] = 0x59;
        p[1..5].copy_from_slice(&guid.to_le_bytes());
        p[5] = 0;
        p[22..24].copy_from_slice(&100u16.to_le_bytes());
        p[24..26].copy_from_slice(&100u16.to_le_bytes());
        let mut out = Output::default();
        if w.server_message(ServerMessage::Packet(&p), &mut out).is_err() {
            faulted = true;
            assert!(guid <= 65_537, "player map grew past cap at guid {guid}");
            break;
        }
    }
    assert!(faulted, "0x59 player map grew past 70,000 entries without bounding");

    // Adding and removing players (0x59 + 0x5C) or objects (0x51 + 0x0A) 80,000 times must stay bounded and never fault.
    let mut w = World::new(tables.clone(), DiscardItems, JOIN);
    for guid in 1u32..=80_000 {
        let mut p59 = [0u8; 26];
        p59[0] = 0x59;
        p59[1..5].copy_from_slice(&guid.to_le_bytes());
        p59[22..24].copy_from_slice(&100u16.to_le_bytes());
        p59[24..26].copy_from_slice(&100u16.to_le_bytes());
        let mut p5c = [0u8; 5];
        p5c[0] = 0x5C;
        p5c[1..5].copy_from_slice(&guid.to_le_bytes());
        let mut p51 = [0u8; 14];
        p51[0] = 0x51;
        p51[1] = 2;
        p51[2..6].copy_from_slice(&guid.to_le_bytes());
        p51[6..8].copy_from_slice(&drop_obj.to_le_bytes());
        p51[8..10].copy_from_slice(&100u16.to_le_bytes());
        p51[10..12].copy_from_slice(&100u16.to_le_bytes());
        let mut p0a = [0u8; 6];
        p0a[0] = 0x0A;
        p0a[1] = 2;
        p0a[2..6].copy_from_slice(&guid.to_le_bytes());
        let mut out = Output::default();
        w.server_message(ServerMessage::Packet(&p59), &mut out).unwrap();
        w.server_message(ServerMessage::Packet(&p5c), &mut out).unwrap();
        w.server_message(ServerMessage::Packet(&p51), &mut out).unwrap();
        w.server_message(ServerMessage::Packet(&p0a), &mut out).unwrap();
    }

    // Exceeding 65,536 distinct objects via 0x51 must fault, and 0xB0 must reset unit memory.
    let mut w = World::new(tables.clone(), DiscardItems, JOIN);
    let mut obj_faulted = false;
    for guid in 1u32..=70_000 {
        let mut p51 = [0u8; 14];
        p51[0] = 0x51;
        p51[1] = 2;
        p51[2..6].copy_from_slice(&guid.to_le_bytes());
        p51[6..8].copy_from_slice(&0x3Bu16.to_le_bytes());
        p51[8..10].copy_from_slice(&100u16.to_le_bytes());
        p51[10..12].copy_from_slice(&100u16.to_le_bytes());
        let mut out = Output::default();
        if w.server_message(ServerMessage::Packet(&p51), &mut out).is_err() {
            obj_faulted = true;
            assert!(guid <= 65_537, "object map grew past cap at guid {guid}");
            break;
        }
    }
    assert!(obj_faulted, "0x51 object map grew past 70,000 entries without bounding");

    // 0xB0 clears unit memory so another batch of objects fits.
    let mut out = Output::default();
    w.server_message(ServerMessage::Packet(&[0xB0]), &mut out).unwrap();
    for guid in 1u32..=100 {
        let mut p51 = [0u8; 14];
        p51[0] = 0x51;
        p51[1] = 2;
        p51[2..6].copy_from_slice(&guid.to_le_bytes());
        p51[6..8].copy_from_slice(&0x3Bu16.to_le_bytes());
        p51[8..10].copy_from_slice(&100u16.to_le_bytes());
        p51[10..12].copy_from_slice(&100u16.to_le_bytes());
        w.server_message(ServerMessage::Packet(&p51), &mut out).unwrap();
    }
}
