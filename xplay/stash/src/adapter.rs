//! The state machine.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::{BTreeMap, VecDeque};
use std::fmt;
use std::time::{Duration, Instant};

use d2_gs::stash::{Action, Inbox, Request, Slot, Snapshot, Tab, Update};
use d2_mod::net::builtin_wire::stash_send::{self, SendStatus};
use xplay_core::abi::MAX_GAME_FRAME;
use xplay_core::frames::Frames;
use xplay_core::stash::{
    BAG_SIZE, Material, OwnItem, PAGE_SIZE, PageClosed, Purse, Show, StashItem, StashItems, StashOutput, StashPage, StashView,
    Where, is_synthetic, synthetic_guid,
};
use xplay_core::translate::Fault;

use crate::grid::{Area, Grid};
use crate::wire::{self, Answer, Command, Drop, Place, TAB_PERSONAL, TAB_SHARED, Target, Text};

/// A page's most gold.
const PAGE_GOLD: u32 = 2_500_000;
const CARRIED_GOLD_PER_LEVEL: u32 = 10_000;
/// After this long without an answer the player is told. The request may still apply, so it is never sent again.
const STASH_PATIENCE: Duration = Duration::from_secs(10);
/// The server's plugin answers nothing to a request over its rate limit, and the server nothing to a refused drop.
const SHORT_PATIENCE: Duration = Duration::from_secs(3);
/// From a `stash-send` request to its snapshot. The server may refuse the move after it said `Sent`, and then no snapshot comes.
const SENT_PATIENCE: Duration = Duration::from_secs(8);
const CUBE: [u8; 4] = *b"box ";
/// Rejuvenation potions: Store All leaves them in the bag, as offline.
const KEPT_IN_BAG: [[u8; 4]; 2] = [*b"rvs ", *b"rvl "];
/// `stash-send`'s tab for the stacks.
const SEND_TO_STACKS: u8 = 255;

const NO_ANSWER: &str = "The stash does not answer.";
const REFUSED: &str = "The stash refused that. Nothing was moved.";

/// The server broke the protocol: the game must end.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ProtocolError(pub &'static str);

impl fmt::Display for ProtocolError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(self.0)
    }
}

impl std::error::Error for ProtocolError {}

impl From<ProtocolError> for Fault {
    fn from(error: ProtocolError) -> Self {
        Self::protocol(error.0)
    }
}

/// What becomes of a message of the engine.
#[derive(Clone, Debug, PartialEq, Eq)]
#[must_use]
pub enum EngineIntercept {
    /// Not the stash's: it goes on to the translator.
    Pass,
    /// It goes on to the translator, and this has to be handed out too.
    Also(StashOutput),
    /// It must not go on.
    Taken(StashOutput),
}

/// Where an item from the cursor goes once the server has it in the bag.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Then {
    Page { page: u8, x: u8, y: u8 },
    Stack,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Operation {
    /// The cursor's item is on its way to the bag, by the game's own message.
    ToBag { guid: u32, then: Then },
    /// An `0xE6` REQUEST. `accepted`: its RESULT came, its snapshot not yet.
    Request { nonce: u32, accepted: bool },
    /// A `stash-send` request. `sent`: the server answered `Sent`; `snapshot`: one came before that answer.
    Send { guid: u32, tab: u8, sent: bool, snapshot: bool },
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum State {
    /// The game was made without the shared stash.
    Off,
    /// No snapshot yet.
    Waiting,
    Idle {
        generation: u64,
    },
    Busy {
        op: Operation,
        started_at: Instant,
    },
    /// The final snapshot came.
    Closed,
}

/// The virtual hand: an item of a shared page that only the engine has on the cursor.
#[derive(Clone, Debug)]
struct Hand {
    page: u8,
    item: StashItem,
}

impl Hand {
    fn guid(&self) -> u32 {
        synthetic_guid(self.page, self.item.x, self.item.y)
    }
}

/// A command that takes several operations. The next one starts with a tick.
#[derive(Clone, Debug)]
enum Job {
    Take { number: u16, left: u8, taken: bool, all: bool },
    Store { rest: VecDeque<u32>, left_over: u32 },
}

/// Bag cells of an item that the server gave but whose own message has not come.
#[derive(Clone, Copy, Debug)]
struct Reserved {
    nonce: u32,
    area: Area,
    until: Instant,
}

/// The shared stash of one game.
pub struct Adapter {
    state: State,
    inbox: Inbox,
    ready: bool,
    entered: bool,
    /// The player's own unit.
    player: Option<u32>,
    nonce: u32,
    generation: u64,
    view: StashView,
    /// The open tab; `None` while the stash is closed.
    open: Option<Place>,
    last_page: u8,
    /// What the engine has on page 5, by guid.
    shown: BTreeMap<u32, StashItem>,
    not_shown: u32,
    /// The stacks as the engine knows them.
    counts: BTreeMap<u16, u8>,
    told_reason: Text,
    told_gold: u32,
    hand: Option<Hand>,
    job: Option<Job>,
    reserved: Vec<Reserved>,
    told_late: bool,
}

impl fmt::Debug for Adapter {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Adapter").field("state", &self.state).field("open", &self.open).finish_non_exhaustive()
    }
}

impl Adapter {
    pub fn new(enabled: bool) -> Self {
        Self {
            state: if enabled { State::Waiting } else { State::Off },
            inbox: Inbox::realm(),
            ready: false,
            entered: false,
            player: None,
            nonce: 0,
            generation: 0,
            view: StashView::default(),
            open: None,
            last_page: 0,
            shown: BTreeMap::new(),
            not_shown: 0,
            counts: BTreeMap::new(),
            told_reason: Text::None,
            told_gold: 0,
            hand: None,
            job: None,
            reserved: Vec::new(),
            told_late: false,
        }
    }

    pub fn state(&self) -> State {
        self.state
    }

    /// `xp_has_shared_stash()`. It stays true after the final snapshot: the engine still gets answers then.
    pub fn is_ready(&self) -> bool {
        self.ready
    }

    /// The player's own unit, from the server's `0x0B`. Without it a refusal has no sound.
    pub fn on_own_unit(&mut self, guid: u32) {
        self.player = Some(guid);
    }

    /// The engine sent `0x6B`.
    pub fn on_engine_ready(&mut self) {
        self.entered = true;
    }

    /// A whole `0xE5` or `0xE6` frame.
    pub fn on_server_stash(
        &mut self,
        frame: &[u8],
        items: &mut dyn StashItems,
        now: Instant,
    ) -> Result<StashOutput, ProtocolError> {
        if self.state == State::Off {
            return Err(ProtocolError("a shared stash that was not agreed on"));
        }
        let mut out = StashOutput::default();
        match self.inbox.push(frame).map_err(|_| ProtocolError("a broken shared stash stream"))? {
            None | Some(Update::Rewards { .. }) => {}
            Some(Update::Result { nonce, accepted, .. }) => self.result(nonce, accepted, items, now, &mut out)?,
            Some(Update::Snapshot(snapshot)) => self.snapshot(&snapshot, items, now, &mut out)?,
        }
        Ok(out)
    }

    fn result(
        &mut self,
        nonce: u32,
        accepted: bool,
        items: &mut dyn StashItems,
        now: Instant,
        out: &mut StashOutput,
    ) -> Result<(), ProtocolError> {
        match self.state {
            State::Busy { op: Operation::Request { nonce: asked, accepted: false }, started_at } if asked == nonce => {
                if accepted {
                    self.state = State::Busy { op: Operation::Request { nonce, accepted }, started_at };
                } else {
                    self.finish(false, now, out);
                    self.show_hand(items, out);
                }
                Ok(())
            }
            _ => Err(ProtocolError("a stash result that nobody asked for")),
        }
    }

    fn snapshot(
        &mut self,
        snapshot: &Snapshot,
        items: &mut dyn StashItems,
        now: Instant,
        out: &mut StashOutput,
    ) -> Result<(), ProtocolError> {
        let mut view = items.read(&snapshot.stash).map_err(|fault| ProtocolError(fault.what))?;
        for page in &mut view.pages {
            if let Some(gold) = page.as_ref().ok().map(|p| p.gold).filter(|&gold| gold > PAGE_GOLD) {
                *page = Err(PageClosed { gold: Some(gold) });
            }
        }
        self.view = view;
        self.generation = snapshot.generation;
        self.ready = true;
        let done = match &mut self.state {
            State::Busy { op: Operation::Request { accepted, .. }, .. } => *accepted,
            State::Busy { op: Operation::Send { sent, snapshot, .. }, .. } => {
                *snapshot = true;
                *sent
            }
            State::Busy { op: Operation::ToBag { .. }, .. } => false,
            State::Off | State::Waiting | State::Idle { .. } | State::Closed => {
                self.state = State::Idle { generation: snapshot.generation };
                false
            }
        };
        if done {
            self.finish(true, now, out);
        }
        if snapshot.final_save {
            self.state = State::Closed;
            self.job = None;
        }
        let moved = self.hand.as_ref().is_some_and(|hand| !self.lies_there(hand));
        if moved || snapshot.final_save {
            self.drop_hand(items, out);
        }
        self.show_changes(items, out);
        Ok(())
    }

    /// The operation in flight is over; the job it belongs to goes on or ends.
    fn finish(&mut self, done: bool, now: Instant, out: &mut StashOutput) {
        self.state = State::Idle { generation: self.generation };
        let nonce = self.nonce;
        self.reserved.retain(|reserved| done || reserved.nonce != nonce);
        for reserved in self.reserved.iter_mut().filter(|reserved| reserved.nonce == nonce) {
            reserved.until = now + SHORT_PATIENCE;
        }
        match (&mut self.job, done) {
            (Some(Job::Store { left_over, .. }), false) => *left_over += 1,
            (Some(Job::Take { .. }), false) => {
                self.job = None;
                out.to_engine.push(wire::notice(REFUSED));
            }
            (None, false) => out.to_engine.push(wire::notice(REFUSED)),
            (Some(Job::Take { taken, .. }), true) => *taken = true,
            (Some(Job::Store { .. }) | None, true) => {}
        }
        self.end_job(out);
    }

    fn end_job(&mut self, out: &mut StashOutput) {
        match &self.job {
            Some(Job::Take { left: 0, .. }) => self.job = None,
            Some(Job::Store { rest, left_over }) if rest.is_empty() => {
                if *left_over > 0 {
                    out.to_engine.push(Answer::Message(Text::LeftOver, *left_over).encode());
                }
                self.job = None;
            }
            _ => {}
        }
    }

    /// A payload of the server's `stash-send`. `Sent` alone shows nothing: the server says it before it moves the item.
    pub fn on_server_stash_send(
        &mut self,
        payload: &[u8],
        _items: &mut dyn StashItems,
    ) -> Result<StashOutput, ProtocolError> {
        let reply = stash_send::parse_reply(payload).ok_or(ProtocolError("a broken stash-send answer"))?;
        let mut out = StashOutput::default();
        let State::Busy { op: Operation::Send { guid, tab, sent: false, snapshot }, started_at } = self.state else {
            // An answer after the wait for it ended.
            return Ok(out);
        };
        if reply.request != (stash_send::Request { guid, tab }) {
            return Ok(out);
        }
        out.to_engine.extend(wire::send_frame(payload));
        self.state = if reply.status == SendStatus::Sent && !snapshot {
            State::Busy { op: Operation::Send { guid, tab, sent: true, snapshot }, started_at }
        } else {
            State::Idle { generation: self.generation }
        };
        Ok(out)
    }

    /// Every message of the engine for the server comes here before anything else reads it.
    pub fn on_engine_packet(
        &mut self,
        packet: &[u8],
        items: &mut dyn StashItems,
        purse: Option<Purse>,
        now: Instant,
    ) -> EngineIntercept {
        let mut out = StashOutput::default();
        if self.state == State::Off {
            return if wire::names_synthetic(packet) { EngineIntercept::Taken(out) } else { EngineIntercept::Pass };
        }
        if wire::closes_stash(packet) {
            self.close(items, &mut out);
            return EngineIntercept::Also(out);
        }
        self.forget_reserved(items, now);
        if let Some(command) = wire::command(packet) {
            if self.ready {
                self.command(command, items, purse, now, &mut out);
            }
        } else if let Some(drop) = wire::drop_item(packet).filter(|d| is_synthetic(d.guid) || d.page == wire::PAGE_SHARED) {
            if is_synthetic(drop.guid) {
                self.drop_shared(&drop, items, now, &mut out);
            } else {
                self.drop_own(&drop, items, now, &mut out);
            }
        } else if let Some(guid) = wire::pick_item(packet).filter(|&guid| is_synthetic(guid)) {
            self.pick(guid, items, &mut out);
        } else if wire::names_synthetic(packet) {
            self.cannot(&mut out);
            self.show_hand(items, &mut out);
        } else if self.hand.is_some() && wire::fills_cursor(packet) {
            self.cannot(&mut out);
        } else {
            return EngineIntercept::Pass;
        }
        EngineIntercept::Taken(out)
    }

    /// A payload of the engine's `stash-send`. A request that can't go out is answered here, so each gets an answer.
    pub fn on_engine_stash_send(&mut self, payload: &[u8], items: &mut dyn StashItems, now: Instant) -> StashOutput {
        let mut out = StashOutput::default();
        let Some(request) = stash_send::parse_request(payload) else {
            self.cannot(&mut out);
            return out;
        };
        let item = items.own().into_iter().find(|item| item.guid == request.guid && !is_synthetic(item.guid));
        let unreadable = match request.tab {
            SEND_TO_STACKS => self.view.materials.is_err(),
            page => self.view.pages.get(usize::from(page)).is_some_and(Result::is_err),
        };
        let refusal = match item.map(|item| item.at) {
            _ if !self.is_free() => Some(SendStatus::Denied),
            _ if request.tab != SEND_TO_STACKS && usize::from(request.tab) >= self.view.pages.len() => Some(SendStatus::BadTab),
            _ if unreadable => Some(SendStatus::Denied),
            None => Some(SendStatus::UnknownItem),
            Some(Where::Bag { .. }) => None,
            Some(_) => Some(SendStatus::NotInBackpack),
        };
        if let Some(status) = refusal {
            out.to_engine.extend(wire::send_frame(&stash_send::encode_reply(status, request)));
            return out;
        }
        out.sends.push(payload.to_vec());
        self.start(Operation::Send { guid: request.guid, tab: request.tab, sent: false, snapshot: false }, now);
        out
    }

    /// The server said something about the player's items, and the engine has it already.
    pub fn on_native_item_seen(&mut self, items: &mut dyn StashItems, now: Instant) -> StashOutput {
        let mut out = StashOutput::default();
        self.forget_reserved(items, now);
        if self.hand.is_some() && on_cursor(items).is_some() {
            self.drop_hand(items, &mut out);
            self.show_items(items, &mut out);
        }
        let State::Busy { op: Operation::ToBag { guid, then }, .. } = self.state else { return out };
        let from = match own(items, guid).map(|item| item.at) {
            Some(Where::Cursor) => return out,
            Some(Where::Bag { x, y }) => Slot { tab: Tab::Backpack, x, y },
            // It went elsewhere, and there it stays.
            _ => {
                self.state = State::Idle { generation: self.generation };
                return out;
            }
        };
        self.state = State::Idle { generation: self.generation };
        let action = match then {
            Then::Page { page, x, y } => Action::Move { from, to: Slot { tab: Tab::Shared(page), x, y }, count: 0 },
            Then::Stack => Action::Deposit { from },
        };
        self.ask(action, now, &mut out);
        out
    }

    /// Time went by; call it often.
    pub fn on_tick(&mut self, now: Instant, items: &mut dyn StashItems) -> StashOutput {
        let mut out = StashOutput::default();
        self.forget_reserved(items, now);
        if let State::Busy { op, started_at } = self.state {
            let (patience, ends) = match op {
                Operation::ToBag { .. } | Operation::Send { sent: false, .. } => (SHORT_PATIENCE, true),
                Operation::Send { sent: true, .. } => (SENT_PATIENCE, true),
                Operation::Request { .. } => (STASH_PATIENCE, false),
            };
            if now.saturating_duration_since(started_at) >= patience && !self.told_late {
                out.to_engine.push(wire::notice(NO_ANSWER));
                self.told_late = true;
                if ends {
                    self.state = State::Idle { generation: self.generation };
                }
            }
        }
        self.next_of_job(items, now, &mut out);
        out
    }

    /// The stash is closed without the engine's `0x4F` 0x12, which [`Self::on_engine_packet`] sees itself.
    pub fn on_stash_closed(&mut self, items: &mut dyn StashItems) -> StashOutput {
        let mut out = StashOutput::default();
        self.close(items, &mut out);
        out
    }

    fn close(&mut self, items: &mut dyn StashItems, out: &mut StashOutput) {
        self.clear_page(items, out);
        self.open = None;
        self.counts.clear();
        self.job = None;
    }

    fn command(
        &mut self,
        command: Command,
        items: &mut dyn StashItems,
        purse: Option<Purse>,
        now: Instant,
        out: &mut StashOutput,
    ) {
        if let Command::OpenTab(place) = command {
            return self.open_tab(place, items, out);
        }
        if self.open.is_none() || !self.is_free() {
            return self.cannot(out);
        }
        match command {
            Command::MoveItem(guid) if is_synthetic(guid) => self.move_to_bag(guid, items, now, out),
            Command::MoveItem(guid) => self.move_own(guid, items, now, out),
            Command::TakeStack { number, count, target } => self.take_stack(number, count, target, items, now, out),
            Command::PutOnStack => self.put_on_stack(items, now, out),
            Command::StoreAll => self.store_all(items, now, out),
            Command::GoldIn(amount) => self.move_gold(amount, true, purse, now, out),
            Command::GoldOut(amount) => self.move_gold(amount, false, purse, now, out),
            Command::OpenTab(_) | Command::Broken => self.cannot(out),
        }
    }

    // ---- moves ----

    fn move_to_bag(&mut self, guid: u32, items: &mut dyn StashItems, now: Instant, out: &mut StashOutput) {
        let Some(item) = self.shown.get(&guid).filter(|_| self.hand.is_none()) else { return self.cannot(out) };
        let (from, size) = ((item.x, item.y), item.size);
        if on_cursor(items).is_some() {
            return self.cannot(out);
        }
        let (Some(page), Some(at)) = (self.open_page(), self.bag(items).first(size)) else {
            return tell(Text::BagFull, 0, out);
        };
        let from = Slot { tab: Tab::Shared(page), x: from.0, y: from.1 };
        self.ask_into_bag(from, Area { at, size }, 0, now, out);
    }

    fn move_own(&mut self, guid: u32, items: &mut dyn StashItems, now: Instant, out: &mut StashOutput) {
        let Some(item) = own(items, guid).filter(|_| self.hand.is_none() && on_cursor(items).is_none()) else {
            return self.cannot(out);
        };
        let place = self.open.unwrap_or(Place { tab: TAB_PERSONAL, page: 0 });
        let from = match item.at {
            Where::Bag { x, y } => Slot { tab: Tab::Backpack, x, y },
            Where::Personal { x, y } if place.tab == TAB_PERSONAL => {
                let Some(at) = self.bag(items).first(item.size) else { return tell(Text::BagFull, 0, out) };
                let from = Slot { tab: Tab::Personal, x, y };
                return self.ask_into_bag(from, Area { at, size: item.size }, 0, now, out);
            }
            _ => return self.cannot(out),
        };
        if items.stacks(item.code) && self.view.materials.is_ok() {
            if self.is_stack_full(item.class) {
                return tell(Text::StackFull, 0, out);
            }
            self.ask(Action::Deposit { from }, now, out);
            return;
        }
        let (tab, grid) = match place.tab {
            TAB_PERSONAL => (Tab::Personal, personal(items)),
            TAB_SHARED if item.code == CUBE => return tell(Text::Cube, 0, out),
            TAB_SHARED => match self.page_grid(place.page, None) {
                Some(grid) => (Tab::Shared(place.page), grid),
                None => return tell(Text::OtherTables, 0, out),
            },
            _ => return tell(Text::NoStack, 0, out),
        };
        let Some((x, y)) = grid.first(item.size) else { return tell(Text::PageFull, 0, out) };
        self.ask(Action::Move { from, to: Slot { tab, x, y }, count: 0 }, now, out);
    }

    /// `0x19` on a shared item: only the engine is told.
    fn pick(&mut self, guid: u32, items: &mut dyn StashItems, out: &mut StashOutput) {
        let item = self.shown.get(&guid).cloned();
        let (Some(item), Some(page)) = (item, self.open_page()) else { return self.cannot(out) };
        if !self.is_free() || self.hand.is_some() || on_cursor(items).is_some() {
            return self.cannot(out);
        }
        if !show(items, &item, guid, Show::Hand, out) {
            return self.cannot(out);
        }
        self.shown.remove(&guid);
        self.hand = Some(Hand { page, item });
    }

    /// `0x18` with the virtual hand's item.
    fn drop_shared(&mut self, drop: &Drop, items: &mut dyn StashItems, now: Instant, out: &mut StashOutput) {
        let Some(hand) = self.hand.clone().filter(|hand| hand.guid() == drop.guid) else { return self.cannot(out) };
        let from = (hand.item.x, hand.item.y);
        let area = drop.cell().map(|at| Area { at, size: hand.item.size });
        let target = match (drop.page, self.open_page(), area) {
            _ if !self.is_free() => None,
            (wire::PAGE_BAG, _, Some(area)) if self.bag(items).fits(area) => Some((Tab::Backpack, area)),
            (wire::PAGE_PERSONAL, _, Some(area)) if personal(items).fits(area) => Some((Tab::Personal, area)),
            (wire::PAGE_SHARED, Some(page), Some(area)) => {
                let own_place = (page == hand.page).then_some(from);
                self.page_grid(page, own_place).filter(|grid| grid.fits(area)).map(|_| (Tab::Shared(page), area))
            }
            _ => None,
        };
        let from = Slot { tab: Tab::Shared(hand.page), x: from.0, y: from.1 };
        match target {
            None => {
                self.cannot(out);
                self.show_hand(items, out);
            }
            Some((tab, area)) if (Slot { tab, x: area.at.0, y: area.at.1 }) == from => {
                self.drop_hand(items, out);
                self.show_items(items, out);
            }
            Some((Tab::Backpack, area)) => self.ask_into_bag(from, area, 0, now, out),
            Some((tab, area)) => {
                self.ask(Action::Move { from, to: Slot { tab, x: area.at.0, y: area.at.1 }, count: 0 }, now, out);
            }
        }
    }

    /// `0x18` with a real item onto a shared page: the server knows no way from the cursor, so it goes through the bag.
    fn drop_own(&mut self, drop: &Drop, items: &mut dyn StashItems, now: Instant, out: &mut StashOutput) {
        let item = on_cursor(items).filter(|item| item.guid == drop.guid);
        let (Some(item), Some(page), true) = (item, self.open_page(), self.is_free()) else { return self.cannot(out) };
        if item.code == CUBE {
            return tell(Text::Cube, 0, out);
        }
        let Some(grid) = self.page_grid(page, None) else { return tell(Text::OtherTables, 0, out) };
        let area = drop.cell().map(|at| Area { at, size: item.size });
        let Some(Area { at: (x, y), .. }) = area.filter(|&area| grid.fits(area)) else { return self.cannot(out) };
        self.through_bag(&item, Then::Page { page, x, y }, items, now, out);
    }

    fn put_on_stack(&mut self, items: &mut dyn StashItems, now: Instant, out: &mut StashOutput) {
        let Some(item) = on_cursor(items) else {
            self.cannot(out);
            return self.show_hand(items, out);
        };
        let refusal = match &self.view.materials {
            Err(_) => Some(Text::OtherTables),
            Ok(_) if !items.stacks(item.code) => Some(Text::NoStack),
            Ok(_) if self.is_stack_full(item.class) => Some(Text::StackFull),
            Ok(_) => None,
        };
        match refusal {
            Some(text) => tell(text, 0, out),
            None => self.through_bag(&item, Then::Stack, items, now, out),
        }
    }

    fn through_bag(&mut self, item: &OwnItem, then: Then, items: &dyn StashItems, now: Instant, out: &mut StashOutput) {
        let Some((x, y)) = self.bag(items).first(item.size) else { return tell(Text::BagFull, 0, out) };
        let drop = Drop { guid: item.guid, x: x.into(), y: y.into(), page: wire::PAGE_BAG };
        out.native.push(drop.encode());
        self.start(Operation::ToBag { guid: item.guid, then }, now);
    }

    // ---- stacks ----

    fn material(&self, number: u16) -> Option<Material> {
        let stacks = self.view.materials.as_ref().ok()?;
        stacks.iter().copied().find(|stack| stack.number == Some(number) && is_showable(stack))
    }

    fn is_stack_full(&self, number: u16) -> bool {
        self.material(number).is_some_and(|stack| stack.count >= wire::MOST_STACKED)
    }

    fn take_stack(
        &mut self,
        number: u16,
        count: u8,
        target: Target,
        items: &mut dyn StashItems,
        now: Instant,
        out: &mut StashOutput,
    ) {
        if target == Target::Cube {
            return tell(Text::NoCube, 0, out);
        }
        if self.view.materials.is_err() {
            return tell(Text::OtherTables, 0, out);
        }
        let holds = self.hand.is_some() || on_cursor(items).is_some();
        let Some(stack) = self.material(number).filter(|stack| stack.count > 0 && !(target == Target::Pointer && holds)) else {
            return self.cannot(out);
        };
        self.job = Some(Job::Take { number, left: count.min(stack.count), taken: false, all: count == u8::MAX });
        self.next_of_job(items, now, out);
    }

    fn store_all(&mut self, items: &mut dyn StashItems, now: Instant, out: &mut StashOutput) {
        if self.view.materials.is_err() {
            return tell(Text::OtherTables, 0, out);
        }
        let goes = |item: &OwnItem| items.stacks(item.code) && !KEPT_IN_BAG.contains(&item.code);
        let in_bag = items.own().into_iter().filter(|item| matches!(item.at, Where::Bag { .. }) && goes(item));
        self.job = Some(Job::Store { rest: in_bag.map(|item| item.guid).collect(), left_over: 0 });
        self.next_of_job(items, now, out);
    }

    fn next_of_job(&mut self, items: &dyn StashItems, now: Instant, out: &mut StashOutput) {
        if !matches!(self.state, State::Idle { .. }) {
            return;
        }
        match self.job.take() {
            None => {}
            Some(Job::Take { number, left, taken, all }) => {
                let Some(stack) = self.material(number).filter(|stack| left > 0 && stack.count > 0) else { return };
                let Some(area) = self.place_for_stacked(number, items) else {
                    if !(all && taken) {
                        tell(Text::BagFull, 0, out);
                    }
                    return;
                };
                self.job = Some(Job::Take { number, left: left - 1, taken, all });
                self.ask_into_bag(Slot::material(stack.class), area, 1, now, out);
            }
            Some(Job::Store { mut rest, mut left_over }) => {
                let mut next = None;
                while let Some(guid) = rest.pop_front() {
                    let Some(item) = own(items, guid) else { continue };
                    let Where::Bag { x, y } = item.at else { continue };
                    if self.is_stack_full(item.class) {
                        left_over += 1;
                        continue;
                    }
                    next = Some(Slot { tab: Tab::Backpack, x, y });
                    break;
                }
                self.job = Some(Job::Store { rest, left_over });
                match next {
                    Some(from) => self.ask(Action::Deposit { from }, now, out),
                    None => self.end_job(out),
                }
            }
        }
    }

    /// A stack has no size of its own. All that stack are 1x1 or 1x2: a place for 1x2 is right, or what one in the bag tells.
    fn place_for_stacked(&self, number: u16, items: &dyn StashItems) -> Option<Area> {
        let bag = self.bag(items);
        let known = items.own().into_iter().find(|item| item.class == number).map(|item| item.size);
        let sizes = known.map_or([(1, 2), (1, 1)], |size| [size, size]);
        sizes.into_iter().find_map(|size| Some(Area { at: bag.first(size)?, size }))
    }

    // ---- gold ----

    fn move_gold(&mut self, amount: u32, into: bool, purse: Option<Purse>, now: Instant, out: &mut StashOutput) {
        let page = self.gold_page();
        let Some(stored) = self.page(page).map(|page| page.gold) else { return tell(Text::OtherTables, 0, out) };
        let most = if into {
            purse.map_or(u32::MAX, |purse| purse.gold).min(PAGE_GOLD.saturating_sub(stored))
        } else {
            let room = |purse: Purse| (u32::from(purse.level) * CARRIED_GOLD_PER_LEVEL).saturating_sub(purse.gold);
            purse.map_or(u32::MAX, room).min(stored)
        };
        let Some(moved) = i32::try_from(amount.min(most)).ok().filter(|&moved| moved > 0) else {
            return tell(Text::GoldFull, 0, out);
        };
        self.ask(Action::Gold { tab: Tab::Shared(page), amount: if into { moved } else { -moved } }, now, out);
    }

    // ---- requests ----

    /// Whether an operation may start now.
    fn is_free(&self) -> bool {
        self.entered && self.job.is_none() && matches!(self.state, State::Idle { .. })
    }

    fn start(&mut self, op: Operation, now: Instant) {
        self.state = State::Busy { op, started_at: now };
        self.told_late = false;
    }

    /// Only for an [`State::Idle`] adapter.
    fn ask(&mut self, action: Action, now: Instant, out: &mut StashOutput) {
        let nonce = self.nonce.saturating_add(1);
        let frame = Request { nonce, generation: self.generation, action }.encode();
        let Some(frame) = frame.ok().and_then(|frame| frame.try_into().ok()).filter(|_| nonce > self.nonce) else {
            self.job = None;
            return self.cannot(out);
        };
        self.nonce = nonce;
        out.requests.push(frame);
        self.start(Operation::Request { nonce, accepted: false }, now);
    }

    fn ask_into_bag(&mut self, from: Slot, area: Area, count: u32, now: Instant, out: &mut StashOutput) {
        let (x, y) = area.at;
        self.ask(Action::Move { from, to: Slot { tab: Tab::Backpack, x, y }, count }, now, out);
        if let State::Busy { op: Operation::Request { nonce, .. }, .. } = self.state {
            self.reserved.push(Reserved { nonce, area, until: now + SHORT_PATIENCE });
        }
    }

    fn forget_reserved(&mut self, items: &dyn StashItems, now: Instant) {
        if self.reserved.is_empty() {
            return;
        }
        let own = items.own();
        let there = |area: Area| own.iter().any(|item| item.at == Where::Bag { x: area.at.0, y: area.at.1 });
        let asked = match self.state {
            State::Busy { op: Operation::Request { nonce, .. }, .. } => Some(nonce),
            _ => None,
        };
        self.reserved.retain(|reserved| asked == Some(reserved.nonce) || (now < reserved.until && !there(reserved.area)));
    }

    // ---- places ----

    fn bag(&self, items: &dyn StashItems) -> Grid {
        let own = items.own().into_iter().filter_map(|item| match item.at {
            Where::Bag { x, y } => Some(Area { at: (x, y), size: item.size }),
            _ => None,
        });
        Grid::new(BAG_SIZE, own.chain(self.reserved.iter().map(|reserved| reserved.area)))
    }

    fn page(&self, page: u8) -> Option<&StashPage> {
        self.view.pages.get(usize::from(page))?.as_ref().ok()
    }

    /// The cells of a readable page, those of what can't be shown too. `except`: the cell of the item that moves.
    fn page_grid(&self, page: u8, except: Option<(u8, u8)>) -> Option<Grid> {
        let items = self.page(page)?.items.iter().map(|item| Area { at: (item.x, item.y), size: item.size });
        Some(Grid::new(PAGE_SIZE, items.filter(|area| Some(area.at) != except)))
    }

    fn open_page(&self) -> Option<u8> {
        self.open.filter(|place| place.tab == TAB_SHARED).map(|place| place.page)
    }

    fn gold_page(&self) -> u8 {
        self.open_page().unwrap_or(self.last_page)
    }

    fn lies_there(&self, hand: &Hand) -> bool {
        self.page(hand.page).is_some_and(|page| page.items.contains(&hand.item))
    }

    // ---- what the engine shows ----

    fn open_tab(&mut self, place: Place, items: &mut dyn StashItems, out: &mut StashOutput) {
        if self.open != Some(place) {
            self.clear_page(items, out);
            self.open = Some(place);
            if place.tab == TAB_SHARED {
                self.last_page = place.page;
            }
            self.show_items(items, out);
            self.show_stacks(out);
            if place.tab > TAB_SHARED {
                self.tell_hidden_stacks(out);
            }
        }
        self.tell_state(out);
    }

    fn show_changes(&mut self, items: &mut dyn StashItems, out: &mut StashOutput) {
        if self.open.is_none() {
            return;
        }
        self.show_items(items, out);
        self.show_stacks(out);
        if self.reason() != self.told_reason {
            self.tell_state(out);
        } else if self.gold() != self.told_gold {
            self.told_gold = self.gold();
            out.to_engine.push(Answer::Gold(self.told_gold).encode());
        }
    }

    /// Makes page 5 what the open shared page has, without the virtual hand's item.
    fn show_items(&mut self, items: &mut dyn StashItems, out: &mut StashOutput) {
        let mut wanted = BTreeMap::new();
        let mut not_shown = 0;
        let limits = Grid::new(PAGE_SIZE, []);
        let hand = self.hand.as_ref().map(Hand::guid);
        if let Some(page) = self.open_page() {
            for item in self.page(page).map_or(&[][..], |page| &page.items) {
                let guid = synthetic_guid(page, item.x, item.y);
                if Some(guid) == hand {
                    continue;
                }
                if wanted.contains_key(&guid) || !limits.holds(Area { at: (item.x, item.y), size: item.size }) {
                    not_shown += 1;
                } else {
                    wanted.insert(guid, item.clone());
                }
            }
        }
        let stale = self.shown.iter().filter(|(guid, item)| wanted.get(guid) != Some(item));
        let gone: Vec<u32> = stale.map(|(&guid, _)| guid).collect();
        let mut changed = !gone.is_empty();
        for guid in gone {
            if let Some(item) = self.shown.remove(&guid) {
                show(items, &item, guid, Show::Remove, out);
            }
        }
        for (guid, item) in wanted {
            if self.shown.contains_key(&guid) {
                continue;
            }
            if show(items, &item, guid, Show::Page, out) {
                self.shown.insert(guid, item);
                changed = true;
            } else {
                not_shown += 1;
            }
        }
        if changed {
            // The engine may put its pointer down with an item that comes to or goes from a page.
            self.show_hand(items, out);
        }
        if not_shown > self.not_shown {
            tell(Text::NotShown, not_shown, out);
        }
        self.not_shown = not_shown;
    }

    /// Takes the virtual hand and page 5 away.
    fn clear_page(&mut self, items: &mut dyn StashItems, out: &mut StashOutput) {
        self.drop_hand(items, out);
        for (guid, item) in std::mem::take(&mut self.shown) {
            show(items, &item, guid, Show::Remove, out);
        }
        self.not_shown = 0;
    }

    fn show_hand(&self, items: &mut dyn StashItems, out: &mut StashOutput) {
        if let Some(hand) = &self.hand {
            show(items, &hand.item, hand.guid(), Show::Hand, out);
        }
    }

    /// Ends the virtual hand. A real item that came onto the cursor meanwhile stays there.
    fn drop_hand(&mut self, items: &dyn StashItems, out: &mut StashOutput) {
        let Some(hand) = self.hand.take() else { return };
        if let Some(player) = self.player.filter(|_| on_cursor(items).is_none()) {
            out.to_engine.push(wire::empty_hand(player));
        }
        out.to_engine.push(wire::remove_item(hand.guid()));
    }

    fn show_stacks(&mut self, out: &mut StashOutput) {
        let stacks = self.view.materials.as_deref().unwrap_or_default().iter().filter(|stack| is_showable(stack));
        let new: BTreeMap<u16, u8> = stacks.filter_map(|stack| Some((stack.number?, stack.count))).collect();
        for number in self.counts.keys().filter(|number| !new.contains_key(number)) {
            out.to_engine.push(Answer::Stack { number: *number, count: 0 }.encode());
        }
        for (&number, &count) in new.iter().filter(|(number, count)| self.counts.get(number) != Some(count)) {
            out.to_engine.push(Answer::Stack { number, count }.encode());
        }
        self.counts = new;
    }

    fn tell_hidden_stacks(&self, out: &mut StashOutput) {
        match &self.view.materials {
            Err(_) => tell(Text::OtherTables, 0, out),
            Ok(stacks) => {
                let hidden = stacks.iter().filter(|stack| !is_showable(stack)).count();
                if hidden > 0 {
                    tell(Text::NotShown, u32::try_from(hidden).unwrap_or(u32::MAX), out);
                }
            }
        }
    }

    fn reason(&self) -> Text {
        match self.open_page() {
            Some(page) if self.page(page).is_none() => Text::OtherTables,
            _ => Text::None,
        }
    }

    fn gold(&self) -> u32 {
        let gold = match self.view.pages.get(usize::from(self.gold_page())) {
            Some(Ok(page)) => page.gold,
            Some(Err(closed)) => closed.gold.unwrap_or(0),
            None => 0,
        };
        gold.min(PAGE_GOLD)
    }

    fn tell_state(&mut self, out: &mut StashOutput) {
        if let Some(place) = self.open {
            (self.told_reason, self.told_gold) = (self.reason(), self.gold());
            out.to_engine.push(Answer::State { place, reason: self.told_reason, gold: self.told_gold }.encode());
        }
    }

    fn cannot(&self, out: &mut StashOutput) {
        out.to_engine.extend(self.player.map(wire::cannot));
    }
}

fn tell(text: Text, value: u32, out: &mut StashOutput) {
    out.to_engine.push(Answer::Message(text, value).encode());
}

fn is_showable(stack: &Material) -> bool {
    stack.number.is_some() && stack.count <= wire::MOST_STACKED
}

fn own(items: &dyn StashItems, guid: u32) -> Option<OwnItem> {
    items.own().into_iter().find(|item| item.guid == guid)
}

fn on_cursor(items: &dyn StashItems) -> Option<OwnItem> {
    items.own().into_iter().find(|item| item.at == Where::Cursor)
}

fn personal(items: &dyn StashItems) -> Grid {
    let own = items.own().into_iter().filter_map(|item| match item.at {
        Where::Personal { x, y } => Some(Area { at: (x, y), size: item.size }),
        _ => None,
    });
    Grid::new(PAGE_SIZE, own)
}

/// Nothing goes out when the item has no 1.14d form.
fn show(items: &mut dyn StashItems, item: &StashItem, guid: u32, how: Show, out: &mut StashOutput) -> bool {
    let mut frames = Frames::new(MAX_GAME_FRAME);
    let shown = items.show(item, guid, how, &mut frames);
    if shown {
        out.to_engine.extend(frames.iter().map(<[u8]>::to_vec));
    }
    shown
}
