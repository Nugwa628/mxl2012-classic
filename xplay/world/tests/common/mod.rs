//! A game with made-up tables of the right number of rows, for every test file.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(dead_code, clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing, clippy::type_complexity)]

pub mod expect;

use std::sync::Arc;

use d2_gs::unit_states::SendWidth;
use xplay_core::frames::Frames;
use xplay_core::maps::{MapBundle, Table};
use xplay_core::stash::{OwnItem, Show, StashItem, StashItems, StashView};
use xplay_core::translate::{Fault, ItemTranslator, Output, ServerMessage, Skipped, Translator};
use xplay_world::tables::{SkillRow, StatRow};
use xplay_world::{EngineTables, Join, Tables, World};

/// Stats whose parameter means something by their number: class, state, skill, tab of a class.
const WITH_PARAM: [usize; 4] = [83, 98, 151, 188];

/// Rows by formula. Stat n: 1 + n % 32 bits, a parameter of 16 bits for every fifth, signed for every third. The parameter
/// of stat 20 is a skill, that of 25 and 30 a level and a skill.
pub fn made_up_rows(maps: &MapBundle) -> EngineTables {
    let rows = |table| maps.classic_rows(table);
    EngineTables {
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
            // Every 50th has an animation that no player has.
            .map(|n| SkillRow { anim: if n % 50 == 49 { 20 } else { (n % 20) as u8 }, charges: n % 7 == 0, starts: n % 2 == 0 })
            .collect(),
        objects: vec![0xFF; rows(Table::Objects)],
        item_states: (0..rows(Table::States)).map(|n| n % 2 == 0).collect(),
        max_levels: vec![150; rows(Table::CharStats)],
    }
}

/// Hands every item message on as it is and remembers which units were removed.
#[derive(Default)]
pub struct NoItems {
    pub removed: Vec<u32>,
    /// Leaves item messages out.
    pub silent: bool,
    /// Leaves before the next message that is no item.
    pub held: Option<Vec<u8>>,
}

impl ItemTranslator for NoItems {
    fn item_message(&mut self, message: &[u8], out: &mut Output) -> Result<(), Fault> {
        if self.silent { Ok(()) } else { Ok(out.to_engine.push(message)?) }
    }
    fn may_pass(&mut self, out: &mut Output) -> Result<bool, Fault> {
        if let Some(held) = self.held.take() {
            out.to_engine.push(&held)?;
        }
        Ok(true)
    }
    fn item_removed(&mut self, guid: u32) {
        self.removed.push(guid);
    }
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
    fn skipped(&self) -> Vec<Skipped> {
        let one = Skipped { from_server: true, id: 0x9C, why: "left out", count: 1 };
        self.silent.then_some(one).into_iter().collect()
    }
}

impl StashItems for NoItems {
    fn own(&self) -> Vec<OwnItem> {
        Vec::new()
    }
    fn read(&self, _: &[u8]) -> Result<StashView, Fault> {
        Ok(StashView::default())
    }
    fn show(&mut self, _: &StashItem, _: u32, _: Show, _: &mut Frames) -> bool {
        false
    }
    fn stacks(&self, _: [u8; 4]) -> bool {
        false
    }
}

pub const OWN: u32 = 0x7EAD_0001;

pub const JOIN: Join = Join { token: 0x1122_3344, game_id: 0x5566, class_id: 1, name: *b"Tester\0\0\0\0\0\0\0\0\0\0" };

pub fn tables() -> Arc<Tables> {
    let maps = Arc::new(MapBundle::median().unwrap());
    let rows = made_up_rows(&maps);
    Arc::new(Tables::new(maps, rows).unwrap())
}

pub struct Game {
    pub world: World<NoItems>,
}

impl Game {
    pub fn new() -> Self {
        Self { world: World::new(tables(), NoItems::default(), JOIN) }
    }

    /// A game that has its own player already, unit [`OWN`].
    pub fn playing() -> Self {
        let mut game = Self::new();
        let mut join = vec![0x0B, 0];
        join.extend_from_slice(&OWN.to_le_bytes());
        assert_eq!(game.server(&join).len(), 1);
        game
    }

    /// What the engine and the server get for one message of the server.
    pub fn both(&mut self, message: ServerMessage<'_>) -> Result<(Vec<Vec<u8>>, Vec<Vec<u8>>), Fault> {
        let mut out = Output::default();
        self.world.server_message(message, &mut out)?;
        Ok((out.to_engine.iter().map(<[u8]>::to_vec).collect(), out.to_server.iter().map(<[u8]>::to_vec).collect()))
    }

    /// What the engine gets for one packet of the server.
    pub fn server(&mut self, packet: &[u8]) -> Vec<Vec<u8>> {
        self.both(ServerMessage::Packet(packet)).unwrap().0
    }

    /// What the server gets for one message of the engine.
    pub fn engine(&mut self, message: &[u8]) -> Vec<Vec<u8>> {
        let mut out = Output::default();
        self.world.engine_message(message, &mut out).unwrap();
        out.to_server.iter().map(<[u8]>::to_vec).collect()
    }

    /// Nothing was left out so far.
    pub fn world_is_quiet(&self) -> bool {
        self.world.skipped().is_empty()
    }

    /// How often a message with this id was left out, whole or in part.
    pub fn skipped(&self, from_server: bool, id: u8) -> u64 {
        self.world.skipped().iter().filter(|s| s.from_server == from_server && s.id == id).map(|s| s.count).sum()
    }
}
