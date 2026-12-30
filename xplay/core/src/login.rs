//! What must not stay in memory or get into a log, like a password.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::fmt;
use std::sync::atomic::{Ordering, compiler_fence};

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

    fn wipe(&mut self) {
        self.0.fill(0);
        // The compiler must not find out that nobody reads the zeros.
        std::hint::black_box(self.0.as_mut_slice());
        compiler_fence(Ordering::SeqCst);
    }
}

impl Drop for Secret {
    fn drop(&mut self) {
        self.wipe();
    }
}

impl fmt::Debug for Secret {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("Secret")
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_secret_prints_nothing() {
        let text = format!("{:?} {:#?}", Secret::new(vec![0x41; 32]), Some(Secret::new(b"AAAA".to_vec())));
        assert!(text.contains("Secret") && !text.contains("65") && !text.contains("41") && !text.contains("AA"), "{text}");
    }

    #[test]
    fn a_secret_is_overwritten_at_its_end() {
        assert!(std::mem::needs_drop::<Secret>());
        let mut secret = Secret::new(vec![0x41; 32]);
        secret.wipe();
        assert_eq!(secret.expose(), [0; 32]);
    }
}
