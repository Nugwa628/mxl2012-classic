//! The C functions of `xplay/include/d2_xplay_client.h`. Lane net. The only crate with `unsafe`.
// SPDX-License-Identifier: AGPL-3.0-or-later

mod tables;

use std::ffi::c_void;
use std::panic::{AssertUnwindSafe, catch_unwind};

use xplay_core::abi::{CallError, SIGN_IN_INVITE, SIGN_IN_LINK_CODE, SIGN_IN_OWNER_FILE, SIGN_IN_SAVED};

/// Runs a call; a panic never gets out.
fn call(f: impl FnOnce() -> Result<(), CallError>) -> i32 {
    match catch_unwind(AssertUnwindSafe(f)) {
        Ok(Ok(())) => 0,
        Ok(Err(error)) => error.code(),
        Err(_) => CallError::Internal.code(),
    }
}

/// Bit n for method n. The owner's file is in it only where the library can use one.
#[unsafe(no_mangle)]
pub extern "C" fn xp_sign_in_methods() -> u32 {
    let owner = if cfg!(any(feature = "owner-file", feature = "rig-proof")) { 1 << SIGN_IN_OWNER_FILE } else { 0 };
    1 << SIGN_IN_SAVED | 1 << SIGN_IN_INVITE | 1 << SIGN_IN_LINK_CODE | owner
}

/// # Safety
/// `rows` is null or good for reading `row_size * row_count` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn xp_set_tables(kind: u32, row_size: u32, row_count: u32, rows: *const c_void) -> i32 {
    call(|| {
        // SAFETY: the caller's promise.
        unsafe { tables::copy(kind, row_size, row_count, rows) }?;
        // There is no client yet: xp_open comes with the threads.
        Err(CallError::State)
    })
}

#[cfg(test)]
mod tests {
    use xplay_core::abi::Reason;
    use xplay_core::login::Secret;

    use super::*;

    #[test]
    fn the_owners_file_is_offered_where_it_can_be_used() {
        let made_up = Secret::new(b"RIGP".to_vec());
        let refused = matches!(xplay_net::owner_proof(&made_up, None, None), Err(ended) if ended.reason == Reason::NotAllowed);
        assert_eq!(xp_sign_in_methods() & 1 << SIGN_IN_OWNER_FILE == 0, refused);
    }
}
