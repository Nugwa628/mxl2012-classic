//! Reading and changing numbers inside a message whose length was checked. All little-endian.
// SPDX-License-Identifier: AGPL-3.0-or-later

pub fn u8_at(p: &[u8], at: usize) -> Option<u8> {
    p.get(at).copied()
}

pub fn u16_at(p: &[u8], at: usize) -> Option<u16> {
    Some(u16::from_le_bytes(*p.get(at..)?.first_chunk()?))
}

pub fn u32_at(p: &[u8], at: usize) -> Option<u32> {
    Some(u32::from_le_bytes(*p.get(at..)?.first_chunk()?))
}

/// `p` with `new` written over the bytes from `at` on. `None` if it does not lie inside.
pub fn with(p: &[u8], at: usize, new: &[u8]) -> Option<Vec<u8>> {
    let mut out = p.to_vec();
    out.get_mut(at..at.checked_add(new.len())?)?.copy_from_slice(new);
    Some(out)
}
