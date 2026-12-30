//! Random play against a server that owns everything: nothing is lost or doubled, whatever comes in between.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use std::collections::VecDeque;
use std::time::{Duration, Instant};

use common::*;
use xplay_core::stash::*;
use xplay_stash::{Adapter, EngineIntercept, Operation, State};

struct Random(u64);

impl Random {
    fn next(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9E37_79B9_7F4A_7C15);
        let mixed = (self.0 ^ self.0 >> 30).wrapping_mul(0xBF58_476D_1CE4_E5B9);
        let mixed = (mixed ^ mixed >> 27).wrapping_mul(0x94D0_49BB_1331_11EB);
        mixed ^ mixed >> 31
    }

    fn below(&mut self, limit: usize) -> usize {
        (self.next() % limit as u64) as usize
    }

    fn one_in(&mut self, n: usize) -> bool {
        self.below(n) == 0
    }
}

/// How often the interesting things happened, so that a run that does nothing fails.
#[derive(Debug, Default)]
struct Seen {
    moves: usize,
    refusals: usize,
    hands: usize,
    hand_drops: usize,
    sends: usize,
    through_bag: usize,
}

struct Game {
    random: Random,
    server: Server,
    adapter: Adapter,
    items: Items,
    engine: Engine,
    now: Instant,
    to_server: VecDeque<Asked>,
    /// The stash operation whose end the client has not seen: when it began, and whether it was a `stash-send`.
    in_flight: Option<(Instant, bool)>,
    seen: Seen,
}

impl Game {
    fn new(seed: u64) -> Self {
        let mut goods = Goods { level: 30, gold: 200_000, ..Goods::default() };
        goods.page_gold = [0, PAGE_GOLD, 2_400_000, 5, 100_000];
        for (i, kind) in Kind::ALL.into_iter().enumerate() {
            goods.give(kind, Where::Bag { x: 2 * i as u8, y: 0 });
            goods.pages[0].push((kind, 2 * i as u8, 4));
            goods.pages[3].push((kind, 2 * i as u8, 0));
        }
        for y in 3..6 {
            goods.give(Kind::Rune, Where::Bag { x: 0, y });
        }
        goods.give(Kind::Ring, Where::Personal { x: 3, y: 3 });
        goods.stacks = [(Kind::Rune, 97), (Kind::Tall, 5)].into();
        let mut game = Self {
            random: Random(seed),
            server: Server::new(goods),
            adapter: Adapter::new(true),
            items: Items::default(),
            engine: Engine::default(),
            now: Instant::now(),
            to_server: VecDeque::new(),
            in_flight: None,
            seen: Seen::default(),
        };
        game.adapter.on_own_unit(PLAYER);
        game
    }

    fn hand_out(&mut self, out: StashOutput) {
        self.engine.take(&out.to_engine);
        let asked = out.requests.len() + out.sends.len();
        assert!(asked <= 1, "two operations at once");
        if asked == 1 {
            assert!(self.in_flight.is_none(), "a second operation in flight");
            self.in_flight = Some((self.now, !out.sends.is_empty()));
            self.seen.sends += out.sends.len();
        }
        self.seen.through_bag += out.native.len();
        self.to_server.extend(out.native.into_iter().map(Asked::Native));
        self.to_server.extend(out.requests.into_iter().map(Asked::Request));
        self.to_server.extend(out.sends.into_iter().map(Asked::Send));
    }

    fn engine_sends(&mut self, packet: &[u8]) {
        let goods = &self.server.goods;
        let purse = (!self.random.one_in(4)).then_some(Purse { gold: goods.gold, level: goods.level });
        match self.adapter.on_engine_packet(packet, &mut self.items, purse, self.now) {
            EngineIntercept::Pass => {
                assert!(!packet[1..].windows(4).any(|at| is_synthetic(u32::from_le_bytes(at.try_into().unwrap()))), "leaked: {packet:x?}");
                self.to_server.push_back(Asked::Native(packet.to_vec()));
            }
            EngineIntercept::Also(out) => {
                assert_eq!(packet, pressed(0x12, 0));
                self.engine.counts.clear();
                self.engine.tab = None;
                self.hand_out(out);
                assert!(self.engine.page.is_empty() && self.engine.hand.is_none());
            }
            EngineIntercept::Taken(out) => self.hand_out(out),
        }
    }

    fn some_guid(&mut self) -> u32 {
        let guids: Vec<u32> =
            self.engine.page.keys().copied().chain(self.items.own.iter().map(|item| item.guid)).chain([synthetic_guid(4, 9, 9)]).collect();
        guids[self.random.below(guids.len())]
    }

    fn play(&mut self) {
        let amount = self.random.below(300_000) as u32;
        let kind = Kind::ALL[self.random.below(5)];
        let guid = self.some_guid();
        let full = self.engine.hand.is_some() || self.items.own.iter().any(|item| item.at == Where::Cursor);
        let choice = if full && self.random.one_in(2) { 16 } else { self.random.below(20) };
        let packet = match choice {
            // The hand's item to the ground, the body, the belt, a socket and the cube.
            16 if self.engine.hand.is_some() && self.random.one_in(4) => {
                let (id, length) = [(0x17, 5), (0x1A, 9), (0x23, 9), (0x28, 9), (0x2A, 9)][self.random.below(5)];
                let mut packet = vec![id];
                packet.extend(self.engine.hand.unwrap_or_default().to_le_bytes());
                packet.resize(length, 0);
                packet
            }
            0..=2 => pressed(0x100, 1 | (self.random.below(5) as u32) << 8),
            3 | 4 if self.random.one_in(2) => pressed(0x100, [0, 2, 4][self.random.below(3)]),
            3..=7 => pressed(0x101, guid),
            8 | 9 => {
                let (count, target) = [(1, 0), (1, 1), (3, 1), (255, 1), (1, 2)][self.random.below(5)];
                pressed(0x102, u32::from(kind.number()) | count << 16 | target << 24)
            }
            10 => pressed(0x103, 0),
            11 => pressed(0x104, 0),
            12 => pressed(0x105, amount),
            13 => pressed(0x106, amount),
            14 | 15 => {
                let shared = self.engine.page.keys().next().copied().filter(|_| self.random.one_in(2));
                picked(shared.unwrap_or(guid))
            }
            16..=18 => {
                let own = self.items.own.iter().find(|item| item.at == Where::Cursor).map(|item| item.guid);
                let page = [0, 4, 5, 5, 3][self.random.below(5)];
                dropped(self.engine.hand.or(own).unwrap_or(guid), self.random.below(11) as u32, self.random.below(11) as u32, page)
            }
            _ => pressed(0x12, 0),
        };
        let had = self.engine.hand;
        // The engine names an item only while it has it, and picks nothing up with a full hand.
        if packet[0] == 0x19 && full {
            return;
        }
        let asked = self.to_server.len();
        self.engine_sends(&packet);
        self.seen.hands += usize::from(had.is_none() && self.engine.hand.is_some());
        self.seen.hand_drops += usize::from(packet[0] == 0x18 && had.is_some() && self.to_server.len() > asked);
    }

    fn deliver(&mut self) {
        let Some(event) = self.server.events.pop_front() else { return };
        self.items.views.clone_from(&self.server.views);
        let out = match event {
            Event::Own(own) => {
                self.items.own = own;
                self.adapter.on_native_item_seen(&mut self.items, self.now)
            }
            Event::Stash(frame) => {
                let before = self.adapter.state();
                let out = self.adapter.on_server_stash(&frame, &mut self.items, self.now).unwrap();
                if matches!(before, State::Busy { op: Operation::Request { .. } | Operation::Send { .. }, .. })
                    && !matches!(self.adapter.state(), State::Busy { .. })
                {
                    self.in_flight = None;
                    self.seen.refusals += usize::from(frame[0] == 0xE6 && frame.len() == 15 && frame[1] == 2);
                    self.seen.moves += 1;
                }
                out
            }
            Event::Reply(payload) => {
                let out = self.adapter.on_server_stash_send(&payload, &mut self.items).unwrap();
                if !matches!(self.adapter.state(), State::Busy { .. }) {
                    self.in_flight = None;
                }
                out
            }
        };
        self.hand_out(out);
    }

    fn step(&mut self) {
        match self.random.below(15) {
            0..=3 => self.play(),
            4..=6 => (0..self.random.below(30)).for_each(|_| self.deliver()),
            7 | 12..=14 => {
                if let Some(asked) = self.to_server.pop_front() {
                    let (refuse, reply_last) = (self.random.one_in(8), self.random.one_in(2));
                    self.server.handle(&asked, refuse, reply_last);
                }
            }
            8 | 9 => {
                self.now += Duration::from_millis(self.random.below(400) as u64);
                // The wait for a `stash-send` answer is the only one that ends by itself.
                let out = self.adapter.on_tick(self.now, &mut self.items);
                if self.in_flight.is_some_and(|(_, send)| send) && !matches!(self.adapter.state(), State::Busy { op: Operation::Send { .. }, .. }) {
                    self.in_flight = None;
                }
                self.hand_out(out);
            }
            10 if self.random.one_in(10) => {
                // Another edit of the account's stash, as a mod makes it.
                let page = self.random.below(5);
                if let Some((kind, ..)) = self.server.goods.pages[page].pop() {
                    let tab = d2_gs::stash::Tab::Shared(page as u8);
                    let cells = (0..100u8).map(|i| (9 - i / 10, i % 10));
                    let free = cells.into_iter().find(|&(x, y)| kind == Kind::Flat || self.server.goods.fits(tab, x, y, kind.size()));
                    let (x, y) = free.unwrap();
                    self.server.goods.pages[page].push((kind, x, y));
                }
                self.server.checkpoint(false);
            }
            11 if self.random.one_in(4) => {
                let guid = self.some_guid();
                let tab = [255, 0, 3, 4, 9][self.random.below(5)];
                let payload = d2_mod::net::builtin_wire::stash_send::encode_request(
                    d2_mod::net::builtin_wire::stash_send::Request { guid, tab },
                );
                let out = self.adapter.on_engine_stash_send(&payload, &mut self.items, self.now);
                assert!(out.sends.is_empty() || !is_synthetic(guid));
                self.hand_out(out);
            }
            _ => {
                self.adapter.on_engine_ready();
            }
        }
    }

    /// Everything on its way arrives.
    fn settle(&mut self) {
        for _ in 0..400 {
            while let Some(asked) = self.to_server.pop_front() {
                self.server.handle(&asked, false, false);
            }
            while !self.server.events.is_empty() {
                self.deliver();
            }
            self.now += Duration::from_millis(500);
            let out = self.adapter.on_tick(self.now, &mut self.items);
            if !matches!(self.adapter.state(), State::Busy { op: Operation::Send { .. }, .. }) && self.in_flight.is_some_and(|(_, send)| send) {
                self.in_flight = None;
            }
            self.hand_out(out);
        }
        assert!(matches!(self.adapter.state(), State::Idle { .. }), "{:?}", self.adapter.state());
    }

    /// The engine shows what the server has.
    fn compare(&self) {
        let goods = &self.server.goods;
        let Some((tab, page)) = self.engine.tab else { return };
        if tab == 1 {
            let showable = goods.pages[usize::from(page)].iter().filter(|item| item.0 != Kind::Flat);
            let expected: std::collections::BTreeMap<u32, Vec<u8>> = showable
                .map(|&(kind, x, y)| (synthetic_guid(page, x, y), shared_item(kind, x, y).raw))
                .filter(|(guid, _)| Some(*guid) != self.engine.hand)
                .collect();
            assert_eq!(self.engine.page, expected);
            let on_page = |&(_, x, y): &(Kind, u8, u8)| Some(synthetic_guid(page, x, y)) == self.engine.hand;
            assert!(self.engine.hand.is_none() || goods.pages[usize::from(page)].iter().any(on_page), "the hand's item is gone");
            assert_eq!(self.engine.gold, goods.page_gold[usize::from(page)]);
        } else {
            assert!(self.engine.page.is_empty() && self.engine.hand.is_none());
        }
        for kind in [Kind::Rune, Kind::Tall] {
            assert_eq!(self.engine.counts.get(&kind.number()).copied().unwrap_or(0), goods.stacks.get(&kind).copied().unwrap_or(0));
        }
    }
}

fn run(seeds: std::ops::Range<u64>) {
    let mut all = Seen::default();
    for seed in seeds {
        let mut game = Game::new(seed);
        let total = game.server.goods.total();
        for step in 0..600 {
            game.step();
            assert_eq!(game.server.goods.total(), total, "seed {seed}, step {step}");
        }
        if seed % 2 == 0 {
            game.settle();
            game.compare();
        }
        // The connection ends here, with whatever is on its way: what the server has is all there is.
        if seed % 4 == 1 {
            while let Some(asked) = game.to_server.pop_front() {
                game.server.handle(&asked, false, false);
            }
        }
        assert_eq!(game.server.goods.total(), total, "seed {seed}, at the end");
        let seen = game.seen;
        all.moves += seen.moves;
        all.refusals += seen.refusals;
        all.hands += seen.hands;
        all.hand_drops += seen.hand_drops;
        all.sends += seen.sends;
        all.through_bag += seen.through_bag;
    }
    let least = [all.moves, all.refusals, all.hands, all.hand_drops, all.sends, all.through_bag].into_iter().min();
    assert!(least > Some(100), "too little happened: {all:?}");
}

#[test]
fn nothing_is_lost_or_doubled_1() {
    run(0..500);
}

#[test]
fn nothing_is_lost_or_doubled_2() {
    run(500..1000);
}

#[test]
fn nothing_is_lost_or_doubled_3() {
    run(1000..1500);
}
