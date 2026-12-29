//! The realm's connections over QUIC: finding and dialling the servers, the sign-in, and the saved login.
//!
//! Everything here blocks the thread that calls it. Whatever can wait takes a [`Stop`] and a deadline.
// SPDX-License-Identifier: AGPL-3.0-or-later

pub mod check;
mod dial;
mod ended;
mod realm;
mod stop;
mod store;
#[cfg(test)]
mod testing;

pub use dial::{Dialer, lookup};
pub use ended::Ended;
pub use realm::{Realm, Trust};
pub use stop::{OnStop, Stop};
pub use store::FileStore;

use std::sync::{Mutex, MutexGuard, PoisonError};

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(PoisonError::into_inner)
}
