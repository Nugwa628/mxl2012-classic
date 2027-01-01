//! The realm's servers inside a test, on loopback ports 24000 to 24999, spoken with the servers' own codecs.
//!
//! A test gives a server a function that runs once for each connection and goes through the handshake step by step, so it can
//! stop, lie or hang up at any step. What the function panics with fails the test when the server is finished.
// SPDX-License-Identifier: AGPL-3.0-or-later

mod gateway;
mod node;
mod pages;
mod relay;
#[cfg(test)]
mod tests;

pub use gateway::{Gate, Lobby, PASSWORD, SERVER_TOKEN, Server, choose_on_gateway, heroes};
pub use node::{FakeNode, GAME_ID, GAME_TOKEN, Offer, PAGES_ID, Seat, class7_grant, classic_grant, close};
pub use pages::CharmPages;
pub use relay::{Link, Relay};

use std::hash::{BuildHasher, RandomState};
use std::io;
use std::net::SocketAddr;
use std::sync::atomic::{AtomicU32, Ordering};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

/// Longer than any good step takes; a fake that waits longer ends with an error instead of hanging the test.
pub const PATIENCE: Duration = Duration::from_secs(20);

const PORTS: std::ops::Range<u16> = 24000..25000;

/// Binds to a free port of the range that tests may use.
pub fn on_free_port<T>(mut bind: impl FnMut(SocketAddr) -> io::Result<T>) -> T {
    static NEXT: AtomicU32 = AtomicU32::new(0);
    let first = std::process::id().wrapping_mul(37);
    for _ in PORTS {
        let step = first.wrapping_add(NEXT.fetch_add(1, Ordering::Relaxed));
        let port = PORTS.start + (step % u32::from(PORTS.end - PORTS.start)) as u16;
        match bind(([127, 0, 0, 1], port).into()) {
            Err(error) if error.kind() == io::ErrorKind::AddrInUse => {}
            bound => return bound.unwrap(),
        }
    }
    panic!("no free port");
}

/// Fresh bytes for nonces. Good enough for a test.
fn random<const N: usize>() -> [u8; N] {
    let mut out = [0; N];
    for (i, chunk) in out.chunks_mut(8).enumerate() {
        chunk.copy_from_slice(&RandomState::new().hash_one(i).to_le_bytes()[..chunk.len()]);
    }
    out
}

fn now_ms() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_millis() as u64
}
