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

/// Whether the name of a 0x59 message ends inside its 16 bytes.
pub fn player_name_ends(p: &[u8]) -> bool {
    p.get(6..22).is_some_and(|name| name.contains(&0))
}

/// Whether both names of a 0x5A message end inside their 16 bytes. The engine reads each to its end.
pub fn event_names_end(p: &[u8]) -> bool {
    [8..24, 24..40].into_iter().all(|name| p.get(name).is_some_and(|name| name.contains(&0)))
}

/// `p` with `new` written over the bytes from `at` on. `None` if it does not lie inside.
pub fn with(p: &[u8], at: usize, new: &[u8]) -> Option<Vec<u8>> {
    let mut out = p.to_vec();
    out.get_mut(at..at.checked_add(new.len())?)?.copy_from_slice(new);
    Some(out)
}
