//! Opt-in in-process realm backend for fuzzing open channels (`xp_send` + `xp_recv` + translator + pages).
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::VecDeque;
use std::sync::atomic::AtomicBool;
use std::sync::{Arc, Mutex, PoisonError};
use std::time::{Duration, Instant};

use xplay_core::abi::{CallError, PRINCIPAL_INVITED, Reason, SIGN_IN_INVITE};
use xplay_core::login::{LoginStore, SavedLogin, Slot};
use xplay_core::rows::RowTables;
use xplay_core::translate::{ModChannel, ServerMessage};
use xplay_net::check::{Pass, bnet_frame, realm_frame};
use xplay_net::{Ended, Login as NetLogin, Stop};

use crate::client::{self, Client, Login, SignIn};
use crate::line::{Dial, Line, Reading, Sending, Turn};
use crate::log::Log;
use crate::play::{self, FromServer, ToServer};
use crate::{CHANNELS, LOG, call, only_one, slot, translate};

const IDLE_PAUSE: Duration = Duration::from_millis(2);
const BEAT: Duration = Duration::from_millis(20);

/// One server-to-client message fed to an open in-process game channel.
#[derive(Clone, Debug)]
pub enum GameInput {
    Packet(Vec<u8>),
    PlayerPages(Vec<u8>),
    WideStates(Vec<u8>),
}

struct MemoryStore;

impl LoginStore for MemoryStore {
    fn load(&self, _: Slot) -> Result<Option<SavedLogin>, Reason> {
        Ok(None)
    }

    fn save(&self, _: Slot, _: &SavedLogin) -> Result<(), Reason> {
        Ok(())
    }

    fn forget(&self, _: Slot) -> Result<(), Reason> {
        Ok(())
    }
}

struct MemoryFrameReader {
    frames: VecDeque<Vec<u8>>,
    is_bnet: bool,
}

impl Reading for MemoryFrameReader {
    fn read(&mut self, turn: &Turn<'_>) -> Result<(), Ended> {
        turn.stop.check()?;
        if let Some(mut frame) = self.frames.pop_front() {
            let checked = if self.is_bnet { bnet_frame(&mut frame) } else { realm_frame(&mut frame) };
            match checked {
                Ok(Pass::Hand) => turn.give(&frame),
                Ok(Pass::Drop) => {}
                Err(fault) => return Err(Ended::new(fault.reason, fault.what)),
            }
            return Ok(());
        }
        let wait = turn.until.saturating_duration_since(Instant::now()).min(IDLE_PAUSE);
        if !wait.is_zero() {
            turn.stop.pause(wait)?;
        }
        Ok(())
    }
}

struct MemorySinkSender;

impl Sending for MemorySinkSender {
    fn send(&mut self, _: &[u8], turn: &Turn<'_>) -> Result<(), Ended> {
        turn.stop.check()
    }
}

struct MemoryGameFromServer {
    frames: VecDeque<GameInput>,
    current: Vec<u8>,
}

impl FromServer for MemoryGameFromServer {
    fn next(&mut self, stop: &Stop, until: Instant) -> Result<Option<ServerMessage<'_>>, Ended> {
        stop.check()?;
        if let Some(next) = self.frames.pop_front() {
            return Ok(Some(match next {
                GameInput::Packet(bytes) => {
                    self.current = bytes;
                    ServerMessage::Packet(&self.current)
                }
                GameInput::PlayerPages(bytes) => {
                    self.current = bytes;
                    ServerMessage::Mod { channel: ModChannel::PlayerPages, payload: &self.current }
                }
                GameInput::WideStates(bytes) => {
                    self.current = bytes;
                    ServerMessage::Mod { channel: ModChannel::WideStates, payload: &self.current }
                }
            }));
        }
        let wait = until.saturating_duration_since(Instant::now()).min(IDLE_PAUSE);
        if !wait.is_zero() {
            stop.pause(wait)?;
        }
        Ok(None)
    }
}

struct MemoryGameToServer;

impl ToServer for MemoryGameToServer {
    fn send(&mut self, _: &[u8], stop: &Stop, _: Instant) -> Result<(), Ended> {
        stop.check()
    }

    fn send_page(&mut self, _: &[u8], stop: &Stop, _: Instant) -> Result<(), Ended> {
        stop.check()
    }

    fn finish(&mut self, stop: &Stop, _: Instant) -> Result<(), Ended> {
        stop.check()
    }
}

struct MemoryRealm {
    bnet: Mutex<VecDeque<Vec<u8>>>,
    realm: Mutex<VecDeque<Vec<u8>>>,
    game: Mutex<VecDeque<GameInput>>,
    has_pages: bool,
    log: Arc<Log>,
}

impl MemoryRealm {
    fn take<T>(slot: &Mutex<VecDeque<T>>) -> VecDeque<T> {
        let mut guard = slot.lock().unwrap_or_else(PoisonError::into_inner);
        std::mem::take(&mut *guard)
    }
}

impl client::Realm for MemoryRealm {
    fn sign_in(&self, _: SignIn, _: Arc<dyn LoginStore>) -> Dial<(Login, Line)> {
        let frames = Self::take(&self.bnet);
        Box::new(move |stop, _| {
            stop.check()?;
            let login = Login {
                principal: PRINCIPAL_INVITED,
                method: SIGN_IN_INVITE,
                account: "FuzzUser".into(),
            };
            let line = Line {
                reader: Box::new(MemoryFrameReader { frames, is_bnet: true }),
                sender: Box::new(MemorySinkSender),
                beat: BEAT,
            };
            Ok((login, line))
        })
    }

    fn characters(&self) -> Dial<Line> {
        let frames = Self::take(&self.realm);
        Box::new(move |stop, _| {
            stop.check()?;
            Ok(Line {
                reader: Box::new(MemoryFrameReader { frames, is_bnet: false }),
                sender: Box::new(MemorySinkSender),
                beat: BEAT,
            })
        })
    }

    fn game(&self, tables: Arc<RowTables>) -> Dial<(Arc<AtomicBool>, Line)> {
        let mut frames = VecDeque::new();
        frames.push_back(GameInput::Packet(vec![0xAF, 0x00]));
        frames.extend(Self::take(&self.game));
        let has_pages = self.has_pages;
        let log = Arc::clone(&self.log);
        Box::new(move |stop, _| {
            stop.check()?;
            let ready = translate::world(&tables, &log)?;
            let mut name = [0u8; 16];
            if let Some(dst) = name.get_mut(..8) {
                dst.copy_from_slice(b"FuzzHero");
            }
            let login = NetLogin { token: 1, game_id: 1, class: 3, name };
            let translator = ready(login);
            let pages_flag = Arc::new(AtomicBool::new(has_pages));
            let line = play::line(
                Box::new(MemoryGameFromServer { frames, current: Vec::new() }),
                Box::new(MemoryGameToServer),
                translator,
                Arc::clone(&pages_flag),
                log,
            );
            Ok((pages_flag, line))
        })
    }

    fn network_changed(&self) {}

    fn forget(&self) {}
}

/// Opens an in-process client with queued server inputs so `xp_send` and `xp_recv` can be fuzzed on live `OPEN` channels.
pub fn open_memory_client(
    bnet_frames: Vec<Vec<u8>>,
    realm_frames: Vec<Vec<u8>>,
    game_frames: Vec<GameInput>,
    has_pages: bool,
) -> i32 {
    call(|| {
        let _life = only_one()?;
        if slot().is_some() {
            return Err(CallError::State);
        }
        let realm = MemoryRealm {
            bnet: Mutex::new(bnet_frames.into()),
            realm: Mutex::new(realm_frames.into()),
            game: Mutex::new(game_frames.into()),
            has_pages,
            log: Arc::clone(&LOG),
        };
        CHANNELS.unshut();
        *slot() = Some(Arc::new(Client::new(
            Arc::clone(&CHANNELS),
            Arc::clone(&LOG),
            Box::new(realm),
            Arc::new(MemoryStore),
        )));
        LOG.line("open (memory fuzz)");
        Ok(())
    })
}
