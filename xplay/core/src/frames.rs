//! A list of whole frames in one buffer.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::fmt;

/// A frame that is empty or longer than its channel takes.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct BadLength(pub usize);

impl fmt::Display for BadLength {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "a frame of {} bytes", self.0)
    }
}

impl std::error::Error for BadLength {}

/// Frames in order, each of 1 to `limit` bytes. `clear` keeps the memory, so a loop allocates once.
#[derive(Clone, Debug)]
pub struct Frames {
    limit: usize,
    bytes: Vec<u8>,
    ends: Vec<usize>,
}

impl Frames {
    pub fn new(limit: usize) -> Self {
        Self { limit, bytes: Vec::new(), ends: Vec::new() }
    }

    /// Takes nothing on an error.
    pub fn push(&mut self, frame: &[u8]) -> Result<(), BadLength> {
        if frame.is_empty() || frame.len() > self.limit {
            return Err(BadLength(frame.len()));
        }
        self.bytes.extend_from_slice(frame);
        self.ends.push(self.bytes.len());
        Ok(())
    }

    pub fn iter(&self) -> impl Iterator<Item = &[u8]> {
        let starts = std::iter::once(0).chain(self.ends.iter().copied());
        starts.zip(self.ends.iter().copied()).filter_map(|(start, end)| self.bytes.get(start..end))
    }

    pub fn len(&self) -> usize {
        self.ends.len()
    }

    pub fn is_empty(&self) -> bool {
        self.ends.is_empty()
    }

    pub fn clear(&mut self) {
        self.bytes.clear();
        self.ends.clear();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn frames_keep_order_and_borders() {
        let mut frames = Frames::new(3);
        for frame in [&[1u8][..], &[2, 3, 4], &[5, 6]] {
            frames.push(frame).unwrap();
        }
        assert_eq!(frames.iter().collect::<Vec<_>>(), [&[1u8][..], &[2, 3, 4], &[5, 6]]);
        assert_eq!(frames.len(), 3);
        frames.clear();
        assert!(frames.is_empty() && frames.iter().next().is_none());
    }

    #[test]
    fn a_refused_frame_changes_nothing() {
        let mut frames = Frames::new(2);
        frames.push(&[9]).unwrap();
        assert_eq!(frames.push(&[]), Err(BadLength(0)));
        assert_eq!(frames.push(&[1, 2, 3]), Err(BadLength(3)));
        assert_eq!(frames.iter().collect::<Vec<_>>(), [&[9u8][..]]);
    }
}
