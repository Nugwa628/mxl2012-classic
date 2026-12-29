//! Reads what the caller's pointers point to.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::ffi::c_char;
use std::ops::RangeInclusive;

use xplay_core::abi::CallError;
use xplay_core::login::Secret;

/// UTF-8 of an allowed length. Reads no byte behind the end of the text or behind the longest allowed one, and leaves no copy.
///
/// # Safety
/// `text` is null or good for reading up to its zero byte.
pub unsafe fn secret(text: *const c_char, length: RangeInclusive<usize>) -> Result<Secret, CallError> {
    if text.is_null() {
        return Err(CallError::Argument);
    }
    let mut bytes = Vec::with_capacity(length.end() + 1);
    let whole = loop {
        // SAFETY: every byte before this one is part of the text, so this one can be read too.
        let byte = unsafe { text.add(bytes.len()).cast::<u8>().read() };
        if byte == 0 || bytes.len() == *length.end() {
            break byte == 0;
        }
        bytes.push(byte);
    };
    let good = whole && bytes.len() >= *length.start() && std::str::from_utf8(&bytes).is_ok();
    let bytes = Secret::new(bytes);
    if good { Ok(bytes) } else { Err(CallError::Argument) }
}

/// As [`secret`], for what is none.
///
/// # Safety
/// As [`secret`].
pub unsafe fn text(text: *const c_char, length: RangeInclusive<usize>) -> Result<String, CallError> {
    // SAFETY: the caller's promise.
    let bytes = unsafe { secret(text, length) }?;
    std::str::from_utf8(bytes.expose()).map(str::to_owned).map_err(|_| CallError::Argument)
}

/// As [`text`]; null is no text.
///
/// # Safety
/// As [`secret`].
pub unsafe fn optional(pointer: *const c_char, length: RangeInclusive<usize>) -> Result<Option<String>, CallError> {
    if pointer.is_null() {
        return Ok(None);
    }
    // SAFETY: the caller's promise.
    unsafe { text(pointer, length) }.map(Some)
}

/// `size` bytes, of an allowed number.
///
/// # Safety
/// `bytes` is null or good for reading `size` bytes.
pub unsafe fn bytes<'a>(bytes: *const u8, size: u32, allowed: RangeInclusive<usize>) -> Result<&'a [u8], CallError> {
    let size = size as usize;
    if bytes.is_null() || !allowed.contains(&size) {
        return Err(CallError::Argument);
    }
    // SAFETY: not null, and this many bytes by the caller's promise.
    Ok(unsafe { std::slice::from_raw_parts(bytes, size) })
}

/// As [`bytes`], copied.
///
/// # Safety
/// As [`bytes`].
pub unsafe fn secret_bytes(pointer: *const u8, size: u32, allowed: RangeInclusive<usize>) -> Result<Secret, CallError> {
    // SAFETY: the caller's promise.
    unsafe { bytes(pointer, size, allowed) }.map(|bytes| Secret::new(bytes.to_vec()))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn read(bytes: &[u8], length: RangeInclusive<usize>) -> Result<String, CallError> {
        // The size on the heap is exact, so that a sanitizer sees one byte too many.
        let exact: Box<[u8]> = bytes.into();
        // SAFETY: each text here ends, or is longer than allowed.
        unsafe { text(exact.as_ptr().cast(), length) }
    }

    #[test]
    fn texts_have_an_end_a_length_and_an_encoding() {
        assert_eq!(read(b"abc\0", 1..=3).as_deref(), Ok("abc"));
        assert_eq!(read("ä\0".as_bytes(), 1..=2).as_deref(), Ok("ä"));
        assert_eq!(read(b"\0", 0..=3).as_deref(), Ok(""));
        for (bytes, length) in
            [(&b"abcd"[..], 1..=3), (b"\0", 1..=3), (b"\xFF\0", 1..=3), (b"\xED\xA0\x80\0", 1..=3), (b"\xC3\0", 1..=3)]
        {
            assert_eq!(read(bytes, length), Err(CallError::Argument), "{bytes:?}");
        }
        // SAFETY: null is allowed.
        unsafe {
            assert_eq!(text(std::ptr::null(), 0..=3), Err(CallError::Argument));
            assert_eq!(optional(std::ptr::null(), 0..=3), Ok(None));
            assert_eq!(bytes(std::ptr::null(), 1, 1..=3), Err(CallError::Argument));
            assert_eq!(bytes(b"abcd".as_ptr(), 4, 1..=3), Err(CallError::Argument));
            assert_eq!(bytes(b"abcd".as_ptr(), 2, 1..=3), Ok(&b"ab"[..]));
        }
    }
}
