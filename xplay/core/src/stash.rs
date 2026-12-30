//! The realm shared stash between `items` ([`StashItems`]), the adapter in `stash` ([`StashOutput`]), `world` and ffi.
// SPDX-License-Identifier: AGPL-3.0-or-later

use crate::frames::Frames;
use crate::translate::Fault;

/// Shared pages, numbered from 0.
pub const SHARED_PAGES: usize = 5;
/// Cells across and down a shared or personal page.
pub const PAGE_SIZE: (u8, u8) = (10, 10);
/// Cells across and down the bag.
pub const BAG_SIZE: (u8, u8) = (10, 6);
/// From here on a guid names a shared stash item. It exists only between the library and the engine.
pub const SYNTHETIC_GUIDS: u32 = 0xFF00_0000;

/// The guid of the item whose upper left cell is `x`, `y` on a shared page; the server's own formula for mods.
pub const fn synthetic_guid(page: u8, x: u8, y: u8) -> u32 {
    SYNTHETIC_GUIDS | (page as u32) << 16 | (y as u32) << 8 | x as u32
}

pub const fn is_synthetic(guid: u32) -> bool {
    guid >= SYNTHETIC_GUIDS
}

/// Where one of the player's own items lies.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Where {
    Cursor,
    Bag { x: u8, y: u8 },
    Personal { x: u8, y: u8 },
    /// Worn, in the belt, the cube, page 6 and so on.
    Other,
}

/// One of the player's own items, as the last item message about it said.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct OwnItem {
    pub guid: u32,
    /// The 1.14d item number.
    pub class: u16,
    /// The 1.14d item code, space filled.
    pub code: [u8; 4],
    /// Width and height in cells.
    pub size: (u8, u8),
    pub at: Where,
}

/// An item of a shared page. Its page is its index in [`StashView::pages`].
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct StashItem {
    pub x: u8,
    pub y: u8,
    pub size: (u8, u8),
    /// The server's record with its socket fillers, for [`StashItems::show`] and for comparing two snapshots.
    pub raw: Vec<u8>,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct StashPage {
    pub gold: u32,
    pub items: Vec<StashItem>,
}

/// A page that can't be read: it is shown as made with other tables and takes no edit.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct PageClosed {
    /// The page's gold, if that much could be read.
    pub gold: Option<u32>,
}

/// One stack of the materials section.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Material {
    /// The server's item class, as `Move` from the materials tab names it.
    pub class: u16,
    /// The number in the engine's item table, as `kStack` and `kCmdTakeStack` name it. `None`: no stack tab lists it.
    pub number: Option<u16>,
    pub count: u8,
}

/// The materials section can't be read.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct MaterialsClosed;

/// One snapshot's stash image.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct StashView {
    pub pages: [Result<StashPage, PageClosed>; SHARED_PAGES],
    pub materials: Result<Vec<Material>, MaterialsClosed>,
}

impl Default for StashView {
    fn default() -> Self {
        Self { pages: std::array::from_fn(|_| Ok(StashPage::default())), materials: Ok(Vec::new()) }
    }
}

/// How the engine is to see a shared item.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Show {
    /// On store page 5, at the item's own cell.
    Page,
    /// On the cursor.
    Hand,
    /// Gone again.
    Remove,
}

/// What the adapter needs to know about items. `items` implements it.
pub trait StashItems: Send {
    /// Every own item that is known.
    fn own(&self) -> Vec<OwnItem>;
    /// Parses the stash image of a snapshot. What one page or the materials can't show closes only that part.
    fn read(&self, stash: &[u8]) -> Result<StashView, Fault>;
    /// Appends the 1.14d frames that show `item` under `guid`. False: it has no 1.14d form, not even a stand-in.
    fn show(&mut self, item: &StashItem, guid: u32, how: Show, out: &mut Frames) -> bool;
    /// Whether an item with this 1.14d code goes onto a stack.
    fn stacks(&self, code: [u8; 4]) -> bool;
}

/// A game without stash items: nothing is owned, and every part of a snapshot is empty.
#[derive(Clone, Copy, Debug, Default)]
pub struct NoStash;

impl StashItems for NoStash {
    fn own(&self) -> Vec<OwnItem> {
        Vec::new()
    }

    fn read(&self, _stash: &[u8]) -> Result<StashView, Fault> {
        Ok(StashView::default())
    }

    fn show(&mut self, _item: &StashItem, _guid: u32, _how: Show, _out: &mut Frames) -> bool {
        false
    }

    fn stacks(&self, _code: [u8; 4]) -> bool {
        false
    }
}

/// The player's own gold and level, for the clamp of a gold move.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Purse {
    pub gold: u32,
    pub level: u8,
}

/// What the adapter wants done, each list in order.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct StashOutput {
    /// Whole 1.14d frames for the engine; a mod reply among them already has its `0xEC` header.
    pub to_engine: Vec<Vec<u8>>,
    /// `0xE6` REQUEST frames for the server.
    pub requests: Vec<[u8; 29]>,
    /// Payloads for the server's `stash-send` channel.
    pub sends: Vec<Vec<u8>>,
    /// Native game messages for the server.
    pub native: Vec<Vec<u8>>,
}
