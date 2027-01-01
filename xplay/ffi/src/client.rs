//! The client between `xp_open` and `xp_close`.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::time::Duration;

use xplay_core::abi::{CallError, Channel, LOGIN_CLASS7, LoginInfo, State, TableKind};
use xplay_core::rows::RowTables;
use xplay_core::translate::{ModChannel, Mods};
use xplay_net::SignIn;

use crate::channels::{Channels, Opening};
use crate::line::{Dial, Line, Threads};
use crate::log::Log;

/// For the threads at the end; `xp_close` and `xp_sign_out` promise 3 seconds.
const LEAVING: Duration = Duration::from_millis(2500);

/// What a game has besides the engine's own messages.
#[derive(Clone, Default)]
pub struct Features {
    /// It becomes false when the server refuses the page.
    pub pages: Arc<AtomicBool>,
    /// It becomes true with the first snapshot of the shared stash.
    pub shared_stash: Arc<AtomicBool>,
    pub mods: Mods,
}

/// Who signed in, and what the gateway grants them.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Account {
    pub name: String,
    pub class7: bool,
}

/// The realm. Each function returns at once; the connection is made by the thread that calls the [`Dial`].
pub trait Realm: Send + Sync {
    /// Gives the account too.
    fn sign_in(&self, how: SignIn) -> Dial<(Account, Line)>;
    /// The stream for characters and games, beside the chat server's.
    fn characters(&self) -> Dial<Line>;
    /// Takes the last good join.
    fn game(&self, tables: Arc<RowTables>) -> Dial<(Features, Line)>;
    fn network_changed(&self);
    /// Lets go of the player and of a join that nobody played.
    fn forget(&self);
    fn is_local_sp(&self) -> bool {
        false
    }
}

/// Something of one opening, with that opening's number.
type Of<T> = (u32, T);

/// An opening that was closed may come after the next one.
fn keep<T>(slot: &Mutex<Option<Of<T>>>, number: u32, new: T) {
    let mut slot = lock(slot);
    if slot.as_ref().is_none_or(|(last, _)| *last < number) {
        *slot = Some((number, new));
    }
}

pub struct Client {
    channels: Arc<Channels>,
    log: Arc<Log>,
    threads: Threads,
    realm: Box<dyn Realm>,
    tables: Mutex<Arc<RowTables>>,
    /// The account that signed in.
    login: Arc<Mutex<Option<Of<Account>>>>,
    /// Held from an opening until its thread is counted, so that an end misses none. True: this client has ended.
    starting: Mutex<bool>,
    features: Arc<Mutex<Option<Of<Features>>>>,
}

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(PoisonError::into_inner)
}

pub fn login_info(who: &Account) -> LoginInfo {
    let mut account = [0; 32];
    // The last byte stays zero.
    account.iter_mut().zip(who.name.bytes().take(31)).for_each(|(to, from)| *to = from);
    let reserved = if who.class7 { LOGIN_CLASS7 } else { 0 };
    LoginInfo { struct_size: size_of::<LoginInfo>() as u32, reserved, account }
}

impl Client {
    pub fn new(channels: Arc<Channels>, log: Arc<Log>, realm: Box<dyn Realm>) -> Self {
        Self {
            threads: Threads::new(Arc::clone(&channels), Arc::clone(&log)),
            channels,
            log,
            realm,
            tables: Mutex::default(),
            login: Arc::default(),
            starting: Mutex::default(),
            features: Arc::default(),
        }
    }

    fn start(&self, channel: Channel) -> Result<(MutexGuard<'_, bool>, Opening), CallError> {
        let starting = lock(&self.starting);
        if *starting {
            return Err(CallError::State);
        }
        let opening = self.channels.open(channel)?;
        Ok((starting, opening))
    }

    pub fn sign_in(&self, how: SignIn) -> Result<(), CallError> {
        let (_starting, opening) = self.start(Channel::Bnet)?;
        let dial = self.realm.sign_in(how);
        let login = Arc::clone(&self.login);
        self.threads.serve(
            opening,
            Box::new(move |stop, until| {
                let (who, line) = dial(stop, until)?;
                keep(&login, opening.number, who);
                Ok(line)
            }),
        );
        Ok(())
    }

    pub fn signed_in(&self) -> Option<Account> {
        let info = self.channels.info(Channel::Bnet);
        let login = lock(&self.login);
        let (_, login) = login.as_ref().filter(|(opened, _)| info.state == State::Open && info.opened == *opened)?;
        Some(login.clone())
    }

    /// Closes all channels; the next sign-in may come at once.
    pub fn sign_out(&self) {
        {
            let _starting = lock(&self.starting);
            self.channels.shut();
        }
        self.leave();
        self.channels.unshut();
    }

    pub fn set_table(&self, kind: TableKind, rows: Vec<u8>) -> Result<(), CallError> {
        if matches!(self.channels.info(Channel::Game).state, State::Opening | State::Open) {
            return Err(CallError::State);
        }
        if Arc::make_mut(&mut *lock(&self.tables)).set(kind, rows) { Ok(()) } else { Err(CallError::Argument) }
    }

    pub fn open_channel(&self, channel: Channel) -> Result<(), CallError> {
        if channel == Channel::Bnet {
            return Err(CallError::Argument);
        }
        let (_starting, opening) = self.start(channel)?;
        if channel == Channel::Realm {
            self.threads.serve(opening, self.realm.characters());
            return Ok(());
        }
        let dial = self.realm.game(Arc::clone(&lock(&self.tables)));
        let features = Arc::clone(&self.features);
        self.threads.serve(
            opening,
            Box::new(move |stop, until| {
                let (game, line) = dial(stop, until)?;
                keep(&features, opening.number, game);
                Ok(line)
            }),
        );
        Ok(())
    }

    /// The open game's features, and only of its opening.
    fn feature(&self, ask: impl FnOnce(&Features) -> bool) -> bool {
        let info = self.channels.info(Channel::Game);
        let features = lock(&self.features);
        let mine = features.as_ref().filter(|(opened, _)| info.state == State::Open && info.opened == *opened);
        mine.is_some_and(|(_, game)| ask(game))
    }

    pub fn has_pages(&self) -> bool {
        self.feature(|game| game.pages.load(Ordering::Acquire))
    }

    pub fn has_shared_stash(&self) -> bool {
        self.feature(|game| game.shared_stash.load(Ordering::Acquire))
    }

    pub fn has(&self, channel: ModChannel) -> bool {
        self.feature(|game| game.mods.has(channel))
    }

    pub fn close_channel(&self, channel: Channel) {
        self.channels.close(channel);
        if channel == Channel::Game && self.realm.is_local_sp() {
            let _ = self.threads.wait(Duration::from_secs(7));
            self.realm.forget();
        }
    }

    pub fn network_changed(&self) {
        self.realm.network_changed();
    }

    /// Closes everything for good. Nothing of this client runs any more, or the log says so.
    pub fn close(&self) {
        {
            let mut starting = lock(&self.starting);
            *starting = true;
            self.channels.shut();
        }
        self.leave();
    }

    fn leave(&self) {
        if self.realm.is_local_sp() {
            if !self.threads.wait(Duration::from_secs(7)) {
                self.log.line("a thread of the library is still busy and ends by itself");
            }
            self.realm.forget();
            return;
        }
        self.realm.forget();
        if !self.threads.wait(LEAVING) {
            self.log.line("a thread of the library is still busy and ends by itself");
        }
    }
}

#[cfg(test)]
#[path = "client_tests.rs"]
mod tests;
