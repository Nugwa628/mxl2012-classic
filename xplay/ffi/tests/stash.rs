//! The shared stash and `stash-send` through the C functions: a made-up server's frames on one side, the engine's on the other.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![cfg(target_os = "linux")]
#![allow(clippy::unwrap_used, clippy::panic, clippy::indexing_slicing, reason = "a test")]

#[allow(dead_code, reason = "the other tests use the rest")]
mod realm;

#[allow(dead_code, reason = "the other test uses the rest")]
mod c_api;

use std::ffi::CString;
use std::io::Read;
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::time::Instant;

use d2_gs::d2r::{CAP_REALM_PROOF, CAP_SHARED_STASH, EXTENDED_CAPABILITIES, ModManifest, ModManifestEntry, Profile};
use d2_gs::stash::{Action, Request, Slot, Snapshot, Tab};
use d2_items::d2r_item_codec::{D2rItemData, d2r_from_item};
use d2_items::item_codec::{TablesData, item_from_layout};
use d2_items::layout::item as classic;
use d2_mod::net::builtin_wire::stash_send::{self, SendStatus};
use d2_save::layout::d2r_item_lists::Record;
use d2_save::stash::{EXTENDED_STASH_VERSION, Stash};
use d2_tables::{BaseColumns, DataProfile, SaveTables, StatColumns};
use d2_xplay_client::*;
use xplay_core::abi::*;
use xplay_core::stash::synthetic_guid;
use xplay_fakes::{FakeNode, Offer, PAGES_ID, Seat, Server};
use xplay_items::codec::{self, Body, Item, Place};
use xplay_items::packet::Frame;
use xplay_items::tables::{View, item_flag as f};
use xplay_items::{LegacyTables, Side};

use c_api::{LONG, into_game, log, read, send};
use realm::WALK;
use realm::items::{SWORD, plain, tables, world};

const STASH_SEND: &str = "median-xl-2012-stash-send";
const PLAYER_GUID: u32 = 7;
const CARRIED: u32 = 500;
const PICKED_UP: u8 = 7;
const PAGE_GOLD: u32 = 1000;
/// The guids of the bag's sword, of the one that comes out of the stash and of the one on the cursor.
const OWN: u32 = 5;
const TAKEN: u32 = 6;
const CURSOR: u32 = 9;
/// Store pages as a native record writes them.
const WIRE_BAG: u32 = 1;

/// The library is one per process.
fn alone() -> MutexGuard<'static, ()> {
    static LIBRARY: Mutex<()> = Mutex::new(());
    LIBRARY.lock().unwrap_or_else(PoisonError::into_inner)
}

/// The protocol crates' view of the native tables.
struct Save<'a>(View<'a>);

impl SaveTables for Save<'_> {
    fn base(&self, code: [u8; 4]) -> Option<BaseColumns> {
        let row = self.0.item(code)?;
        Some(BaseColumns { weapon: row.is(f::WEAPON), armor: row.is(f::ARMOR), ..BaseColumns::default() })
    }

    fn stat(&self, id: u16) -> Option<StatColumns> {
        let s = self.0.stat(id.into())?;
        let (save_bits, save_add, save_param_bits) = (s.save_bits, s.save_add.into(), s.save_param_bits);
        Some(StatColumns { save_bits, save_add, save_param_bits, ..StatColumns::default() })
    }

    fn data_profile(&self) -> DataProfile {
        DataProfile::D2r34Extended
    }
}

fn sword(mode: u32, x: u32, y: u32, page: u32) -> Item {
    let mut item = plain(SWORD);
    item.mode = mode;
    item.place = Place::Stored { body_loc: 0, x, y, page };
    item
}

/// The record a realm stash keeps for a sword in the top row.
fn record(t: &LegacyTables, x: u32) -> Record {
    let save = Save(t.view(Side::Native));
    let mut item = sword(0, x, 0, 0);
    if let Body::Full(full) = &mut item.body {
        full.seed = Some(7);
    }
    let bytes = codec::write_save(&item, t.view(Side::Native)).unwrap();
    let layout = classic::Item::decode(&bytes[2..], &classic::Params { server: true }, &save).unwrap();
    let model = item_from_layout(&layout, &TablesData(&save)).unwrap();
    let item = d2r_from_item(&model, &D2rItemData::default(), 0, EXTENDED_STASH_VERSION, &save).unwrap();
    Record { item, socketed: Vec::new() }
}

/// The frames of a snapshot whose first page has [`PAGE_GOLD`] and so many swords side by side.
fn snapshot(generation: u64, swords: u32) -> Vec<u8> {
    let t = tables();
    let mut stash = Stash::empty_extended();
    stash.pages[0].gold = PAGE_GOLD;
    stash.pages[0].items = (0..swords).map(|n| record(&t, 2 * n)).collect();
    let stash = stash.encode_native(&Save(t.view(Side::Native))).unwrap();
    let snapshot = Snapshot { generation, final_save: false, character: Vec::new(), stash };
    snapshot.frames().unwrap().concat()
}

fn offer(capabilities: u32) -> Offer {
    let entry = ModManifestEntry { channel_id: 100, mod_id: STASH_SEND.into(), min_version: "0.1.0".into(), required: false };
    let manifest = ModManifest { mods: vec![entry] }.offering_wide_states();
    Offer { profile: Profile::new(95032, capabilities), manifest, ..Offer::default() }
}

fn with_stash() -> Offer {
    offer(EXTENDED_CAPABILITIES | CAP_REALM_PROOF | CAP_SHARED_STASH)
}

fn request(seat: &mut Seat) -> std::io::Result<Request> {
    let mut frame = [0; 29];
    seat.stream.read_exact(&mut frame)?;
    Request::decode(&frame)
}

fn answered(asked: &Request, accepted: bool) -> Vec<u8> {
    asked.result(asked.generation, accepted).unwrap()
}

fn slot(tab: Tab, x: u8, y: u8) -> Slot {
    Slot { tab, x, y }
}

/// Runs a game against `node` and takes it down again.
fn game(node: FakeNode, play: impl FnOnce()) {
    let _library = alone();
    let node = Arc::new(node);
    let server = Server::start();
    let gate = realm::gateway(&server, &node, node.addr());
    let folder = CString::new(std::env::temp_dir().to_str().unwrap()).unwrap();
    into_game(&server, &folder, false);
    assert_eq!(read(Channel::Game), [0xAF, 0]);
    send(Channel::Game, &[&[0x68][..], &[0; 36]].concat());
    send(Channel::Game, &[0x6B]);
    play();
    assert_eq!(xp_close(), 0);
    assert_eq!((xp_has_shared_stash(), xp_has_stash_send()), (0, 0));
    realm::good(node, gate);
    log();
}

/// The engine's frames up to and with the first one that `last` takes.
fn read_to(last: impl Fn(&[u8]) -> bool) -> Vec<Vec<u8>> {
    let start = Instant::now();
    let mut frames = Vec::new();
    loop {
        assert!(start.elapsed() < LONG, "{frames:02X?} {:?}", log());
        frames.push(read(Channel::Game));
        if last(frames.last().unwrap()) {
            return frames;
        }
    }
}

fn marker() -> Vec<Vec<u8>> {
    read_to(|frame| frame == [5])
}

/// A command of `StashWire`.
fn button(number: u16, bits: u32) {
    let halves = [number, (bits >> 16) as u16, bits as u16];
    let packet: Vec<u8> = std::iter::once(0x4F).chain(halves.into_iter().flat_map(u16::to_le_bytes)).collect();
    send(Channel::Game, &packet);
}

fn stash_send_frame(payload: &[u8]) -> Vec<u8> {
    [&[0xEC, 11, 0, payload.len() as u8, 0][..], payload].concat()
}

fn send_request(guid: u32) -> Vec<u8> {
    let [a, b, c, d] = guid.to_le_bytes();
    vec![1, a, b, c, d, 0]
}

fn mod_replies(frames: &[Vec<u8>]) -> Vec<Vec<u8>> {
    frames.iter().filter(|frame| frame.first() == Some(&0xEC)).cloned().collect()
}

fn notice_says(frame: &[u8], text: &str) -> bool {
    frame.first() == Some(&0x26) && frame.windows(text.len()).any(|part| part == text.as_bytes())
}

fn item_guid(frame: &[u8]) -> Option<u32> {
    Some(u32::from_le_bytes(frame.get(4..8)?.try_into().ok()?))
}

#[test]
fn the_shared_stash_and_stash_send_go_both_ways() {
    let synthetic = synthetic_guid(0, 0, 0);
    let node = FakeNode::start(move |seat| {
        let t = tables();
        seat.join(&with_stash())?;
        assert_eq!(seat.read()?, [0x6B]);
        let [a, b, c, d] = PLAYER_GUID.to_le_bytes();
        let [low, high, ..] = CARRIED.to_le_bytes();
        seat.send(&[0x0B, 0, a, b, c, d, 0x1D, 12, 0, 20, 0x1E, 14, 0, low, high, 0x19, PICKED_UP])?;
        seat.send(&[world(OWN, &sword(0, 0, 0, WIRE_BAG), &t), vec![4]].concat())?;

        assert_eq!(seat.read()?, WALK);
        seat.send(&[snapshot(1, 1), vec![5]].concat())?;

        // All the carried gold, which only the purse knows.
        let gold = request(seat)?;
        let amount = (CARRIED + u32::from(PICKED_UP)) as i32;
        assert_eq!((gold.nonce, gold.generation, gold.action), (1, 1, Action::Gold { tab: Tab::Shared(0), amount }));
        seat.send(&[answered(&gold, false), vec![5]].concat())?;

        let quick = request(seat)?;
        let Action::Move { from, to, count: 0 } = quick.action else { panic!("{quick:?}") };
        assert_eq!((quick.nonce, from, to.tab), (2, slot(Tab::Shared(0), 0, 0), Tab::Backpack));
        let taken = world(TAKEN, &sword(0, to.x.into(), to.y.into(), WIRE_BAG), &t);
        seat.send(&[answered(&quick, true), snapshot(2, 0), taken, vec![5]].concat())?;

        assert_eq!(seat.read_mod(STASH_SEND)?, send_request(OWN));
        let sent = stash_send::Request { guid: OWN, tab: 0 };
        seat.send_mod(STASH_SEND, &stash_send::encode_reply(SendStatus::Sent, sent))?;
        seat.send(&[snapshot(3, 0), vec![5]].concat())?;

        // No answer at all.
        assert_eq!(seat.read_mod(STASH_SEND)?, send_request(TAKEN));
        assert_eq!(seat.read()?, WALK);

        let mut held = sword(4, 0, 0, 0);
        held.flags = plain(SWORD).flags;
        let bits = codec::write_wire(&held, t.view(Side::Native)).unwrap();
        let owner = Some((0, PLAYER_GUID));
        let cursor = Frame { opcode: 0x9D, action: 5, component: 5, guid: CURSOR, owner, bits: &bits };
        seat.send(&[cursor.encode().unwrap(), vec![5]].concat())?;

        // It goes to the bag by the game's own message, then on by the stash's.
        let drop = seat.read()?;
        let word = |at: usize| u32::from_le_bytes(drop[at..at + 4].try_into().unwrap());
        assert_eq!((drop.len(), drop[0], word(1), word(13)), (17, 0x18, CURSOR, 0));
        seat.send(&world(CURSOR, &sword(0, word(5), word(9), WIRE_BAG), &t))?;
        let stored = request(seat)?;
        let from = slot(Tab::Backpack, word(5) as u8, word(9) as u8);
        assert_eq!(stored.action, Action::Move { from, to: slot(Tab::Shared(0), 2, 3), count: 0 });
        seat.send(&[answered(&stored, true), snapshot(4, 0), vec![5]].concat())?;

        assert_eq!(seat.read()?, [0x69]);
        realm::goodbye(seat)
    });
    game(node, || {
        read_to(|frame| frame == [4]);
        assert_eq!((xp_has_shared_stash(), xp_has_stash_send()), (0, 1), "no snapshot yet");
        send(Channel::Game, &WALK);
        marker();
        assert_eq!(xp_has_shared_stash(), 1);

        // The shared tab's first page.
        button(0x100, 1);
        let shown = read_to(|frame| frame.first() == Some(&0x2B));
        assert_eq!(shown.last().unwrap()[10..14], PAGE_GOLD.to_le_bytes());
        assert!(shown.iter().any(|frame| frame[0] == 0x9C && item_guid(frame) == Some(synthetic)), "{shown:02X?}");

        button(0x105, u32::MAX >> 1);
        assert!(marker().iter().any(|frame| notice_says(frame, "refused")));

        button(0x101, synthetic);
        let moved = marker();
        let gone = [&[0x0A, 4][..], &synthetic.to_le_bytes()].concat();
        assert!(moved.contains(&gone), "{moved:02X?}");
        assert!(moved.iter().any(|frame| frame[0] == 0x9C && item_guid(frame) == Some(TAKEN)), "{moved:02X?}");

        send(Channel::Game, &stash_send_frame(&send_request(OWN)));
        let reply = stash_send::encode_reply(SendStatus::Sent, stash_send::Request { guid: OWN, tab: 0 });
        assert_eq!(mod_replies(&marker()), [stash_send_frame(&reply)]);

        send(Channel::Game, &stash_send_frame(&send_request(TAKEN)));
        let waited = read_to(|frame| notice_says(frame, "does not answer"));
        assert!(mod_replies(&waited).is_empty());
        send(Channel::Game, &WALK);

        assert!(mod_replies(&marker()).is_empty(), "no second reply");
        let drop = [CURSOR, 2, 3, 5].into_iter().flat_map(u32::to_le_bytes);
        send(Channel::Game, &std::iter::once(0x18).chain(drop).collect::<Vec<_>>());
        marker();
        send(Channel::Game, &[0x69]);
        assert_eq!(xp_close_channel(Channel::Game as i32), 0);
        assert_eq!((xp_has_shared_stash(), xp_has_stash_send()), (0, 0));
    });
}

#[test]
fn without_the_capability_there_is_no_shared_stash() {
    let node = FakeNode::start(|seat| {
        seat.join(&offer(EXTENDED_CAPABILITIES | CAP_REALM_PROOF))?;
        assert_eq!(seat.read()?, [0x6B]);
        seat.send(&[4])?;
        // The stash's button never gets here.
        assert_eq!(seat.read()?, WALK);
        seat.send(&[5])?;
        assert_eq!(seat.read()?, [0x69]);
        realm::goodbye(seat)
    });
    game(node, || {
        read_to(|frame| frame == [4]);
        button(0x100, 1);
        send(Channel::Game, &WALK);
        assert_eq!(marker(), [[5]]);
        assert_eq!((xp_has_shared_stash(), xp_has_stash_send()), (0, 1));
        send(Channel::Game, &[0x69]);
        assert_eq!(xp_close_channel(Channel::Game as i32), 0);
    });
}

#[test]
fn a_result_that_nobody_asked_for_ends_the_game() {
    let node = FakeNode::start(|seat| {
        seat.join(&with_stash())?;
        assert_eq!(seat.read()?, [0x6B]);
        let asked = Request { nonce: 1, generation: 1, action: Action::DepositAll };
        seat.send(&[snapshot(1, 0), answered(&asked, true)].concat())?;
        // The client hangs up.
        while seat.read().is_ok() {}
        Ok(())
    });
    game(node, || {
        c_api::until(Channel::Game, State::Ended);
        assert_eq!(c_api::info(Channel::Game).reason, Reason::Protocol as i32);
        assert_eq!(xp_has_shared_stash(), 0);
    });
}

/// The server closes the panel, then the player dies: both times the virtual hand and the page go.
#[test]
fn what_closes_the_stash_without_the_engine_takes_its_items_away() {
    const OTHER_GUID: u32 = 8;
    let mode = |guid: u32| [&[0x0D, 0][..], &guid.to_le_bytes(), &[8, 1, 0, 1, 0, 0, 0]].concat();
    let node = FakeNode::start(move |seat| {
        seat.join(&with_stash())?;
        assert_eq!(seat.read()?, [0x6B]);
        let [a, b, c, d] = PLAYER_GUID.to_le_bytes();
        seat.send(&[&[0x0B, 0, a, b, c, d][..], &snapshot(1, 2), &[4]].concat())?;
        for closing in [vec![0x77, 0x11], mode(PLAYER_GUID)] {
            assert_eq!(seat.read()?, WALK);
            seat.send(&[mode(OTHER_GUID), vec![5]].concat())?;
            assert_eq!(seat.read()?, WALK);
            seat.send(&[closing, vec![5]].concat())?;
        }
        assert_eq!(seat.read()?, [0x69]);
        realm::goodbye(seat)
    });
    game(node, || {
        read_to(|frame| frame == [4]);
        let (held, kept) = (synthetic_guid(0, 0, 0), synthetic_guid(0, 2, 0));
        let empty_hand = [&[0x42, 0][..], &PLAYER_GUID.to_le_bytes()].concat();
        let gone = |guid: u32| [&[0x0A, 4][..], &guid.to_le_bytes()].concat();
        for cause in ["0x77", "death"] {
            button(0x100, 1);
            read_to(|frame| frame.first() == Some(&0x2B));
            send(Channel::Game, &[&[0x19][..], &held.to_le_bytes()].concat());
            read_to(|frame| frame[0] == 0x9C && item_guid(frame) == Some(held));
            // Another player's death closes nothing.
            send(Channel::Game, &WALK);
            assert!(!marker().contains(&empty_hand), "{cause}");
            send(Channel::Game, &WALK);
            let frames = marker();
            for wanted in [&empty_hand, &gone(held), &gone(kept)] {
                assert!(frames.contains(wanted), "{cause}: {frames:02X?}");
            }
        }
        send(Channel::Game, &[0x69]);
        assert_eq!(xp_close_channel(Channel::Game as i32), 0);
    });
}

#[test]
fn a_charm_page_move_of_a_shared_stash_item_is_refused() {
    let node = FakeNode::start(|seat| {
        seat.join(&Offer::default())?;
        assert_eq!(seat.read()?, [0x6B]);
        seat.send(&[4])?;
        assert_eq!(seat.read_mod(PAGES_ID)?.first(), Some(&1), "the charm page's hello");
        // The Move never gets here.
        assert_eq!(seat.read()?, WALK);
        seat.send(&[5])?;
        assert_eq!(seat.read()?, [0x69]);
        realm::goodbye(seat)
    });
    game(node, || {
        read_to(|frame| frame == [4]);
        assert_eq!(xp_has_player_pages(), 1);
        let payload = [&[2, 0, 1, 0, 0, 0][..], &synthetic_guid(0, 0, 0).to_le_bytes(), &[0, 0, 0]].concat();
        let frame = [&[0xEC, 6, 0, 13, 0][..], &payload].concat();
        let sent = unsafe { xp_send(Channel::Game as i32, frame.as_ptr(), frame.len() as u32) };
        assert_eq!(sent, CallError::Refused as i32);
        send(Channel::Game, &WALK);
        assert_eq!(marker(), [[5]]);
        send(Channel::Game, &[0x69]);
        assert_eq!(xp_close_channel(Channel::Game as i32), 0);
    });
}
