//! How a player proves who they are, and where the login is kept. `net` uses the traits; ffi and the rig give the parts.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::fmt;
use std::sync::atomic::{Ordering, compiler_fence};

use crate::abi::Reason;

/// Bytes that are overwritten when dropped and never printed.
#[derive(Clone, PartialEq, Eq)]
pub struct Secret(Vec<u8>);

impl Secret {
    /// Takes the bytes over; a `Vec` that grew before may have left older copies, so make it in one piece.
    pub fn new(bytes: Vec<u8>) -> Self {
        Self(bytes)
    }

    pub fn expose(&self) -> &[u8] {
        &self.0
    }
}

impl Drop for Secret {
    fn drop(&mut self) {
        self.0.fill(0);
        // The compiler must not find out that nobody reads the zeros.
        std::hint::black_box(self.0.as_mut_slice());
        compiler_fence(Ordering::SeqCst);
    }
}

impl fmt::Debug for Secret {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("Secret")
    }
}

/// Which connection a proof is for. The two are never mixed up: each has its own wire form.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum ProofPurpose {
    /// 0xE6 at the gateway.
    Gateway,
    /// 0xED at the game server.
    GameServer,
}

/// What a proof is bound to: the server's fresh nonce and this connection's TLS exporter.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ProofBinding {
    pub purpose: ProofPurpose,
    pub nonce: [u8; 32],
    pub exporter: [u8; 32],
}

/// The parts of an owner's proof, as `d2-bnet` and `d2-gs` take them.
#[derive(Clone, Debug)]
pub struct OwnerProofParts {
    pub token: Secret,
    pub proof: Secret,
    pub machine_hash: [u8; 20],
}

/// The owner's D2R file, or the rig's made-up proof. It may take a second: never call it with a lock held.
pub trait OwnerProof: Send + Sync {
    /// `Reason::OwnerFileBroken` when the file can't give one.
    fn prove(&self, binding: &ProofBinding) -> Result<OwnerProofParts, Reason>;
}

/// The login of this device for one realm: its Ed25519 key and who it belongs to.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct SavedLogin {
    pub account: String,
    /// `PRINCIPAL_*` and `SIGN_IN_*` of [`crate::abi`].
    pub principal: u32,
    pub method: u32,
    pub device_key: Secret,
}

/// Which of the two logins a store can hold. They are apart so that a refused code never costs an older login.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Slot {
    /// The one that signs in.
    Current,
    /// A new key whose code is on its way: it stays until the realm says whether it knows the key. Its account can be empty.
    Pending,
}

/// Where [`SavedLogin`] is kept: files in `data_dir`, for this user only. Signing out forgets both slots.
pub trait LoginStore: Send + Sync {
    /// `None` without one; a broken file is `Reason::Storage` and is left as it is.
    fn load(&self, slot: Slot) -> Result<Option<SavedLogin>, Reason>;
    /// All or nothing, and on the disk when it returns. Called before the code is redeemed, so a used code never loses its key.
    fn save(&self, slot: Slot, login: &SavedLogin) -> Result<(), Reason>;
    /// Good also without one.
    fn forget(&self, slot: Slot) -> Result<(), Reason>;
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_secret_prints_nothing() {
        let login = SavedLogin { account: "a".into(), principal: 1, method: 3, device_key: Secret::new(vec![0x41; 32]) };
        let text = format!("{login:?}");
        assert!(text.contains("Secret") && !text.contains("65") && !text.contains("41"), "{text}");
    }
}
