//! One game: the server's connection on one side, the engine on the other, the translator, the charm page, the shared
//! stash and the optional mods between them.
//!
//! Both threads work under one lock, so the translator sees the messages of either side one at a time, and the engine gets
//! them in the order of the wire. Nothing is sent to the server under that lock: a server that reads nothing until it is read
//! from would hang with it. What goes to the server waits in a list for the sending thread.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::VecDeque;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::time::{Duration, Instant};

use xplay_core::abi::{PAGES_CHANNEL, PAGES_HEADER, Reason};
use xplay_core::pages::{Pages, PagesOutput};
use xplay_core::stash::StashOutput;
use xplay_core::translate::{Fault, ModChannel, Mods, Output, ServerMessage, Translator};
use xplay_net::{Ended, Stop, check};
use xplay_pages::PlayerPages;
use xplay_stash::{Adapter, EngineIntercept};

use crate::channels::SEND_ROOM;
use crate::client::Features;
use crate::line::{Line, Reading, Sending, Turn};
use crate::log::Log;

const MOD: u8 = 0xEC;
/// The engine stands in the world.
const ENTERED: u8 = 0x6B;
/// Which unit is the player's own.
const OWN_UNIT: u8 = 0x0B;
const UNIT_PLAYER: u8 = 0;
/// `0x77` with this action closes the engine's stash, and the engine sends no `0x4F` 0x12 then.
const PANEL: u8 = 0x77;
const CLOSE_STASH_PANEL: u8 = 0x11;
/// A unit's mode message, and the two modes of a dead player.
const UNIT_MODE: u8 = 0x0D;
const DYING: u8 = 8;
const DEAD: u8 = 9;
/// The server's messages that change what the player's items are.
const ITEM_CHANGES: [u8; 3] = [0x0A, 0x9C, 0x9D];
/// How often the translator may hand out what it held back.
const BEAT: Duration = Duration::from_millis(50);
/// Half of what the log keeps, so that a game's end leaves the lines before it.
const MOST_LINES: usize = 128;

/// The reading half of a game's connection.
pub trait FromServer: Send {
    /// The next message, or `None` at `until`.
    fn next(&mut self, stop: &Stop, until: Instant) -> Result<Option<ServerMessage<'_>>, Ended>;
}

/// The sending half.
pub trait ToServer: Send {
    fn send(&mut self, message: &[u8], stop: &Stop, until: Instant) -> Result<(), Ended>;
    /// A payload for a mod's channel, whatever its number is in this game.
    fn send_mod(&mut self, channel: ModChannel, payload: &[u8], stop: &Stop, until: Instant) -> Result<(), Ended>;
    /// An `0xE6` REQUEST for the shared stash.
    fn send_stash_request(&mut self, frame: &[u8; 29], stop: &Stop, until: Instant) -> Result<(), Ended>;
    fn finish(&mut self, stop: &Stop, until: Instant) -> Result<(), Ended>;
}

enum Outgoing {
    Message(Vec<u8>),
    Mod(ModChannel, Vec<u8>),
    Stash([u8; 29]),
}

impl Outgoing {
    fn size(&self) -> usize {
        match self {
            Self::Message(bytes) | Self::Mod(_, bytes) => bytes.len(),
            Self::Stash(frame) => frame.len(),
        }
    }
}

struct Play {
    translator: Box<dyn Translator>,
    pages: PlayerPages,
    /// The server has the charm page, and it was not refused.
    has_pages: Arc<AtomicBool>,
    stash: Adapter,
    own_unit: Option<u32>,
    /// The first snapshot of the shared stash came.
    has_shared_stash: Arc<AtomicBool>,
    mods: Mods,
    /// Server's messages of optional mods that were broken or not granted.
    broken_mods: u64,
    /// Engine's messages of optional mods that this game doesn't have.
    refused_mods: u64,
    entered: bool,
    start: Instant,
    out: Output,
    page_out: PagesOutput,
    to_server: VecDeque<Outgoing>,
    /// The bytes in it.
    waiting: usize,
    log: Arc<Log>,
}

fn ended(fault: Fault) -> Ended {
    Ended::new(fault.reason, fault.what)
}

fn mod_frame(local: u16, payload: &[u8]) -> Vec<u8> {
    let mut frame = Vec::with_capacity(PAGES_HEADER + payload.len());
    frame.push(MOD);
    frame.extend_from_slice(&local.to_le_bytes());
    // Only what was checked comes here: at most 224 bytes.
    frame.extend_from_slice(&(payload.len() as u16).to_le_bytes());
    frame.extend_from_slice(payload);
    frame
}

impl Play {
    fn now(&self) -> u64 {
        self.start.elapsed().as_millis() as u64
    }

    fn on_server(&mut self, message: ServerMessage<'_>, turn: &Turn<'_>) -> Result<(), Ended> {
        // A mod's message too: what the translator held back comes before it.
        self.translator.server_message(message, &mut self.out).map_err(ended)?;
        match message {
            ServerMessage::Stash(frame) => {
                self.hand_out(turn);
                let now = Instant::now();
                let out = self.stash.on_server_stash(frame, self.translator.stash_items(), now);
                let out = out.map_err(|error| ended(error.into()))?;
                self.has_shared_stash.store(self.stash.is_ready(), Ordering::Release);
                self.stash_out(out, turn)?;
            }
            ServerMessage::Mod { channel: channel @ ModChannel::StashSend, payload } => {
                if self.mods.has(channel) && check::from_mod(channel, payload) {
                    self.hand_out(turn);
                    let out = self.stash.on_server_stash_send(payload, self.translator.stash_items());
                    self.stash_out(out.map_err(|error| ended(error.into()))?, turn)?;
                } else {
                    self.broken_mods += 1;
                }
            }
            ServerMessage::Packet(&[OWN_UNIT, UNIT_PLAYER, a, b, c, d, ..]) => {
                let guid = u32::from_le_bytes([a, b, c, d]);
                self.own_unit = Some(guid);
                self.stash.on_own_unit(guid);
            }
            ServerMessage::Packet(&[PANEL, CLOSE_STASH_PANEL, ..]) => self.close_stash(turn)?,
            ServerMessage::Packet(&[UNIT_MODE, UNIT_PLAYER, a, b, c, d, DYING | DEAD, ..])
                if self.own_unit == Some(u32::from_le_bytes([a, b, c, d])) =>
            {
                self.close_stash(turn)?;
            }
            ServerMessage::Packet(&[id, ..]) if ITEM_CHANGES.contains(&id) => {
                // The engine gets the message before the adapter answers it.
                self.hand_out(turn);
                let out = self.stash.on_native_item_seen(self.translator.stash_items(), Instant::now());
                self.stash_out(out, turn)?;
            }
            ServerMessage::Mod { channel: ModChannel::PlayerPages, payload } => {
                let now = self.now();
                self.pages.server_message(payload, now, &mut self.page_out).map_err(ended)?;
                if self.pages.refused() {
                    self.has_pages.store(false, Ordering::Release);
                }
            }
            ServerMessage::Mod {
                channel: channel @ (ModChannel::DevMenu | ModChannel::VendorRefresh | ModChannel::BeltRefill),
                payload,
            } => {
                match channel.local() {
                    Some(local) if self.mods.has(channel) && check::from_mod(channel, payload) => {
                        self.hand_out(turn);
                        turn.give(&mod_frame(local, payload));
                    }
                    // A broken convenience message is no reason to end the game.
                    _ => self.broken_mods += 1,
                }
            }
            _ => {}
        }
        self.hand_out(turn);
        Ok(())
    }

    /// The stash closed without a message of the engine; what the server sent goes to the engine first.
    fn close_stash(&mut self, turn: &Turn<'_>) -> Result<(), Ended> {
        self.hand_out(turn);
        let out = self.stash.on_stash_closed(self.translator.stash_items());
        self.stash_out(out, turn)
    }

    fn on_engine(&mut self, frame: &[u8], turn: &Turn<'_>) -> Result<(), Ended> {
        if let Some(channel) = check::optional_mod(frame) {
            let payload = frame.get(PAGES_HEADER..).unwrap_or_default();
            if !self.mods.has(channel) {
                self.refused_mods += 1;
            } else if channel == ModChannel::StashSend {
                let out = self.stash.on_engine_stash_send(payload, self.translator.stash_items(), Instant::now());
                self.stash_out(out, turn)?;
            } else {
                self.queue(Outgoing::Mod(channel, payload.to_vec()));
            }
        } else if frame.first() == Some(&MOD) {
            let payload = frame.get(PAGES_HEADER..).unwrap_or_default();
            let now = self.now();
            if !self.pages.engine_message(payload, now, &mut self.page_out) {
                return Err(Ended::new(Reason::Internal, "the engine's charm moves are out of order"));
            }
        } else {
            self.on_game_message(frame, turn)?;
        }
        self.hand_out(turn);
        Ok(())
    }

    /// A game message of the engine: the stash adapter sees it first.
    fn on_game_message(&mut self, frame: &[u8], turn: &Turn<'_>) -> Result<(), Ended> {
        let entered = frame.first() == Some(&ENTERED);
        if entered {
            self.stash.on_engine_ready();
        }
        let purse = self.translator.purse();
        match self.stash.on_engine_packet(frame, self.translator.stash_items(), purse, Instant::now()) {
            EngineIntercept::Taken(out) => return self.stash_out(out, turn),
            EngineIntercept::Also(out) => self.stash_out(out, turn)?,
            EngineIntercept::Pass => {}
        }
        self.translator.engine_message(frame, &mut self.out).map_err(ended)?;
        if entered && !self.entered {
            self.entered = true;
            self.hand_out(turn);
            if self.has_pages.load(Ordering::Acquire) {
                let now = self.now();
                self.pages.begin(now, &mut self.page_out);
            }
        }
        Ok(())
    }

    /// The adapter's frames for the engine at once, the rest to the list for the server.
    fn stash_out(&mut self, out: StashOutput, turn: &Turn<'_>) -> Result<(), Ended> {
        out.to_engine.iter().for_each(|frame| turn.give(frame));
        out.requests.into_iter().for_each(|request| self.queue(Outgoing::Stash(request)));
        out.sends.into_iter().for_each(|payload| self.queue(Outgoing::Mod(ModChannel::StashSend, payload)));
        // These are the engine's own kind of message.
        for message in out.native {
            self.translator.engine_message(&message, &mut self.out).map_err(ended)?;
        }
        self.hand_out(turn);
        Ok(())
    }

    /// The translator may hand out what it held back for too long, and the stash's waits run out.
    fn beat(&mut self, turn: &Turn<'_>) -> Result<(), Ended> {
        let now = self.now();
        self.translator.idle(now, &mut self.out).map_err(ended)?;
        self.hand_out(turn);
        let out = self.stash.on_tick(Instant::now(), self.translator.stash_items());
        self.stash_out(out, turn)
    }

    fn hand_out(&mut self, turn: &Turn<'_>) {
        self.out.to_engine.iter().for_each(|frame| turn.give(frame));
        self.page_out.to_engine.drain(..).for_each(|payload| turn.give(&mod_frame(PAGES_CHANNEL, &payload)));
        let messages: Vec<_> = self.out.to_server.iter().map(|message| Outgoing::Message(message.to_vec())).collect();
        let pages: Vec<_> =
            self.page_out.to_server.drain(..).map(|payload| Outgoing::Mod(ModChannel::PlayerPages, payload)).collect();
        messages.into_iter().chain(pages).for_each(|next| self.queue(next));
        self.out.clear();
    }

    fn queue(&mut self, next: Outgoing) {
        self.waiting += next.size();
        self.to_server.push_back(next);
    }

    fn next_to_server(&mut self) -> Option<Outgoing> {
        let next = self.to_server.pop_front()?;
        self.waiting -= next.size();
        Some(next)
    }
}

impl Drop for Play {
    /// The game is over: what 1.14d did not get to see.
    fn drop(&mut self) {
        self.has_shared_stash.store(false, Ordering::Release);
        let skipped = self.translator.skipped();
        for left_out in skipped.iter().take(MOST_LINES) {
            let from = if left_out.from_server { "server" } else { "game" };
            self.log.line(&format!("left out {} of the {from}'s {:#04x}: {}", left_out.count, left_out.id, left_out.why));
        }
        if skipped.len() > MOST_LINES {
            self.log.line(&format!("and {} more skipped entries", skipped.len() - MOST_LINES));
        }
        if self.broken_mods > 0 {
            self.log.line(&format!("left out {} broken messages of the server's mods", self.broken_mods));
        }
        if self.refused_mods > 0 {
            self.log.line(&format!("left out {} messages of mods that this game doesn't have", self.refused_mods));
        }
    }
}

#[derive(Clone)]
struct Shared(Arc<Mutex<Play>>);

impl Shared {
    fn lock(&self) -> MutexGuard<'_, Play> {
        self.0.lock().unwrap_or_else(PoisonError::into_inner)
    }
}

struct Reader {
    play: Shared,
    server: Box<dyn FromServer>,
}

impl Reading for Reader {
    fn read(&mut self, turn: &Turn<'_>) -> Result<(), Ended> {
        let Some(message) = self.server.next(turn.stop, turn.until)? else { return Ok(()) };
        let mut play = self.play.lock();
        play.on_server(message, turn)?;
        if play.waiting > SEND_ROOM {
            return Err(Ended::new(Reason::Lost, "the game server asks and asks and takes no answer"));
        }
        if !play.to_server.is_empty() {
            turn.wake_sender();
        }
        Ok(())
    }
}

struct Sender {
    play: Shared,
    server: Box<dyn ToServer>,
}

impl Sender {
    fn flush(&mut self, turn: &Turn<'_>) -> Result<(), Ended> {
        loop {
            let next = self.play.lock().next_to_server();
            match next {
                Some(Outgoing::Message(message)) => self.server.send(&message, turn.stop, turn.until)?,
                Some(Outgoing::Mod(channel, payload)) => self.server.send_mod(channel, &payload, turn.stop, turn.until)?,
                Some(Outgoing::Stash(frame)) => self.server.send_stash_request(&frame, turn.stop, turn.until)?,
                None => return Ok(()),
            }
        }
    }
}

impl Sending for Sender {
    fn send(&mut self, frame: &[u8], turn: &Turn<'_>) -> Result<(), Ended> {
        {
            let mut play = self.play.lock();
            play.on_engine(frame, turn)?;
            // An engine that sends all the time leaves no other time for it.
            play.beat(turn)?;
        }
        self.flush(turn)
    }

    fn idle(&mut self, turn: &Turn<'_>) -> Result<(), Ended> {
        self.play.lock().beat(turn)?;
        self.flush(turn)
    }

    fn finish(&mut self, turn: &Turn<'_>) -> Result<(), Ended> {
        self.flush(turn)?;
        self.server.finish(turn.stop, turn.until)
    }
}

/// The line of a game whose connection stands. `shared_stash`: the game was made with it.
pub fn line(
    from: Box<dyn FromServer>,
    to: Box<dyn ToServer>,
    translator: Box<dyn Translator>,
    features: Features,
    shared_stash: bool,
    log: Arc<Log>,
) -> Line {
    let play = Shared(Arc::new(Mutex::new(Play {
        translator,
        pages: PlayerPages::default(),
        has_pages: features.pages,
        stash: Adapter::new(shared_stash),
        own_unit: None,
        has_shared_stash: features.shared_stash,
        mods: features.mods,
        broken_mods: 0,
        refused_mods: 0,
        entered: false,
        start: Instant::now(),
        out: Output::default(),
        page_out: PagesOutput::default(),
        to_server: VecDeque::new(),
        waiting: 0,
        log,
    })));
    let reader = Reader { play: play.clone(), server: from };
    Line { reader: Box::new(reader), sender: Box::new(Sender { play, server: to }), beat: BEAT }
}
