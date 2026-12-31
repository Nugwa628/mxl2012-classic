//! Items as `StashItems` gives them, the engine as far as the stash goes, and a server that owns everything.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(dead_code)]

use std::collections::{BTreeMap, VecDeque};

use d2_gs::stash::{Action, Request, Slot, Snapshot, Tab};
use d2_mod::net::builtin_wire::stash_send::{self, SendStatus};
use d2_save::stash::Stash;
use xplay_core::frames::Frames;
use xplay_core::stash::*;
use xplay_core::translate::Fault;

pub const PAGE_GOLD: u32 = 2_500_000;
pub const PLAYER: u32 = 77;

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Kind {
    Rune,
    Tall,
    Armour,
    Ring,
    /// A row whose size is 0x0.
    Flat,
}

impl Kind {
    pub const ALL: [Self; 5] = [Self::Rune, Self::Tall, Self::Armour, Self::Ring, Self::Flat];

    pub fn number(self) -> u16 {
        self as u16 + 10
    }

    pub fn size(self) -> (u8, u8) {
        [(1, 1), (1, 2), (2, 3), (1, 1), (0, 0)][self as usize]
    }

    pub fn code(self) -> [u8; 4] {
        [*b"r01 ", *b"k02 ", *b"arm ", *b"rin ", *b"cm1 "][self as usize]
    }

    pub fn stacks(self) -> bool {
        matches!(self, Self::Rune | Self::Tall)
    }

    /// The server's own class.
    pub fn class(self) -> u16 {
        self.number() + 1000
    }

    fn of_class(class: u16) -> Option<Self> {
        Self::ALL.into_iter().find(|kind| kind.class() == class)
    }
}

pub fn own_item(guid: u32, kind: Kind, at: Where) -> OwnItem {
    OwnItem { guid, class: kind.number(), code: kind.code(), size: kind.size(), at }
}

pub fn shared_item(kind: Kind, x: u8, y: u8) -> StashItem {
    StashItem { x, y, size: kind.size(), raw: vec![kind as u8, x, y] }
}

/// A stash image that says only which view it stands for.
pub fn image(view: usize) -> Vec<u8> {
    let mut bytes = Stash::empty_bytes();
    bytes[12..16].copy_from_slice(&(view as u32).to_le_bytes());
    bytes
}

#[derive(Default)]
pub struct Items {
    pub own: Vec<OwnItem>,
    pub views: Vec<StashView>,
    /// `raw` of items without a 1.14d form.
    pub no_form: Vec<Vec<u8>>,
}

impl StashItems for Items {
    fn own(&self) -> Vec<OwnItem> {
        self.own.clone()
    }

    fn read(&self, stash: &[u8]) -> Result<StashView, Fault> {
        let index = u32::from_le_bytes(stash[12..16].try_into().unwrap());
        self.views.get(index as usize).cloned().ok_or(Fault::protocol("an unknown image"))
    }

    fn show(&mut self, item: &StashItem, guid: u32, how: Show, out: &mut Frames) -> bool {
        // Whatever stands in the list before a refusal must not get out.
        out.push(&[&[0x9C, how as u8][..], &guid.to_le_bytes(), &item.raw].concat()).unwrap();
        !self.no_form.contains(&item.raw)
    }

    fn stacks(&self, code: [u8; 4]) -> bool {
        Kind::ALL.into_iter().any(|kind| kind.stacks() && kind.code() == code)
    }
}

/// What the player sees.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Engine {
    pub page: BTreeMap<u32, Vec<u8>>,
    pub hand: Option<u32>,
    pub tab: Option<(u8, u8)>,
    pub reason: u16,
    pub gold: u32,
    pub counts: BTreeMap<u16, u8>,
    pub messages: Vec<(u16, u32)>,
    pub notices: usize,
    pub replies: Vec<Vec<u8>>,
}

impl Engine {
    pub fn take(&mut self, frames: &[Vec<u8>]) {
        for frame in frames {
            let guid = || u32::from_le_bytes(frame[2..6].try_into().unwrap());
            match frame[0] {
                0x9C => {
                    assert!(is_synthetic(guid()));
                    match frame[1] {
                        0 => assert!(self.hand != Some(guid()) && self.page.insert(guid(), frame[6..].to_vec()).is_none()),
                        1 => {
                            assert!(self.hand.is_none_or(|hand| hand == guid()));
                            self.page.remove(&guid());
                            self.hand = Some(guid());
                        }
                        _ => assert!(self.page.remove(&guid()).is_some(), "removed twice"),
                    }
                }
                0x42 => {
                    assert_eq!((guid(), self.hand.is_some()), (PLAYER, true));
                    self.hand = None;
                }
                0x0A => {
                    assert!(is_synthetic(guid()));
                    self.hand = self.hand.filter(|&hand| hand != guid());
                    self.page.remove(&guid());
                }
                0x2B => self.answer(frame),
                0x26 => self.notices += 1,
                0x2C => assert_eq!(guid(), PLAYER),
                0xEC => {
                    assert_eq!((frame[1], usize::from(frame[3])), (11, frame.len() - 5));
                    self.replies.push(frame[5..].to_vec());
                }
                other => panic!("an unexpected {other:#x}"),
            }
        }
    }

    fn answer(&mut self, frame: &[u8]) {
        assert_eq!(frame.len(), 16);
        let value = u32::from_le_bytes(frame[10..14].try_into().unwrap());
        let text = u16::from_le_bytes([frame[8], frame[9]]);
        match frame[1] {
            0 => (self.tab, self.reason, self.gold) = (Some((frame[2], frame[3])), text, value),
            1 => {
                assert!(frame[4] <= 99);
                self.counts.insert(u16::from_le_bytes([frame[6], frame[7]]), frame[4]);
            }
            2 => self.gold = value,
            3 => self.messages.push((text, value)),
            _ => panic!("an unknown answer"),
        }
        assert!(self.gold <= PAGE_GOLD);
    }
}

pub fn pressed(number: u16, bits: u32) -> Vec<u8> {
    let halves = [number, (bits >> 16) as u16, bits as u16];
    std::iter::once(0x4F).chain(halves.into_iter().flat_map(u16::to_le_bytes)).collect()
}

pub fn dropped(guid: u32, x: u32, y: u32, page: u32) -> Vec<u8> {
    std::iter::once(0x18).chain([guid, x, y, page].into_iter().flat_map(u32::to_le_bytes)).collect()
}

pub fn picked(guid: u32) -> Vec<u8> {
    std::iter::once(0x19).chain(guid.to_le_bytes()).collect()
}

/// Everything that exists.
#[derive(Clone, Debug, Default)]
pub struct Goods {
    pub own: Vec<(Kind, OwnItem)>,
    pub pages: [Vec<(Kind, u8, u8)>; 5],
    pub stacks: BTreeMap<Kind, u8>,
    pub page_gold: [u32; 5],
    pub gold: u32,
    pub level: u8,
    pub last_guid: u32,
}

impl Goods {
    pub fn total(&self) -> (BTreeMap<Kind, usize>, u64) {
        let mut items: BTreeMap<Kind, usize> = self.stacks.iter().map(|(&kind, &count)| (kind, count.into())).collect();
        self.own.iter().map(|item| item.0).chain(self.pages.iter().flatten().map(|item| item.0)).for_each(|kind| {
            *items.entry(kind).or_default() += 1;
        });
        items.retain(|_, count| *count > 0);
        (items, u64::from(self.gold) + self.page_gold.iter().map(|&gold| u64::from(gold)).sum::<u64>())
    }

    pub fn view(&self) -> StashView {
        let page = |i: usize| StashPage {
            gold: self.page_gold[i],
            items: self.pages[i].iter().map(|&(kind, x, y)| shared_item(kind, x, y)).collect(),
        };
        let stack =
            |(&kind, &count): (&Kind, &u8)| Material { class: kind.class(), number: Some(kind.number()), count };
        StashView { pages: std::array::from_fn(|i| Ok(page(i))), materials: Ok(self.stacks.iter().map(stack).collect()) }
    }

    pub fn own_items(&self) -> Vec<OwnItem> {
        self.own.iter().map(|item| item.1).collect()
    }

    pub fn give(&mut self, kind: Kind, at: Where) -> u32 {
        self.last_guid += 1;
        self.own.push((kind, own_item(self.last_guid, kind, at)));
        self.last_guid
    }

    fn areas(&self, tab: Tab) -> Vec<(u8, u8, (u8, u8))> {
        let own = |bag: bool| {
            let at = move |item: &OwnItem| match item.at {
                Where::Bag { x, y } if bag => Some((x, y, item.size)),
                Where::Personal { x, y } if !bag => Some((x, y, item.size)),
                _ => None,
            };
            self.own.iter().filter_map(|item| at(&item.1)).collect()
        };
        match tab {
            Tab::Backpack => own(true),
            Tab::Personal => own(false),
            Tab::Shared(page) => self.pages[usize::from(page)].iter().map(|&(kind, x, y)| (x, y, kind.size())).collect(),
            Tab::Materials => Vec::new(),
        }
    }

    pub fn fits(&self, tab: Tab, x: u8, y: u8, size: (u8, u8)) -> bool {
        let (columns, rows) = if tab == Tab::Backpack { BAG_SIZE } else { PAGE_SIZE };
        let cells = |x: u8, y: u8, size: (u8, u8)| (0..size.0).flat_map(move |i| (0..size.1).map(move |j| (x + i, y + j)));
        let taken: Vec<_> = self.areas(tab).into_iter().flat_map(|(x, y, size)| cells(x, y, (size.0.max(1), size.1.max(1)))).collect();
        size.0 > 0 && size.1 > 0 && x + size.0 <= columns && y + size.1 <= rows && !cells(x, y, size).any(|cell| taken.contains(&cell))
    }

    fn place(&mut self, kind: Kind, to: Slot) -> Option<()> {
        if !self.fits(to.tab, to.x, to.y, kind.size()) {
            return None;
        }
        let (x, y) = (to.x, to.y);
        match to.tab {
            Tab::Backpack => drop(self.give(kind, Where::Bag { x, y })),
            Tab::Personal => drop(self.give(kind, Where::Personal { x, y })),
            Tab::Shared(page) => self.pages[usize::from(page)].push((kind, x, y)),
            Tab::Materials => return None,
        }
        Some(())
    }

    fn stack(&mut self, kind: Kind) -> Option<()> {
        let count = self.stacks.entry(kind).or_default();
        if !kind.stacks() || *count >= 99 {
            return None;
        }
        *count += 1;
        Some(())
    }

    fn remove(&mut self, from: Slot) -> Option<Kind> {
        let at = match from.tab {
            Tab::Backpack => Where::Bag { x: from.x, y: from.y },
            Tab::Personal => Where::Personal { x: from.x, y: from.y },
            Tab::Shared(page) => {
                let page = &mut self.pages[usize::from(page)];
                let index = page.iter().position(|&(_, x, y)| (x, y) == (from.x, from.y))?;
                return Some(page.remove(index).0);
            }
            Tab::Materials => {
                let kind = Kind::of_class(from.material_class()?)?;
                let count = self.stacks.get_mut(&kind).filter(|count| **count > 0)?;
                *count -= 1;
                if *count == 0 {
                    self.stacks.remove(&kind);
                }
                return Some(kind);
            }
        };
        let index = self.own.iter().position(|item| item.1.at == at)?;
        Some(self.own.remove(index).0)
    }

    /// The goods after the action, if the server allows it.
    pub fn after(&self, action: Action) -> Option<Self> {
        let mut new = self.clone();
        match action {
            Action::Move { from, to, count } => {
                assert_eq!(count, u32::from(from.tab == Tab::Materials));
                let kind = new.remove(from)?;
                new.place(kind, to)?;
            }
            Action::Deposit { from } => {
                let kind = new.remove(from)?;
                new.stack(kind)?;
            }
            Action::Gold { tab: Tab::Shared(page), amount } => {
                let stored = &mut new.page_gold[usize::from(page)];
                *stored = stored.checked_add_signed(amount).filter(|&gold| gold <= PAGE_GOLD)?;
                new.gold = new.gold.checked_add_signed(-amount).filter(|&gold| gold <= u32::from(self.level) * 10_000)?;
            }
            other => panic!("the adapter never asks for {other:?}"),
        }
        Some(new)
    }
}

pub enum Event {
    Stash(Vec<u8>),
    Reply(Vec<u8>),
    /// The player's items as the server's own messages tell them.
    Own(Vec<OwnItem>),
}

pub enum Asked {
    Request([u8; 29]),
    Send(Vec<u8>),
    Native(Vec<u8>),
}

/// The server: it alone changes the goods, one request at a time.
pub struct Server {
    pub goods: Goods,
    pub generation: u64,
    last_nonce: u32,
    pub views: Vec<StashView>,
    pub events: VecDeque<Event>,
}

impl Server {
    pub fn new(goods: Goods) -> Self {
        let mut server = Self { goods, generation: 0, last_nonce: 0, views: Vec::new(), events: VecDeque::new() };
        server.events.push_back(Event::Own(server.goods.own_items()));
        server.checkpoint(false);
        server
    }

    pub fn checkpoint(&mut self, final_save: bool) {
        self.generation += 1;
        self.views.push(self.goods.view());
        let stash = image(self.views.len() - 1);
        let snapshot = Snapshot { generation: self.generation, final_save, character: Vec::new(), stash };
        self.events.extend(snapshot.frames().unwrap().into_iter().map(Event::Stash));
    }

    pub fn handle(&mut self, asked: &Asked, refuse: bool, reply_last: bool) {
        match asked {
            Asked::Request(frame) => {
                let request = Request::decode(frame).unwrap();
                assert_eq!(request.nonce, self.last_nonce + 1);
                self.last_nonce = request.nonce;
                let fresh = request.generation == self.generation && !refuse;
                let new = self.goods.after(request.action).filter(|_| fresh);
                self.events.push_back(Event::Stash(request.result(self.generation, new.is_some()).unwrap()));
                if let Some(new) = new {
                    self.goods = new;
                    self.checkpoint(false);
                    self.events.push_back(Event::Own(self.goods.own_items()));
                }
            }
            Asked::Send(payload) => self.send(stash_send::parse_request(payload).unwrap(), refuse, reply_last),
            Asked::Native(packet) => self.native(packet),
        }
    }

    fn send(&mut self, request: stash_send::Request, refuse: bool, reply_last: bool) {
        let item = self.goods.own.iter().find(|item| item.1.guid == request.guid).copied();
        let Some((kind, OwnItem { at: Where::Bag { x, y }, .. })) = item.filter(|_| !refuse) else {
            self.events.push_back(Event::Reply(stash_send::encode_reply(SendStatus::Denied, request)));
            return;
        };
        let from = Slot { tab: Tab::Backpack, x, y };
        let action = if request.tab == 255 {
            Some(Action::Deposit { from })
        } else {
            let tab = Tab::Shared(request.tab);
            let cells = (0..10).flat_map(|x| (0..10).map(move |y| (x, y)));
            let free = cells.into_iter().find(|&(x, y)| self.goods.fits(tab, x, y, kind.size()));
            free.map(|(x, y)| Action::Move { from, to: Slot { tab, x, y }, count: 0 })
        };
        let sent = Event::Reply(stash_send::encode_reply(SendStatus::Sent, request));
        match action.and_then(|action| self.goods.after(action)) {
            Some(new) => {
                self.goods = new;
                if reply_last {
                    self.checkpoint(false);
                    self.events.push_back(sent);
                } else {
                    self.events.push_back(sent);
                    self.checkpoint(false);
                }
                self.events.push_back(Event::Own(self.goods.own_items()));
            }
            // The server says `Sent` before it moves the item, and then may still refuse.
            None => self.events.push_back(sent),
        }
    }

    fn native(&mut self, packet: &[u8]) {
        let words: Vec<u32> = packet[1..].as_chunks().0.iter().map(|&word| u32::from_le_bytes(word)).collect();
        assert!(!words.iter().any(|&word| is_synthetic(word)), "the server got a synthetic guid: {packet:x?}");
        let on_cursor = self.goods.own.iter().position(|item| item.1.at == Where::Cursor);
        let Some(index) = self.goods.own.iter().position(|item| item.1.guid == words[0]) else { return };
        match (packet[0], on_cursor) {
            (0x19, None) => self.goods.own[index].1.at = Where::Cursor,
            (0x18, Some(hand)) if hand == index && matches!(words[3], 0 | 4) => {
                let (x, y) = (words[1] as u8, words[2] as u8);
                let tab = if words[3] == 0 { Tab::Backpack } else { Tab::Personal };
                if !self.goods.fits(tab, x, y, self.goods.own[index].0.size()) {
                    return;
                }
                self.goods.own[index].1.at = if words[3] == 0 { Where::Bag { x, y } } else { Where::Personal { x, y } };
            }
            _ => return,
        }
        self.events.push_back(Event::Own(self.goods.own_items()));
    }
}
