//! The C functions of `xplay/include/d2_xplay_client.h`. Lane net. The only crate with `unsafe`.
// SPDX-License-Identifier: AGPL-3.0-or-later

mod tables;

use std::ffi::c_void;
use std::panic::{AssertUnwindSafe, catch_unwind};

use xplay_core::abi::{CallError, SIGN_IN_INVITE, SIGN_IN_LINK_CODE, SIGN_IN_SAVED};

/// Runs a call; a panic never gets out.
fn call(f: impl FnOnce() -> Result<(), CallError>) -> i32 {
    match catch_unwind(AssertUnwindSafe(f)) {
        Ok(Ok(())) => 0,
        Ok(Err(error)) => error.code(),
        Err(_) => CallError::Internal.code(),
    }
}

/// Bit n for method n. The owner's file is not in it: the code that reads one is not in the library.
#[unsafe(no_mangle)]
pub extern "C" fn xp_sign_in_methods() -> u32 {
    1 << SIGN_IN_SAVED | 1 << SIGN_IN_INVITE | 1 << SIGN_IN_LINK_CODE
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
