//! Each rule of the adapter by itself.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

mod common;

use std::time::{Duration, Instant};

use common::*;
use d2_gs::stash::{Action, Request, Slot, Snapshot, Tab};
use d2_mod::net::builtin_wire::stash_send::{self, SendStatus};
use xplay_core::stash::*;
use xplay_stash::{Adapter, EngineIntercept, Operation, State};

const OTHER_TABLES: u16 = 3;
const NOT_SHOWN: u16 = 6;
const CUBE: u16 = 8;
const PAGE_FULL: u16 = 10;
const BAG_FULL: u16 = 11;
const NO_CUBE: u16 = 13;
const STACK_FULL: u16 = 14;
const NO_STACK: u16 = 15;
const LEFT_OVER: u16 = 16;
const GOLD_FULL: u16 = 19;

struct Bench {
    adapter: Adapter,
    items: Items,
    engine: Engine,
    now: Instant,
    generation: u64,
    purse: Option<Purse>,
    /// What was asked, in order; the other side of the test.
    requests: Vec<Request>,
    sends: Vec<Vec<u8>>,
    native: Vec<Vec<u8>>,
}

fn slot(tab: Tab, x: u8, y: u8) -> Slot {
    Slot { tab, x, y }
}

fn moved(from: Slot, to: Slot) -> Action {
    Action::Move { from, to, count: 0 }
}

fn view_of(pages: &[(usize, Kind, u8, u8)]) -> StashView {
    let mut view = StashView::default();
    for &(page, kind, x, y) in pages {
        view.pages[page].as_mut().unwrap().items.push(shared_item(kind, x, y));
    }
    view
}

fn stack(kind: Kind, count: u8) -> Material {
    Material { class: kind.class(), number: Some(kind.number()), count }
}

impl Bench {
    /// A game that has begun.
    fn new(view: StashView, own: &[(u32, Kind, Where)]) -> Self {
        let mut bench = Self::before(own);
        bench.snapshot(view);
        bench.adapter.on_engine_ready();
        bench
    }

    fn before(own: &[(u32, Kind, Where)]) -> Self {
        let own = own.iter().map(|&(guid, kind, at)| own_item(guid, kind, at)).collect();
        let mut adapter = Adapter::new(true);
        adapter.on_own_unit(PLAYER);
        Self {
            adapter,
            items: Items { own, ..Items::default() },
            engine: Engine::default(),
            now: Instant::now(),
            generation: 0,
            purse: Some(Purse { gold: 50_000, level: 10 }),
            requests: Vec::new(),
            sends: Vec::new(),
            native: Vec::new(),
        }
    }

    fn take(&mut self, out: StashOutput) {
        self.engine.take(&out.to_engine);
        self.requests.extend(out.requests.iter().map(|frame| Request::decode(frame).unwrap()));
        self.sends.extend(out.sends);
        self.native.extend(out.native);
    }

    fn send(&mut self, packet: &[u8]) -> &mut Self {
        match self.adapter.on_engine_packet(packet, &mut self.items, self.purse, self.now) {
            EngineIntercept::Taken(out) | EngineIntercept::Also(out) => self.take(out),
            EngineIntercept::Pass => panic!("not taken"),
        }
        self
    }

    fn passes(&mut self, packet: &[u8]) -> bool {
        self.adapter.on_engine_packet(packet, &mut self.items, self.purse, self.now) == EngineIntercept::Pass
    }

    fn open(&mut self, page: u32) -> &mut Self {
        self.send(&pressed(0x100, 1 | page << 8))
    }

    fn open_tab(&mut self, tab: u32) -> &mut Self {
        self.send(&pressed(0x100, tab))
    }

    fn frames(&mut self, view: StashView, final_save: bool) -> Vec<Vec<u8>> {
        self.items.views.push(view);
        self.generation += 1;
        let stash = image(self.items.views.len() - 1);
        Snapshot { generation: self.generation, final_save, character: Vec::new(), stash }.frames().unwrap()
    }

    fn server(&mut self, frame: &[u8]) {
        let out = self.adapter.on_server_stash(frame, &mut self.items, self.now).unwrap();
        self.take(out);
    }

    fn snapshot(&mut self, view: StashView) {
        self.frames(view, false).iter().for_each(|frame| self.server(frame));
    }

    fn last(&self) -> Request {
        *self.requests.last().unwrap()
    }

    fn refuse(&mut self) {
        let frame = self.last().result(self.generation, false).unwrap();
        self.server(&frame);
    }

    fn accept(&mut self, view: StashView) {
        let frame = self.last().result(self.generation, true).unwrap();
        self.server(&frame);
        self.snapshot(view);
    }

    fn own(&mut self, own: &[(u32, Kind, Where)]) {
        self.items.own = own.iter().map(|&(guid, kind, at)| own_item(guid, kind, at)).collect();
        let out = self.adapter.on_native_item_seen(&mut self.items, self.now);
        self.take(out);
    }

    fn wait(&mut self, millis: u64) {
        self.now += Duration::from_millis(millis);
        let out = self.adapter.on_tick(self.now, &mut self.items);
        self.take(out);
    }

    fn stash_send(&mut self, guid: u32, tab: u8) {
        let payload = stash_send::encode_request(stash_send::Request { guid, tab });
        let out = self.adapter.on_engine_stash_send(&payload, &mut self.items, self.now);
        self.take(out);
    }

    fn reply(&mut self, status: SendStatus, guid: u32, tab: u8) {
        let payload = stash_send::encode_reply(status, stash_send::Request { guid, tab });
        let out = self.adapter.on_server_stash_send(&payload, &mut self.items).unwrap();
        self.take(out);
    }

    fn is_idle(&self) -> bool {
        matches!(self.adapter.state(), State::Idle { .. })
    }

    /// The text of the last message, once.
    fn message(&mut self) -> Option<(u16, u32)> {
        self.engine.messages.pop()
    }

    fn nothing_asked(&self) -> bool {
        self.requests.is_empty() && self.sends.is_empty() && self.native.is_empty()
    }
}

const RING: u32 = synthetic_guid(0, 2, 3);

fn ring_page() -> StashView {
    view_of(&[(0, Kind::Ring, 2, 3)])
}

// ---- states ----

#[test]
fn off_leaves_the_engine_alone_and_takes_no_stash_frame() {
    let mut adapter = Adapter::new(false);
    let mut items = Items::default();
    let now = Instant::now();
    adapter.on_engine_ready();
    assert_eq!((adapter.state(), adapter.is_ready()), (State::Off, false));
    for packet in [pressed(0x100, 1), pressed(0x12, 0), picked(5), dropped(5, 0, 0, 5)] {
        assert_eq!(adapter.on_engine_packet(&packet, &mut items, None, now), EngineIntercept::Pass);
    }
    assert_eq!(adapter.on_engine_packet(&picked(RING), &mut items, None, now), EngineIntercept::Taken(StashOutput::default()));
    assert!(adapter.on_server_stash(&[0xE5, 0, 0], &mut items, now).is_err());
}

#[test]
fn ready_comes_with_the_first_whole_snapshot() {
    let mut bench = Bench::before(&[]);
    bench.adapter.on_engine_ready();
    bench.open(0).send(&pressed(0x104, 0));
    assert_eq!(bench.engine, Engine::default());
    let frames = bench.frames(StashView::default(), false);
    for frame in &frames {
        assert_eq!((bench.adapter.is_ready(), bench.adapter.state()), (false, State::Waiting));
        bench.server(frame);
    }
    assert_eq!((bench.adapter.is_ready(), bench.adapter.state()), (true, State::Idle { generation: 1 }));
    assert_eq!(bench.engine, Engine::default(), "the engine asked for nothing yet");
}

#[test]
fn no_request_leaves_before_the_engine_is_in_the_world() {
    let mut bench = Bench::before(&[(7, Kind::Ring, Where::Bag { x: 0, y: 0 })]);
    bench.snapshot(ring_page());
    bench.open(0).send(&pressed(0x101, 7)).send(&pressed(0x101, RING)).send(&pressed(0x105, 5)).send(&picked(RING));
    bench.stash_send(7, 0);
    assert!(bench.nothing_asked() && bench.engine.hand.is_none());
    bench.adapter.on_engine_ready();
    bench.send(&pressed(0x101, 7));
    assert_eq!((bench.last().nonce, bench.last().generation), (1, 1));
}

#[test]
fn a_final_snapshot_closes_everything() {
    let mut bench = Bench::new(ring_page(), &[(7, Kind::Ring, Where::Bag { x: 0, y: 0 })]);
    bench.open(0).send(&picked(RING));
    let frames = bench.frames(ring_page(), true);
    frames.iter().for_each(|frame| bench.server(frame));
    assert_eq!((bench.adapter.state(), bench.adapter.is_ready(), bench.engine.hand), (State::Closed, true, None));
    bench.send(&pressed(0x101, 7)).send(&picked(RING));
    assert!(bench.nothing_asked());
    assert!(bench.adapter.on_server_stash(&frames[0], &mut bench.items, bench.now).is_err());
}

#[test]
fn a_hostile_server_ends_the_game() {
    let fails = |bench: &mut Bench, frame: &[u8]| bench.adapter.on_server_stash(frame, &mut bench.items, bench.now).is_err();
    let fresh = || Bench::new(ring_page(), &[(7, Kind::Ring, Where::Bag { x: 0, y: 0 })]);
    // A checksum, a chunk left out, a chunk twice, a snapshot out of order.
    let mut bench = fresh();
    let mut frames = bench.frames(ring_page(), false);
    *frames.last_mut().unwrap().last_mut().unwrap() ^= 1;
    let (last, rest) = frames.split_last().unwrap();
    rest.iter().for_each(|frame| bench.server(frame));
    assert!(fails(&mut bench, last));
    let mut bench = fresh();
    let frames = bench.frames(ring_page(), false);
    assert!(frames.iter().skip(1).any(|frame| fails(&mut bench, frame)));
    let mut bench = fresh();
    bench.generation += 1;
    let frames = bench.frames(ring_page(), false);
    assert!(frames.iter().any(|frame| fails(&mut bench, frame)));
    // Results: nobody asked, another nonce, twice.
    let result = |nonce, accepted| {
        let action = Action::DepositAll;
        Request { nonce, generation: 1, action }.result(1, accepted).unwrap()
    };
    assert!(fails(&mut fresh(), &result(1, false)));
    let mut bench = fresh();
    bench.open(0).send(&pressed(0x101, 7));
    assert!(fails(&mut bench, &result(2, true)));
    let mut bench = fresh();
    bench.open(0).send(&pressed(0x101, 7));
    bench.server(&result(1, true));
    assert!(fails(&mut bench, &result(1, true)));
    // Not a stash frame, and an image that can't be split up.
    assert!(fails(&mut fresh(), &[0x9C, 1, 2]) && fails(&mut fresh(), &[]));
    let mut bench = fresh();
    let frames = bench.frames(ring_page(), false);
    bench.items.views.clear();
    assert!(frames.iter().any(|frame| fails(&mut bench, frame)));
    assert!(fresh().adapter.on_server_stash_send(&[2, 0, 1], &mut Items::default()).is_err());
}

// ---- tabs and what they show ----

#[test]
fn tabs_show_their_page_and_the_stacks_come_once() {
    let mut view = view_of(&[(0, Kind::Ring, 2, 3), (1, Kind::Armour, 0, 0)]);
    view.pages[0].as_mut().unwrap().gold = 5;
    view.pages[1].as_mut().unwrap().gold = 6;
    view.materials = Ok(vec![stack(Kind::Rune, 3)]);
    let mut bench = Bench::new(view, &[]);
    bench.open(1);
    assert_eq!((bench.engine.tab, bench.engine.gold), (Some((1, 1)), 6));
    assert_eq!(bench.engine.page.keys().copied().collect::<Vec<_>>(), [synthetic_guid(1, 0, 0)]);
    assert_eq!(bench.engine.counts, [(Kind::Rune.number(), 3)].into());
    bench.engine.counts.clear();
    bench.open(0).open(0);
    assert_eq!((bench.engine.gold, bench.engine.counts.len()), (5, 0));
    assert_eq!(bench.engine.page.keys().copied().collect::<Vec<_>>(), [RING]);
    // Another tab keeps the last shared page's gold.
    bench.open_tab(4);
    assert_eq!((bench.engine.tab, bench.engine.gold, bench.engine.page.len()), (Some((4, 0)), 5, 0));
    // A new visit gets its stacks again.
    bench.send(&pressed(0x12, 0)).open(0);
    assert_eq!(bench.engine.counts.len(), 1);
    assert!(bench.nothing_asked());
}

#[test]
fn a_snapshot_nobody_asked_for_shows_only_what_changed() {
    let mut bench = Bench::new(view_of(&[(0, Kind::Ring, 2, 3), (0, Kind::Rune, 0, 0)]), &[]);
    bench.open(0);
    let mut view = view_of(&[(0, Kind::Ring, 2, 3), (0, Kind::Tall, 0, 0)]);
    view.pages[0].as_mut().unwrap().gold = 9;
    view.materials = Ok(vec![stack(Kind::Tall, 1)]);
    let frames = bench.frames(view, false);
    let mut sent = Vec::new();
    for frame in frames {
        sent.extend(bench.adapter.on_server_stash(&frame, &mut bench.items, bench.now).unwrap().to_engine);
    }
    let kinds: Vec<_> = sent.iter().map(|frame| (frame[0], frame[1])).collect();
    assert_eq!(kinds, [(0x9C, 2), (0x9C, 0), (0x2B, 1), (0x2B, 2)]);
    bench.engine.take(&sent);
    bench.snapshot(StashView::default());
    assert!(bench.engine.page.is_empty());
    assert_eq!((bench.engine.gold, bench.engine.counts[&Kind::Tall.number()]), (0, 0));
}

#[test]
fn a_broken_page_is_closed_and_the_others_work() {
    let mut view = ring_page();
    view.pages[1] = Err(PageClosed { gold: Some(77) });
    view.pages[2].as_mut().unwrap().gold = PAGE_GOLD + 1;
    let mut bench = Bench::new(view, &[(7, Kind::Ring, Where::Bag { x: 0, y: 0 }), (8, Kind::Ring, Where::Cursor)]);
    for page in [1, 2] {
        bench.open(page);
        assert_eq!(bench.engine.reason, OTHER_TABLES);
        bench.send(&pressed(0x105, 5));
        assert_eq!(bench.message(), Some((OTHER_TABLES, 0)));
        bench.send(&dropped(8, 0, 0, 5));
        assert_eq!(bench.message(), Some((OTHER_TABLES, 0)));
    }
    bench.items.own.pop();
    bench.send(&pressed(0x101, 7));
    assert_eq!(bench.message(), Some((OTHER_TABLES, 0)));
    assert!(bench.nothing_asked());
    bench.open(0).send(&pressed(0x101, 7));
    assert_eq!((bench.engine.reason, bench.requests.len()), (0, 1));
    // It opens again with a snapshot that can be read.
    bench.refuse();
    bench.open(1);
    bench.snapshot(ring_page());
    assert_eq!(bench.engine.reason, 0);
}

#[test]
fn what_cant_be_shown_is_counted_and_keeps_its_cells() {
    let mut view = view_of(&[(0, Kind::Armour, 0, 0), (0, Kind::Flat, 0, 3), (0, Kind::Ring, 5, 5), (0, Kind::Rune, 5, 5)]);
    view.materials = Ok(vec![
        Material { number: None, ..stack(Kind::Rune, 3) },
        stack(Kind::Tall, 100),
    ]);
    let mut bench = Bench::before(&[(7, Kind::Ring, Where::Bag { x: 0, y: 0 })]);
    bench.items.no_form.push(shared_item(Kind::Armour, 0, 0).raw);
    bench.snapshot(view.clone());
    bench.adapter.on_engine_ready();
    bench.open(0);
    // The armour, the one without a size, and the second at one cell.
    assert_eq!((bench.message(), bench.engine.page.len()), (Some((NOT_SHOWN, 3)), 1));
    bench.snapshot(view);
    assert_eq!(bench.message(), None, "told once");
    bench.send(&pressed(0x101, 7));
    assert_eq!(bench.last().action, moved(slot(Tab::Backpack, 0, 0), slot(Tab::Shared(0), 0, 4)));
    bench.open_tab(2);
    assert_eq!((bench.message(), bench.engine.counts.len()), (Some((NOT_SHOWN, 2)), 0));
}

#[test]
fn closed_materials_take_and_give_nothing() {
    let mut view = ring_page();
    view.materials = Err(MaterialsClosed);
    let mut bench = Bench::new(view, &[(7, Kind::Rune, Where::Bag { x: 0, y: 0 })]);
    bench.open_tab(4);
    assert_eq!(bench.message(), Some((OTHER_TABLES, 0)));
    for packet in [pressed(0x104, 0), pressed(0x102, u32::from(Kind::Rune.number()) | 1 << 16 | 1 << 24)] {
        bench.send(&packet);
        assert_eq!(bench.message(), Some((OTHER_TABLES, 0)));
    }
    assert!(bench.nothing_asked());
}

// ---- the virtual hand ----

#[test]
fn the_virtual_hand_is_the_engines_alone_until_one_move() {
    let mut bench = Bench::new(ring_page(), &[(7, Kind::Armour, Where::Bag { x: 0, y: 0 })]);
    bench.open(0).send(&picked(RING));
    assert_eq!((bench.engine.hand, bench.engine.page.len()), (Some(RING), 0));
    assert!(bench.nothing_asked());
    let from = slot(Tab::Shared(0), 2, 3);
    for (x, y, page, to) in
        [(4, 5, 0, slot(Tab::Backpack, 4, 5)), (9, 9, 4, slot(Tab::Personal, 9, 9)), (3, 3, 5, slot(Tab::Shared(0), 3, 3))]
    {
        bench.send(&dropped(RING, x, y, page));
        assert_eq!(bench.last().action, moved(from, to));
        assert_eq!(bench.engine.hand, Some(RING), "it stays until the server says so");
        bench.refuse();
        assert_eq!((bench.engine.hand, bench.is_idle()), (Some(RING), true));
    }
    assert_eq!((bench.requests.len(), bench.engine.notices), (3, 3));
    assert_eq!(bench.requests.iter().map(|request| request.nonce).collect::<Vec<_>>(), [1, 2, 3]);
    bench.send(&dropped(RING, 3, 3, 5));
    bench.accept(view_of(&[(0, Kind::Ring, 3, 3)]));
    assert_eq!((bench.engine.hand, bench.is_idle()), (None, true));
    assert_eq!(bench.engine.page.keys().copied().collect::<Vec<_>>(), [synthetic_guid(0, 3, 3)]);
}

#[test]
fn a_drop_elsewhere_is_refused_and_the_item_stays_in_hand() {
    let view = view_of(&[(0, Kind::Ring, 2, 3), (0, Kind::Rune, 0, 0)]);
    let mut bench = Bench::new(view, &[(7, Kind::Armour, Where::Bag { x: 0, y: 0 }), (8, Kind::Flat, Where::Bag { x: 9, y: 5 })]);
    bench.open(0).send(&picked(RING));
    let guid = RING.to_le_bytes();
    let (one, two) = ([&[0][..], &guid].concat(), [&[0][..], &guid, &7u32.to_le_bytes()].concat());
    let with = |id: u8, rest: &[u8], length: usize| {
        let mut packet = rest.to_vec();
        packet[0] = id;
        packet.resize(length, 0);
        packet
    };
    // Occupied, off the grid, the cube, page 6, the trade; then ground, body, belt, cube, stack, socket, swap.
    let drops = [(1, 2, 0), (9, 5, 0), (10, 0, 0), (0, 6, 0), (300, 0, 0), (0, 0, 5), (0, 0, 3), (0, 0, 6), (0, 0, 2)];
    let mut packets: Vec<_> = drops.iter().map(|&(x, y, page)| dropped(RING, x, y, page)).collect();
    packets.extend([with(0x17, &one, 5), with(0x1A, &one, 9), with(0x23, &one, 9)]);
    packets.extend([with(0x2A, &two, 9), with(0x21, &two, 9), with(0x28, &two, 9), with(0x1F, &two, 17)]);
    for packet in packets {
        bench.send(&packet);
        assert!(bench.nothing_asked() && bench.engine.hand == Some(RING), "{packet:x?}");
    }
    // Back where it was: no request.
    bench.send(&dropped(RING, 2, 3, 5));
    assert!(bench.nothing_asked());
    assert_eq!((bench.engine.hand, bench.engine.page.len()), (None, 2));
}

#[test]
fn a_full_virtual_hand_picks_nothing_up() {
    let view = view_of(&[(0, Kind::Ring, 2, 3), (0, Kind::Rune, 0, 0)]);
    let mut bench = Bench::new(view, &[(7, Kind::Ring, Where::Bag { x: 0, y: 0 })]);
    bench.open(0).send(&picked(RING));
    let ground = |to_cursor: u8| [&[0x16, 4, 0, 0, 0, 9, 0, 0, 0][..], &[to_cursor, 0, 0, 0]].concat();
    for packet in [picked(7), picked(synthetic_guid(0, 0, 0)), ground(1), vec![0x1C, 4, 0], vec![0x24, 9, 0, 0, 0], vec![0x61, 4, 0]] {
        bench.send(&packet);
    }
    assert!(bench.passes(&ground(0)) && bench.passes(&[0x01, 0, 0, 0, 0]));
    for packet in [pressed(0x101, 7), pressed(0x101, synthetic_guid(0, 0, 0)), pressed(0x103, 0)] {
        bench.send(&packet);
    }
    assert!(bench.nothing_asked() && bench.engine.hand == Some(RING));
    bench.send(&dropped(RING, 2, 3, 5));
    assert!(bench.passes(&picked(7)));
}

#[test]
fn the_virtual_hand_ends_when_its_item_changes_or_its_page_goes() {
    let hold = || {
        let mut bench = Bench::new(ring_page(), &[]);
        bench.open(0).send(&picked(RING));
        bench
    };
    let mut bench = hold();
    bench.snapshot(view_of(&[(0, Kind::Ring, 2, 3), (0, Kind::Rune, 0, 0)]));
    assert_eq!((bench.engine.hand, bench.engine.page.len()), (Some(RING), 1), "another item changed");
    bench.snapshot(view_of(&[(0, Kind::Rune, 2, 3)]));
    assert_eq!((bench.engine.hand, bench.engine.page.len()), (None, 1));
    for packet in [pressed(0x100, 1 | 1 << 8), pressed(0x100, 0), pressed(0x12, 0)] {
        let mut bench = hold();
        bench.send(&packet);
        assert!(bench.engine.hand.is_none() && bench.engine.page.is_empty() && bench.nothing_asked());
    }
    let mut bench = hold();
    let out = bench.adapter.on_stash_closed(&mut bench.items);
    let ends: Vec<_> = out.to_engine.iter().map(|frame| frame[0]).collect();
    assert_eq!(ends, [0x42, 0x0A]);
    // A real item came onto the cursor: that one must stay.
    let mut bench = hold();
    bench.items.own = vec![own_item(9, Kind::Ring, Where::Cursor)];
    let out = bench.adapter.on_native_item_seen(&mut bench.items, bench.now);
    assert_eq!(out.to_engine.iter().map(|frame| (frame[0], frame[1])).collect::<Vec<_>>(), [(0x0A, 4), (0x9C, 0)]);
}

#[test]
fn closing_the_stash_lets_the_operation_finish() {
    let mut bench = Bench::new(ring_page(), &[]);
    bench.open(0).send(&picked(RING)).send(&dropped(RING, 0, 0, 0)).send(&pressed(0x12, 0));
    assert!(matches!(bench.adapter.state(), State::Busy { op: Operation::Request { .. }, .. }));
    bench.accept(StashView::default());
    assert!(bench.is_idle() && bench.engine.hand.is_none());
    bench.open(0);
    assert!(bench.engine.page.is_empty());
}

// ---- the cursor's own item ----

#[test]
fn a_real_item_goes_through_the_bag() {
    let own = [(7, Kind::Armour, Where::Bag { x: 0, y: 0 }), (8, Kind::Tall, Where::Cursor)];
    let mut bench = Bench::new(ring_page(), &own);
    bench.open(0).send(&dropped(8, 6, 7, 5));
    assert_eq!(bench.native, [dropped(8, 0, 3, 0)]);
    bench.send(&dropped(8, 6, 7, 5)).send(&pressed(0x101, 7));
    bench.own(&own);
    assert!(bench.requests.is_empty() && bench.native.len() == 1, "the server has not put it there yet");
    bench.own(&[own[0], (8, Kind::Tall, Where::Bag { x: 0, y: 3 })]);
    assert_eq!(bench.last().action, moved(slot(Tab::Backpack, 0, 3), slot(Tab::Shared(0), 6, 7)));
}

#[test]
fn a_real_item_onto_its_stack() {
    let mut view = ring_page();
    view.materials = Ok(vec![stack(Kind::Rune, 99)]);
    let mut bench = Bench::new(view, &[(8, Kind::Tall, Where::Cursor)]);
    bench.open_tab(2).send(&pressed(0x103, 0));
    bench.own(&[(8, Kind::Tall, Where::Bag { x: 0, y: 0 })]);
    assert_eq!(bench.last().action, Action::Deposit { from: slot(Tab::Backpack, 0, 0) });
    bench.refuse();
    for (kind, text) in [(Kind::Ring, NO_STACK), (Kind::Rune, STACK_FULL)] {
        bench.own(&[(9, kind, Where::Cursor)]);
        bench.send(&pressed(0x103, 0));
        assert_eq!(bench.message(), Some((text, 0)));
    }
    assert_eq!((bench.native.len(), bench.requests.len()), (1, 1));
}

#[test]
fn a_real_item_stays_on_the_cursor_when_it_cant_go() {
    let mut full: Vec<_> = (0..60).map(|i| (100 + u32::from(i), Kind::Ring, Where::Bag { x: i % 10, y: i / 10 })).collect();
    full.push((8, Kind::Tall, Where::Cursor));
    let mut bench = Bench::new(ring_page(), &full);
    bench.open(0).send(&dropped(8, 6, 7, 5));
    assert_eq!(bench.message(), Some((BAG_FULL, 0)));
    // Occupied, off the page; without a size; the cube; an item that is not on the cursor.
    bench.own(&[(8, Kind::Tall, Where::Cursor)]);
    bench.send(&dropped(8, 2, 2, 5)).send(&dropped(8, 0, 9, 5)).send(&dropped(9, 0, 0, 5));
    bench.own(&[(8, Kind::Flat, Where::Cursor)]);
    bench.send(&dropped(8, 0, 0, 5));
    bench.items.own[0].code = *b"box ";
    bench.items.own[0].size = (2, 2);
    bench.send(&dropped(8, 5, 5, 5));
    assert_eq!(bench.message(), Some((CUBE, 0)));
    assert!(bench.nothing_asked() && bench.is_idle());
}

#[test]
fn a_bag_drop_that_fails_or_ends_early_asks_for_nothing() {
    let cursor = [(8, Kind::Tall, Where::Cursor)];
    let start = || {
        let mut bench = Bench::new(ring_page(), &cursor);
        bench.open(0).send(&dropped(8, 6, 7, 5));
        bench
    };
    let mut bench = start();
    bench.wait(2999);
    assert!(!bench.is_idle());
    bench.wait(1);
    assert!(bench.is_idle() && bench.engine.notices == 1);
    let mut bench = start();
    bench.own(&[]);
    assert!(bench.is_idle() && bench.requests.is_empty());
}

#[test]
fn closing_during_the_bag_drop_still_finishes_the_move() {
    for by_engine in [true, false] {
        let mut bench = Bench::new(ring_page(), &[(8, Kind::Tall, Where::Cursor)]);
        bench.open(0).send(&dropped(8, 6, 7, 5));
        if by_engine {
            bench.send(&pressed(0x12, 0));
        } else {
            let out = bench.adapter.on_stash_closed(&mut bench.items);
            bench.take(out);
        }
        assert!(!bench.is_idle() && bench.requests.is_empty());
        bench.own(&[(8, Kind::Tall, Where::Bag { x: 0, y: 0 })]);
        let to = slot(Tab::Shared(0), 6, 7);
        assert_eq!(bench.last().action, moved(slot(Tab::Backpack, 0, 0), to));
    }
}

#[test]
fn nothing_is_sent_to_a_page_or_stacks_that_cant_be_read() {
    let mut view = ring_page();
    view.pages[1] = Err(PageClosed { gold: Some(0) });
    view.materials = Err(MaterialsClosed);
    let mut bench = Bench::new(view, &[(7, Kind::Rune, Where::Bag { x: 0, y: 0 })]);
    for tab in [1, 255] {
        bench.stash_send(7, tab);
        let reply = stash_send::encode_reply(SendStatus::Denied, stash_send::Request { guid: 7, tab });
        assert!(bench.engine.replies.pop().unwrap().ends_with(&reply), "{tab}");
        assert!(bench.is_idle() && bench.nothing_asked(), "{tab}");
    }
    bench.stash_send(7, 2);
    assert_eq!(bench.sends.len(), 1);
}

// ---- quick moves ----

#[test]
fn quick_moves_follow_the_open_tab() {
    let own = [
        (1, Kind::Rune, Where::Bag { x: 0, y: 0 }),
        (2, Kind::Armour, Where::Bag { x: 1, y: 0 }),
        (3, Kind::Ring, Where::Personal { x: 0, y: 0 }),
        (4, Kind::Ring, Where::Other),
        (5, Kind::Flat, Where::Bag { x: 9, y: 0 }),
    ];
    let bag = |x, y| slot(Tab::Backpack, x, y);
    let mut bench = Bench::new(ring_page(), &own);
    let mut asks = |tab: u32, guid: u32| {
        bench.send(&pressed(0x100, tab)).send(&pressed(0x101, guid));
        let action = bench.requests.pop().map(|request| request.action);
        if let Some(action) = action {
            let State::Busy { op: Operation::Request { nonce, .. }, .. } = bench.adapter.state() else { panic!() };
            let result = Request { nonce, generation: 1, action }.result(1, false).unwrap();
            bench.server(&result);
        }
        (action, bench.message().map(|message| message.0))
    };
    for tab in [0, 1, 4] {
        assert_eq!(asks(tab, 1), (Some(Action::Deposit { from: bag(0, 0) }), None));
    }
    assert_eq!(asks(1, 2), (Some(moved(bag(1, 0), slot(Tab::Shared(0), 0, 0))), None));
    assert_eq!(asks(0, 2), (Some(moved(bag(1, 0), slot(Tab::Personal, 0, 1))), None));
    assert_eq!(asks(4, 2), (None, Some(NO_STACK)));
    assert_eq!(asks(1, RING), (Some(moved(slot(Tab::Shared(0), 2, 3), bag(0, 1))), None));
    assert_eq!(asks(0, 3), (Some(moved(slot(Tab::Personal, 0, 0), bag(0, 1))), None));
    assert_eq!((asks(1, 3), asks(1, 4), asks(1, 99)), ((None, None), (None, None), (None, None)));
    assert_eq!((asks(1, 5), asks(0, 5)), ((None, Some(PAGE_FULL)), (None, Some(PAGE_FULL))));
}

#[test]
fn full_places_say_so() {
    let rings: Vec<_> = (0..100).map(|i| (0, Kind::Ring, i % 10, i / 10)).collect();
    let mut bench = Bench::new(view_of(&rings), &[(2, Kind::Ring, Where::Bag { x: 1, y: 0 })]);
    bench.open(0).send(&pressed(0x101, 2));
    assert_eq!(bench.message(), Some((PAGE_FULL, 0)));
    bench.items.own = (0..60).map(|i| own_item(100 + u32::from(i), Kind::Ring, Where::Bag { x: i % 10, y: i / 10 })).collect();
    bench.send(&pressed(0x101, RING));
    assert_eq!(bench.message(), Some((BAG_FULL, 0)));
    assert!(bench.nothing_asked());
}

#[test]
fn an_items_own_message_that_comes_late_doesnt_free_its_cell() {
    let view = view_of(&[(0, Kind::Ring, 2, 3), (0, Kind::Rune, 0, 0)]);
    let mut bench = Bench::new(view, &[]);
    bench.open(0).send(&pressed(0x101, RING));
    bench.accept(view_of(&[(0, Kind::Rune, 0, 0)]));
    bench.send(&pressed(0x101, synthetic_guid(0, 0, 0)));
    assert_eq!(bench.last().action, moved(slot(Tab::Shared(0), 0, 0), slot(Tab::Backpack, 0, 1)));
    // A refused one leaves its cell free.
    bench.own(&[(9, Kind::Ring, Where::Bag { x: 0, y: 0 })]);
    bench.refuse();
    bench.send(&pressed(0x101, synthetic_guid(0, 0, 0)));
    assert_eq!(bench.last().action, moved(slot(Tab::Shared(0), 0, 0), slot(Tab::Backpack, 0, 1)));
}

// ---- stacks ----

fn take(kind: Kind, count: u32, target: u32) -> Vec<u8> {
    pressed(0x102, u32::from(kind.number()) | count << 16 | target << 24)
}

fn runes(count: u8) -> StashView {
    StashView { materials: Ok(vec![stack(Kind::Rune, count)]), ..StashView::default() }
}

#[test]
fn a_stack_is_taken_one_by_one() {
    let mut bench = Bench::new(runes(5), &[]);
    bench.open_tab(4).send(&take(Kind::Rune, 3, 1));
    let from = Slot::material(Kind::Rune.class());
    for (nonce, left) in [(1, 4), (2, 3), (3, 2)] {
        assert_eq!(bench.requests.len(), nonce);
        let Action::Move { from: source, to, count: 1 } = bench.last().action else { panic!() };
        assert_eq!((source, to.tab), (from, Tab::Backpack));
        bench.accept(runes(left));
        assert_eq!(bench.engine.counts[&Kind::Rune.number()], left);
        bench.wait(50);
    }
    assert_eq!((bench.requests.len(), bench.is_idle()), (3, true));
    let cells: std::collections::BTreeSet<_> =
        bench.requests.iter().map(|r| if let Action::Move { to, .. } = r.action { (to.x, to.y) } else { panic!() }).collect();
    assert_eq!(cells.len(), 3, "a cell was used twice");
    // The most is what there is.
    bench.send(&take(Kind::Rune, 255, 1));
    bench.accept(runes(1));
    bench.wait(50);
    bench.accept(StashView::default());
    bench.wait(50);
    assert_eq!((bench.requests.len(), bench.is_idle()), (5, true));
}

#[test]
fn taking_stops_at_the_first_refusal() {
    let mut bench = Bench::new(runes(5), &[]);
    bench.open_tab(4).send(&take(Kind::Rune, 255, 1));
    bench.accept(runes(4));
    bench.wait(50);
    bench.refuse();
    bench.wait(50);
    assert_eq!((bench.requests.len(), bench.engine.notices, bench.is_idle()), (2, 1, true));
}

#[test]
fn a_command_waits_for_the_job_before_it() {
    let mut bench = Bench::new(runes(5), &[(7, Kind::Ring, Where::Bag { x: 9, y: 5 })]);
    bench.open_tab(0).send(&take(Kind::Rune, 3, 1));
    bench.accept(runes(4));
    bench.send(&pressed(0x101, 7));
    assert_eq!(bench.requests.len(), 1);
    // Closing ends it.
    bench.send(&pressed(0x12, 0));
    bench.wait(50);
    assert_eq!(bench.requests.len(), 1);
}

#[test]
fn where_a_taken_item_may_go() {
    let mut bench = Bench::new(runes(5), &[]);
    bench.open_tab(4).send(&take(Kind::Rune, 1, 2));
    assert_eq!(bench.message(), Some((NO_CUBE, 0)));
    bench.send(&take(Kind::Tall, 1, 1));
    assert!(bench.nothing_asked(), "there is none");
    bench.own(&[(7, Kind::Ring, Where::Cursor)]);
    bench.send(&take(Kind::Rune, 1, 0));
    assert!(bench.nothing_asked(), "the pointer holds something");
    // One cell is left: enough for 1x1.
    let mut own: Vec<_> = (0..59).map(|i| (100 + u32::from(i), Kind::Ring, Where::Bag { x: i % 10, y: i / 10 })).collect();
    bench.own(&own);
    bench.send(&take(Kind::Rune, 1, 0));
    assert_eq!(
        bench.last().action,
        Action::Move { from: Slot::material(Kind::Rune.class()), to: slot(Tab::Backpack, 9, 5), count: 1 }
    );
    bench.refuse();
    own.push((200, Kind::Ring, Where::Bag { x: 9, y: 5 }));
    bench.own(&own);
    bench.send(&take(Kind::Rune, 1, 1));
    assert_eq!((bench.message(), bench.requests.len()), (Some((BAG_FULL, 0)), 1));
}

#[test]
fn store_all_counts_what_stays() {
    let bag = |x| Where::Bag { x, y: 0 };
    let own = [(1, Kind::Rune, bag(0)), (2, Kind::Ring, bag(1)), (3, Kind::Tall, bag(2)), (4, Kind::Tall, bag(3)), (5, Kind::Rune, bag(4))];
    let mut bench = Bench::new(runes(98), &own);
    bench.open_tab(0).send(&pressed(0x104, 0));
    assert_eq!(bench.last().action, Action::Deposit { from: slot(Tab::Backpack, 0, 0) });
    bench.accept(runes(99));
    bench.wait(50);
    assert_eq!(bench.last().action, Action::Deposit { from: slot(Tab::Backpack, 2, 0) });
    bench.refuse();
    bench.wait(50);
    assert_eq!(bench.last().action, Action::Deposit { from: slot(Tab::Backpack, 3, 0) });
    let mut view = runes(99);
    view.materials.as_mut().unwrap().push(stack(Kind::Tall, 1));
    bench.accept(view);
    bench.wait(50);
    // One was refused; the second rune's stack is full, so it was not even asked for.
    assert_eq!((bench.message(), bench.requests.len(), bench.is_idle()), (Some((LEFT_OVER, 2)), 3, true));
    let mut bench = Bench::new(runes(1), &[(2, Kind::Ring, bag(1))]);
    bench.open_tab(0).send(&pressed(0x104, 0));
    assert!(bench.nothing_asked() && bench.message().is_none());
    bench.items.own = vec![OwnItem { code: *b"rvl ", ..own_item(1, Kind::Rune, bag(0)) }];
    bench.send(&pressed(0x104, 0));
    assert!(bench.nothing_asked());
}

// ---- gold ----

#[test]
fn gold_is_cut_to_what_fits() {
    let mut view = StashView::default();
    view.pages[1].as_mut().unwrap().gold = PAGE_GOLD - 100;
    view.pages[2].as_mut().unwrap().gold = 70_000;
    let mut bench = Bench::new(view, &[]);
    let mut asks = |page: u32, purse: Option<(u32, u8)>, command: u16, amount: u32| {
        bench.purse = purse.map(|(gold, level)| Purse { gold, level });
        bench.open(page).send(&pressed(command, amount));
        let asked = bench.requests.pop().map(|request| {
            let Action::Gold { tab, amount } = request.action else { panic!() };
            assert_eq!(tab, Tab::Shared(page as u8));
            let result = request.result(1, false).unwrap();
            bench.server(&result);
            amount
        });
        assert_eq!(asked.is_none(), bench.message() == Some((GOLD_FULL, 0)));
        asked
    };
    let purse = Some((50_000, 10));
    assert_eq!(asks(0, purse, 0x105, 20_000), Some(20_000));
    assert_eq!(asks(0, purse, 0x105, u32::MAX), Some(50_000));
    assert_eq!(asks(1, purse, 0x105, 20_000), Some(100));
    assert_eq!(asks(2, purse, 0x106, 90_000), Some(-50_000));
    assert_eq!(asks(2, Some((0, 99)), 0x106, 90_000), Some(-70_000));
    assert_eq!(asks(0, purse, 0x106, 5), None);
    assert_eq!(asks(2, Some((100_000, 10)), 0x106, 5), None);
    assert_eq!(asks(0, Some((0, 10)), 0x105, 5), None);
    // Without the player's own numbers only the page's count.
    assert_eq!((asks(0, None, 0x105, 123_456), asks(1, None, 0x105, 5_000)), (Some(123_456), Some(100)));
    assert_eq!((asks(2, None, 0x106, 60_000), asks(0, None, 0x105, u32::MAX)), (Some(-60_000), Some(PAGE_GOLD as i32)));
}

// ---- time ----

#[test]
fn an_unanswered_request_is_told_once_and_never_repeated() {
    let mut bench = Bench::new(ring_page(), &[(7, Kind::Ring, Where::Bag { x: 0, y: 0 })]);
    bench.open(0).send(&pressed(0x101, 7));
    bench.wait(9_999);
    assert_eq!(bench.engine.notices, 0);
    bench.wait(1);
    bench.wait(60_000);
    bench.send(&pressed(0x101, 7));
    // A snapshot of something else doesn't answer it.
    bench.snapshot(ring_page());
    assert!(matches!(bench.adapter.state(), State::Busy { op: Operation::Request { nonce: 1, accepted: false }, .. }));
    assert_eq!((bench.engine.notices, bench.requests.len()), (1, 1));
    bench.refuse();
    assert!(bench.is_idle());
}

#[test]
fn a_stash_send_is_one_operation_and_never_hangs() {
    let own = [(7, Kind::Ring, Where::Bag { x: 0, y: 0 }), (8, Kind::Ring, Where::Other)];
    let start = || {
        let mut bench = Bench::new(ring_page(), &own);
        bench.open(0);
        bench.stash_send(7, 2);
        assert_eq!(bench.sends, [stash_send::encode_request(stash_send::Request { guid: 7, tab: 2 })]);
        bench
    };
    // `Sent` shows nothing by itself.
    let mut bench = start();
    bench.send(&pressed(0x101, 7));
    let page = bench.engine.page.clone();
    bench.reply(SendStatus::Sent, 7, 2);
    assert_eq!((&bench.engine.page, bench.is_idle(), bench.engine.replies.len()), (&page, false, 1));
    bench.snapshot(ring_page());
    assert!(bench.is_idle() && bench.requests.is_empty());
    // The snapshot may come first.
    let mut bench = start();
    bench.snapshot(ring_page());
    assert!(!bench.is_idle());
    bench.reply(SendStatus::Sent, 7, 2);
    assert!(bench.is_idle());
    // A refusal; an answer to something else before it.
    let mut bench = start();
    bench.reply(SendStatus::PageFull, 9, 2);
    assert!(!bench.is_idle() && bench.engine.replies.is_empty());
    bench.reply(SendStatus::PageFull, 7, 2);
    assert_eq!((bench.is_idle(), bench.engine.replies.len()), (true, 1));
    // No answer at all, and one that comes too late.
    let mut bench = start();
    bench.wait(2_999);
    assert!(!bench.is_idle());
    bench.wait(1);
    assert_eq!((bench.is_idle(), bench.engine.notices), (true, 1));
    bench.reply(SendStatus::Sent, 7, 2);
    assert!(bench.is_idle() && bench.engine.replies.is_empty());
    // `Sent`, and then the server refuses the move: no snapshot.
    let mut bench = start();
    bench.wait(2_900);
    bench.reply(SendStatus::Sent, 7, 2);
    bench.wait(5_000);
    assert!(!bench.is_idle());
    bench.wait(100);
    assert_eq!((bench.is_idle(), bench.engine.notices), (true, 1));
}

#[test]
fn a_stash_send_that_cant_go_is_answered_here() {
    let own = [(7, Kind::Ring, Where::Bag { x: 0, y: 0 }), (8, Kind::Ring, Where::Other)];
    let mut bench = Bench::new(ring_page(), &own);
    bench.open(0);
    let cases = [
        (8, 0, SendStatus::NotInBackpack),
        (9, 0, SendStatus::UnknownItem),
        (RING, 0, SendStatus::UnknownItem),
        (7, 5, SendStatus::BadTab),
    ];
    for (guid, tab, status) in cases {
        bench.stash_send(guid, tab);
        assert_eq!(bench.engine.replies.pop(), Some(stash_send::encode_reply(status, stash_send::Request { guid, tab })));
    }
    assert!(bench.nothing_asked());
    bench.send(&pressed(0x101, 7));
    bench.stash_send(7, 255);
    assert_eq!((bench.sends.len(), bench.engine.replies.len()), (0, 1));
}
