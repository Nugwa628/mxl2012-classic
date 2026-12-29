//! Fuzz target `stream`: feeds native S2C packets, wide states, and C2S engine packets through World with Step 3 checks.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![no_main]

use std::sync::{Arc, OnceLock};

use d2_gs::d2gs_messages::{CLIENT_WIDTHS, FrameLen, SERVER_WIDTHS, c2s_frame_len, s2c_frame_len};
use d2_gs::item_commands::parse_item_stat_for_profile;
use d2_gs::monsters::{AssignTables, MonsterClassId, decode_assign_bits};
use d2_gs::unit_states::{SendWidth, StateMessage, decode_state_message_for_profile};
use d2_tables::DataProfile;
use libfuzzer_sys::fuzz_target;
use xplay_core::maps::{MapBundle, Table};
use xplay_core::translate::{Fault, ItemTranslator, ModChannel, Output, ServerMessage, Translator};
use xplay_world::rules::{Rule, client_rule, server_rule};
use xplay_world::tables::{SkillRow, StatRow};
use xplay_world::{EngineTables, Join, Tables, World};

const WITH_PARAM: [usize; 4] = [83, 98, 151, 188];
const JOIN: Join = Join { token: 0x1122_3344, game_id: 0x5566, class_id: 1, name: *b"Fuzz\0\0\0\0\0\0\0\0\0\0\0\0" };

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
                        send: match n {
                            350 => SendWidth { bits: 10, param_bits: 0, signed: false },
                            355 => SendWidth { bits: 16, param_bits: 0, signed: false },
                            _ => SendWidth {
                                bits: 1 + (n % 32) as u8,
                                param_bits: if n % 5 == 0 || WITH_PARAM.contains(&n) { 16 } else { 0 },
                                signed: n % 3 == 0,
                            },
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

fn fill_bytes(buf: &mut [u8], src: &[u8]) {
    for (i, dst) in buf.iter_mut().enumerate() {
        *dst = src.get(i).copied().unwrap_or(0);
    }
}

fn shape_native_server(raw: &[u8]) -> Vec<u8> {
    let Some(&id) = raw.first() else {
        return Vec::new();
    };
    let payload = &raw[1..];
    if id >= 0xE0 {
        return raw.to_vec();
    }
    let width = SERVER_WIDTHS.get(usize::from(id)).copied().unwrap_or(0);
    if width == 0 {
        return raw.to_vec();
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
    match id {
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
            let len = 2 + payload.len().min(96);
            let mut buf = vec![0u8; len];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[1] = len as u8;
            buf
        }
        0x5B => {
            let len = 36 + payload.len().min(48);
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
        0xA6 => {
            let len = 4 + payload.len().min(64);
            let mut buf = vec![0u8; len];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[2..4].copy_from_slice(&(len as u16).to_le_bytes());
            buf
        }
        0xA8 | 0xAA => {
            let len = 7 + payload.len().min(128);
            let mut buf = vec![0u8; len];
            buf[0] = id;
            fill_bytes(&mut buf[1..], payload);
            buf[6] = len as u8;
            buf
        }
        0xAC => {
            let len = 13 + payload.len().min(128);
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
        _ => raw.to_vec(),
    }
}

fn shape_client(raw: &[u8]) -> Vec<u8> {
    let Some(&id) = raw.first() else {
        return Vec::new();
    };
    let payload = &raw[1..];
    let width = CLIENT_WIDTHS.get(usize::from(id)).copied().unwrap_or(0);
    if width > 0 {
        let mut buf = vec![0u8; width as usize];
        buf[0] = id;
        fill_bytes(&mut buf[1..], payload);
        return buf;
    }
    if id == 0x15 {
        let mut buf = vec![0x15, payload.first().copied().unwrap_or(1), 0];
        for &b in payload.get(1..payload.len().min(48)).unwrap_or(&[]) {
            if b != 0 {
                buf.push(b);
            }
        }
        buf.extend_from_slice(&[0, 0, 0]);
        return buf;
    }
    raw.to_vec()
}

fuzz_target!(|data: &[u8]| {
    let tables = shared_tables();
    let mut w1 = World::new(tables.clone(), DiscardItems, JOIN);
    let mut w2 = World::new(tables.clone(), DiscardItems, JOIN);
    let mut cursor = data;
    let mut steps = 0usize;
    while cursor.len() >= 2 && steps < 128 {
        steps += 1;
        let tag = cursor[0];
        let len = usize::from(cursor[1]).min(cursor.len() - 2);
        let body = &cursor[2..2 + len];
        cursor = &cursor[2 + len..];

        let mut out1 = Output::default();
        let mut out2 = Output::default();
        let (r1, r2) = match tag & 3 {
            0 => (
                w1.server_message(ServerMessage::Packet(body), &mut out1),
                w2.server_message(ServerMessage::Packet(body), &mut out2),
            ),
            1 => {
                let shaped = shape_native_server(body);
                (
                    w1.server_message(ServerMessage::Packet(&shaped), &mut out1),
                    w2.server_message(ServerMessage::Packet(&shaped), &mut out2),
                )
            }
            2 => (
                w1.server_message(ServerMessage::Mod { channel: ModChannel::WideStates, payload: body }, &mut out1),
                w2.server_message(ServerMessage::Mod { channel: ModChannel::WideStates, payload: body }, &mut out2),
            ),
            _ => {
                let shaped = if tag & 4 != 0 { shape_client(body) } else { body.to_vec() };
                let r1 = w1.engine_message(&shaped, &mut out1);
                let r2 = w2.engine_message(&shaped, &mut out2);
                if let Some(&id) = shaped.first()
                    && matches!(client_rule(id), Rule::Stop | Rule::Refuse | Rule::Drop)
                {
                    assert!(out1.to_server.is_empty(), "disallowed C2S 0x{id:02X} reached server");
                }
                (r1, r2)
            }
        };

        assert_eq!(r1.is_ok(), r2.is_ok());
        let e1: Vec<&[u8]> = out1.to_engine.iter().collect();
        let e2: Vec<&[u8]> = out2.to_engine.iter().collect();
        let s1: Vec<&[u8]> = out1.to_server.iter().collect();
        let s2: Vec<&[u8]> = out2.to_server.iter().collect();
        assert_eq!(e1, e2);
        assert_eq!(s1, s2);
        for f in e1 {
            assert_engine_frame_valid(f, &tables);
        }
        for f in s1 {
            assert_eq!(c2s_frame_len(f), FrameLen::Complete(f.len()), "bad C2S length: {f:02X?}");
        }
    }
    assert_eq!(w1.skipped(), w2.skipped());
});
