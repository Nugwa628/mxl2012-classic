//! The client between `xp_open` and `xp_close`.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::time::Duration;

use xplay_core::abi::{CallError, Channel, LoginInfo, Reason, State, TableKind};
use xplay_core::login::{LoginStore, SavedLogin, Secret, Slot};
use xplay_core::rows::RowTables;

use crate::channels::{Channels, Opening};
use crate::line::{Dial, Line, Threads};
use crate::log::Log;

/// For the threads at the end; `xp_close` and `xp_sign_out` promise 3 seconds.
const LEAVING: Duration = Duration::from_millis(2500);

/// `xp_sign_in_request`, checked.
pub enum SignIn {
    Saved,
    Invite { code: Secret, account: String, label: String },
    LinkCode { code: Secret, label: String },
    Owner { account: String, password: Secret, file: OwnerFile },
}

pub struct OwnerFile {
    pub bytes: Secret,
    pub machine: Option<String>,
    pub volume: Option<String>,
}

/// Who is signed in, with `PRINCIPAL_*` and `SIGN_IN_*`.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Login {
    pub principal: u32,
    pub method: u32,
    pub account: String,
}

/// The realm. Each function returns at once; the connection is made by the thread that calls the [`Dial`].
pub trait Realm: Send + Sync {
    fn sign_in(&self, how: SignIn, store: Arc<dyn LoginStore>) -> Dial<(Login, Line)>;
    /// The stream for characters and games, beside the chat server's.
    fn characters(&self) -> Dial<Line>;
    /// Takes the last good join. The flag says whether the server has the charm page.
    fn game(&self, tables: Arc<RowTables>) -> Dial<(Arc<AtomicBool>, Line)>;
    fn network_changed(&self);
    /// Lets go of the player and of a join that nobody played.
    fn forget(&self);
}

/// How many there were.
#[derive(Clone, Copy, Default, PartialEq, Eq)]
struct Turns {
    sign_ins: u32,
    sign_outs: u32,
}

/// The login's files for one sign-in, which may end late. It can't save any more once the player has signed out, and what the next
/// sign-in saved is not its to remove.
struct Until {
    store: Arc<dyn LoginStore>,
    turns: Arc<Mutex<Turns>>,
    mine: Turns,
}

impl LoginStore for Until {
    fn load(&self, slot: Slot) -> Result<Option<SavedLogin>, Reason> {
        self.store.load(slot)
    }

    fn save(&self, slot: Slot, login: &SavedLogin) -> Result<(), Reason> {
        let turns = lock(&self.turns);
        if turns.sign_outs != self.mine.sign_outs { Err(Reason::Storage) } else { self.store.save(slot, login) }
    }

    fn forget(&self, slot: Slot) -> Result<(), Reason> {
        let turns = lock(&self.turns);
        if *turns != self.mine { Err(Reason::Storage) } else { self.store.forget(slot) }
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
    store: Arc<dyn LoginStore>,
    tables: Mutex<Arc<RowTables>>,
    login: Arc<Mutex<Option<Of<Login>>>>,
    turns: Arc<Mutex<Turns>>,
    /// Held from an opening until its thread is counted, so that an end misses none. True: this client has ended.
    starting: Mutex<bool>,
    pages: Arc<Mutex<Option<Of<Arc<AtomicBool>>>>>,
}

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(PoisonError::into_inner)
}

pub fn login_info(login: &Login) -> LoginInfo {
    let mut account = [0; 32];
    // The last byte stays zero.
    account.iter_mut().zip(login.account.bytes().take(31)).for_each(|(to, from)| *to = from);
    let struct_size = size_of::<LoginInfo>() as u32;
    LoginInfo { struct_size, principal: login.principal, method: login.method, reserved: 0, account }
}

impl Client {
    pub fn new(channels: Arc<Channels>, log: Arc<Log>, realm: Box<dyn Realm>, store: Arc<dyn LoginStore>) -> Self {
        Self {
            threads: Threads::new(Arc::clone(&channels), Arc::clone(&log)),
            channels,
            log,
            realm,
            store,
            tables: Mutex::default(),
            login: Arc::default(),
            turns: Arc::default(),
            starting: Mutex::default(),
            pages: Arc::default(),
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
        let mine = {
            let mut turns = lock(&self.turns);
            turns.sign_ins += 1;
            *turns
        };
        let store = Until { store: Arc::clone(&self.store), turns: Arc::clone(&self.turns), mine };
        let dial = self.realm.sign_in(how, Arc::new(store));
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

    pub fn signed_in(&self) -> Option<Login> {
        let info = self.channels.info(Channel::Bnet);
        let login = lock(&self.login);
        let (_, login) = login.as_ref().filter(|(opened, _)| info.state == State::Open && info.opened == *opened)?;
        Some(login.clone())
    }

    pub fn saved_login(&self) -> Option<Login> {
        match self.store.load(Slot::Current) {
            Ok(login) => login.map(|SavedLogin { account, principal, method, .. }| Login { principal, method, account }),
            Err(reason) => {
                self.log.line(&format!("the saved login can't be read ({reason:?}): is the folder closed to others?"));
                None
            }
        }
    }

    pub fn sign_out(&self) -> Result<(), CallError> {
        {
            let _starting = lock(&self.starting);
            self.channels.shut();
            // Waits for a save that is under way.
            lock(&self.turns).sign_outs += 1;
        }
        // Both, even if the first one fails.
        let forgotten = [Slot::Pending, Slot::Current].map(|slot| self.store.forget(slot));
        self.leave();
        self.channels.unshut();
        if forgotten.iter().any(Result::is_err) {
            self.log.line("the saved login could not be removed");
            return Err(CallError::Internal);
        }
        Ok(())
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
        let pages = Arc::clone(&self.pages);
        self.threads.serve(
            opening,
            Box::new(move |stop, until| {
                let (has_pages, line) = dial(stop, until)?;
                keep(&pages, opening.number, has_pages);
                Ok(line)
            }),
        );
        Ok(())
    }

    pub fn has_pages(&self) -> bool {
        let info = self.channels.info(Channel::Game);
        let pages = lock(&self.pages);
        let mine = pages.as_ref().filter(|(opened, _)| info.state == State::Open && info.opened == *opened);
        mine.is_some_and(|(_, has_pages)| has_pages.load(Ordering::Acquire))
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
        self.realm.forget();
        if !self.threads.wait(LEAVING) {
            self.log.line("a thread of the library is still busy and ends by itself");
        }
    }
}

#[cfg(test)]
#[path = "client_tests.rs"]
mod tests;
