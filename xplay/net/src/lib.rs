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

#[cfg(feature = "fuzz-hooks")]
pub mod fuzz_hooks {
    //! Opt-in fuzzing hooks exposing real internal framing and mod-handshake helpers.
    use d2_gs::d2r::{ModHandshake, ModManifest, Profile};

    use crate::{Ended, game};

    /// The exact D2RX profile negotiated by `xplay-net`.
    pub const REALM_PROFILE: Profile = game::PROFILE;

    /// Measures the next S2C game frame using `xplay-net`'s real two-pass framing check.
    pub fn measure_game_frame(bytes: &[u8]) -> Result<Option<usize>, Ended> {
        game::measure(bytes)
    }

    /// Single-pass S2C game frame length measurement (`game::measure_first`).
    pub fn measure_first_game_frame(bytes: &[u8]) -> Result<Option<usize>, Ended> {
        game::measure_first(bytes)
    }

    /// Builds `xplay-net`'s real `0xEA` mod handshake answer and negotiated `(wide_states, pages)` channels.
    pub fn answer_mod_manifest(manifest: &ModManifest) -> (ModHandshake, Option<u16>, Option<u16>) {
        game::answer_mods(manifest)
    }
}

use std::sync::{Mutex, MutexGuard, PoisonError};

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(PoisonError::into_inner)
}
