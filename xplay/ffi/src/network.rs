//! The realm over the network: joins `xplay-net` and the translator to the threads.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::sync::atomic::AtomicBool;
use std::sync::{Arc, Mutex, MutexGuard, PoisonError, Weak};
use std::time::{Duration, Instant};

use xplay_core::abi::Reason;
use xplay_core::rows::RowTables;
use xplay_core::translate::{ModChannel, ServerMessage};
use xplay_net::{ChatReader, ChatWriter, Dialer, Ended, Endpoint, Game, GameReader, GameWriter, Gateway};
use xplay_net::{Player, Realm, RealmReader, RealmWriter, SessionKey, SignIn, Stop};

use crate::client::{self, Account, Features};
use crate::line::{Dial, Line, Reading, Sending, Turn};
use crate::log::Log;
use crate::play::{self, FromServer, ToServer};
use crate::translate::Translate;

/// How often the sending threads wake with nothing to do.
const REST: Duration = Duration::from_secs(60);
/// For the last connection of the same account to go before the next one comes.
const LEAVING: Duration = Duration::from_millis(1500);

/// A joined game and what it is played with. It needs no chat server any more.
struct Join {
    endpoint: Endpoint,
    key: Arc<SessionKey>,
    dialer: Dialer,
}

impl Join {
    fn of(player: &Player) -> Option<Self> {
        let endpoint = player.take_endpoint()?;
        Some(Self { endpoint, key: Arc::clone(&player.key), dialer: player.dialer.clone() })
    }
}

#[derive(Default)]
struct State {
    /// Goes up with each sign-in and when all is let go: a sign-in that ends late is nobody's any more.
    turn: u32,
    /// While BNET is open. The connection stays as long as this does.
    player: Option<Arc<Player>>,
    /// The one before, for as long as it is not gone.
    last: Weak<Player>,
    /// Left over from a player who is gone.
    join: Option<Join>,
    /// For the socket of each sign-in, which a game keeps after the player is gone: changes its address if asked, or is false when
    /// it is gone.
    sockets: Vec<Box<dyn Fn(bool) -> bool + Send>>,
}

pub struct Network {
    realm: Arc<Realm>,
    translate: Translate,
    log: Arc<Log>,
    state: Arc<Mutex<State>>,
}

fn lock(state: &Mutex<State>) -> MutexGuard<'_, State> {
    state.lock().unwrap_or_else(PoisonError::into_inner)
}

/// Ends the connection to the gateway with the BNET channel, else the realm counts the account as in use.
struct Leaves {
    state: Arc<Mutex<State>>,
    player: Arc<Player>,
}

impl Drop for Leaves {
    fn drop(&mut self) {
        let mut state = lock(&self.state);
        if state.player.as_ref().is_some_and(|player| Arc::ptr_eq(player, &self.player)) {
            state.join = Join::of(&self.player);
            state.player = None;
        }
    }
}

struct ChatIn {
    reader: ChatReader,
    frame: Vec<u8>,
    _leaves: Leaves,
}

impl Reading for ChatIn {
    fn read(&mut self, turn: &Turn<'_>) -> Result<(), Ended> {
        if self.reader.read(&mut self.frame, turn.stop, turn.until)? {
            turn.give(&self.frame);
        }
        Ok(())
    }
}

struct ChatOut(ChatWriter);

impl Sending for ChatOut {
    fn send(&mut self, frame: &[u8], turn: &Turn<'_>) -> Result<(), Ended> {
        self.0.send(frame, turn.stop, turn.until)
    }
}

struct RealmIn {
    reader: RealmReader,
    frame: Vec<u8>,
}

impl Reading for RealmIn {
    fn read(&mut self, turn: &Turn<'_>) -> Result<(), Ended> {
        if self.reader.read(&mut self.frame, turn.stop, turn.until)? {
            turn.give(&self.frame);
        }
        Ok(())
    }
}

struct RealmOut(RealmWriter);

impl Sending for RealmOut {
    fn send(&mut self, frame: &[u8], turn: &Turn<'_>) -> Result<(), Ended> {
        if let Some(answer) = self.0.send(frame, turn.stop, turn.until)? {
            turn.give(&answer);
        }
        Ok(())
    }
}

struct GameIn {
    reader: GameReader,
    log: Arc<Log>,
}

impl FromServer for GameIn {
    fn next(&mut self, stop: &Stop, until: Instant) -> Result<Option<ServerMessage<'_>>, Ended> {
        self.reader.next(stop, until)
    }
}

impl Drop for GameIn {
    fn drop(&mut self) {
        let count = self.reader.left_out();
        if count > 0 {
            self.log.line(&format!("left out {count} messages of mods that 1.14d doesn't have"));
        }
    }
}

struct GameOut(GameWriter);

impl ToServer for GameOut {
    fn send(&mut self, message: &[u8], stop: &Stop, until: Instant) -> Result<(), Ended> {
        self.0.send(message, stop, until)
    }

    fn send_mod(&mut self, channel: ModChannel, payload: &[u8], stop: &Stop, until: Instant) -> Result<(), Ended> {
        self.0.send_mod(channel, payload, stop, until)
    }

    fn send_stash_request(&mut self, frame: &[u8; 29], stop: &Stop, until: Instant) -> Result<(), Ended> {
        self.0.send_stash_request(frame, stop, until)
    }

    fn finish(&mut self, stop: &Stop, until: Instant) -> Result<(), Ended> {
        self.0.finish(stop, until)
    }
}

fn wait_for_the_last<T>(last: &Weak<T>, stop: &Stop) -> Result<(), Ended> {
    let until = Instant::now() + LEAVING;
    while last.strong_count() > 0 && Instant::now() < until {
        stop.pause(Duration::from_millis(5))?;
    }
    Ok(())
}

impl Network {
    pub fn new(realm: Realm, translate: Translate, log: Arc<Log>) -> Self {
        Self { realm: Arc::new(realm), translate, log, state: Arc::default() }
    }
}

impl client::Realm for Network {
    fn sign_in(&self, how: SignIn) -> Dial<(Account, Line)> {
        let (realm, state) = (Arc::clone(&self.realm), Arc::clone(&self.state));
        let (old, last, turn) = {
            let mut state = lock(&state);
            state.turn += 1;
            let player = state.player.take();
            if let Some(player) = &player {
                state.last = Arc::downgrade(player);
            }
            // Another player's game is not theirs.
            ((player, state.join.take()), state.last.clone(), state.turn)
        };
        Box::new(move |stop, until| {
            // Here and not above: the end of a socket takes a moment.
            drop(old);
            wait_for_the_last(&last, stop)?;
            let Gateway { reader, writer, player } = Gateway::sign_in(&realm, how, stop, until)?;
            let account = Account { name: player.account.clone(), class7: player.class7 };
            let player = Arc::new(player);
            {
                let mut state = lock(&state);
                if state.turn != turn {
                    return Err(Ended::stopped());
                }
                let socket = Arc::downgrade(player.dialer.endpoint());
                state.sockets.retain(|socket| socket(false));
                state.sockets.push(Box::new(move |change| {
                    let socket = socket.upgrade();
                    if let Some(socket) = socket.as_ref().filter(|_| change) {
                        // The old address goes on if the system gives no new one.
                        let _ = socket.rebind(None);
                    }
                    socket.is_some()
                }));
                state.last = Arc::downgrade(&player);
                state.player = Some(Arc::clone(&player));
            }
            let reader = ChatIn { reader, frame: Vec::new(), _leaves: Leaves { state, player } };
            Ok((account, Line { reader: Box::new(reader), sender: Box::new(ChatOut(writer)), beat: REST }))
        })
    }

    fn characters(&self) -> Dial<Line> {
        let player = lock(&self.state).player.clone();
        Box::new(move |stop, until| {
            let player = player.ok_or_else(|| Ended::new(Reason::Closed, "nobody is signed in any more"))?;
            let (reader, writer) = player.open_realm(stop, until)?;
            let reader = Box::new(RealmIn { reader, frame: Vec::new() });
            Ok(Line { reader, sender: Box::new(RealmOut(writer)), beat: REST })
        })
    }

    fn game(&self, tables: Arc<RowTables>) -> Dial<(Features, Line)> {
        let join = {
            let mut state = lock(&self.state);
            let join = state.player.as_deref().and_then(Join::of);
            join.or_else(|| state.join.take())
        };
        let (translate, log) = (self.translate, Arc::clone(&self.log));
        Box::new(move |stop, until| {
            let Some(Join { endpoint, key, dialer }) = join else {
                return Err(Ended::new(Reason::NoEndpoint, "no game was joined"));
            };
            // First what can fail here: the server takes a ticket only once.
            let translator = translate(&tables, &log)?;
            let game = Game::open(endpoint, &key, &dialer, stop, until)?;
            let shared_stash = game.has_shared_stash();
            let Game { reader, writer, login, has_pages, mods } = game;
            let features = Features { pages: Arc::new(AtomicBool::new(has_pages)), mods, ..Features::default() };
            let from = Box::new(GameIn { reader, log: Arc::clone(&log) });
            let to = Box::new(GameOut(writer));
            let line = play::line(from, to, translator(login), features.clone(), shared_stash, log);
            Ok((features, line))
        })
    }

    fn network_changed(&self) {
        lock(&self.state).sockets.retain(|socket| socket(true));
    }

    fn forget(&self) {
        let (player, join) = {
            let mut state = lock(&self.state);
            state.turn += 1;
            (state.player.take(), state.join.take())
        };
        // Their sockets end here, without the lock.
        drop((player, join));
    }
}

#[cfg(test)]
#[path = "network_tests.rs"]
mod tests;
