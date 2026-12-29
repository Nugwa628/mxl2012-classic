//! The realm's connections over QUIC: finding and dialling the servers, the sign-in, and the saved login.
//!
//! Everything here blocks the thread that calls it. Whatever can wait takes a [`Stop`] and a deadline.
// SPDX-License-Identifier: AGPL-3.0-or-later

mod chat;
pub mod check;
mod dial;
mod ended;
mod frames;
mod game;
mod owner;
mod realm;
mod realm_stream;
mod session;
mod sign_in;
mod stop;
mod store;
#[cfg(test)]
mod testing;

pub use chat::{ChatReader, ChatWriter};
pub use dial::{Dialer, lookup};
pub use ended::Ended;
pub use game::{Game, GameReader, GameWriter, Login};
pub use owner::owner_proof;
pub use realm::{Realm, Trust};
pub use realm_stream::{Endpoint, Hero, RealmReader, RealmWriter};
pub use sign_in::{Gateway, Player, SeatKey, SignIn};
pub use stop::{OnStop, Stop};
pub use store::FileStore;

use std::sync::{Mutex, MutexGuard, PoisonError};

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(PoisonError::into_inner)
}
