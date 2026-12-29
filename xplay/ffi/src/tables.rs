//! Copies what `xp_set_tables` was given.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::ffi::c_void;

use xplay_core::abi::{CallError, TableKind};
use xplay_core::rows::checked_size;

/// # Safety
/// `rows` is null or good for reading `row_size * row_count` bytes.
pub unsafe fn copy(kind: u32, row_size: u32, row_count: u32, rows: *const c_void) -> Result<(TableKind, Vec<u8>), CallError> {
    let (kind, bytes) = checked_size(kind, row_size, row_count).ok_or(CallError::Argument)?;
    if rows.is_null() {
        return Err(CallError::Argument);
    }
    // SAFETY: not null, and this many bytes by the caller's promise; bytes need no alignment.
    Ok((kind, unsafe { std::slice::from_raw_parts(rows.cast::<u8>(), bytes) }.to_vec()))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rows_are_copied_from_any_address() {
        let mut bytes = [9u8, 1, 2, 3, 4];
        // SAFETY: two rows of two bytes.
        let copied = unsafe { copy(2, 2, 2, bytes.as_ptr().add(1).cast()) };
        bytes.fill(0);
        assert_eq!(copied, Ok((TableKind::Skills, vec![1, 2, 3, 4])));
    }

    #[test]
    fn hostile_numbers_are_refused_before_a_row_is_read() {
        let nowhere = std::ptr::dangling::<c_void>();
        for (kind, row_size, rows) in [(0, 1, 1), (11, 1, 1), (1, 11, 1), (1, 12, 0), (1, 12, 65537), (1, u32::MAX, u32::MAX)] {
            // SAFETY: refused before the pointer is used.
            assert_eq!(unsafe { copy(kind, row_size, rows, nowhere) }, Err(CallError::Argument));
        }
        // SAFETY: null is allowed.
        assert_eq!(unsafe { copy(2, 2, 2, std::ptr::null()) }, Err(CallError::Argument));
    }
}
