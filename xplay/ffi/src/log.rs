//! The newest lines for the game's log. They outlive the client, so that a failed `xp_open` can be read about.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::VecDeque;
use std::sync::{Mutex, MutexGuard, PoisonError};

use xplay_core::abi::CallError;

use crate::channels::Received;

const LINES: usize = 256;
const LONGEST: usize = 400;

#[derive(Default)]
pub struct Log(Mutex<VecDeque<String>>);

impl Log {
    fn lock(&self) -> MutexGuard<'_, VecDeque<String>> {
        self.0.lock().unwrap_or_else(PoisonError::into_inner)
    }

    /// One line, whatever is in it; a zero byte would end it early in C.
    pub fn line(&self, text: &str) {
        let line = text.chars().take(LONGEST).map(|c| if c.is_control() { ' ' } else { c }).collect();
        let mut lines = self.lock();
        if lines.len() >= LINES {
            lines.pop_front();
        }
        lines.push_back(line);
    }

    /// The oldest line with a zero byte; the size is without it. One that does not fit stays.
    pub fn next(&self, buffer: &mut [u8]) -> Received {
        let mut lines = self.lock();
        let Some(line) = lines.front() else { return (0, Err(CallError::Empty)) };
        let size = line.len();
        let Some((room, end)) = buffer.get_mut(..=size).and_then(|room| room.split_last_mut().map(|(end, room)| (room, end)))
        else {
            return (size, Err(CallError::Space));
        };
        room.copy_from_slice(line.as_bytes());
        *end = 0;
        lines.pop_front();
        (size, Ok(()))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_line_needs_room_for_its_zero() {
        let log = Log::default();
        let mut buffer = [b'x'; 8];
        assert_eq!(log.next(&mut buffer), (0, Err(CallError::Empty)));
        log.line("a\n\0b");
        assert_eq!(log.next(&mut buffer[..4]), (4, Err(CallError::Space)));
        assert_eq!(log.next(&mut []), (4, Err(CallError::Space)));
        assert_eq!(log.next(&mut buffer[..5]), (4, Ok(())));
        assert_eq!(&buffer, b"a  b\0xxx");
        assert_eq!(log.next(&mut buffer), (0, Err(CallError::Empty)));
    }

    #[test]
    fn the_newest_lines_stay() {
        let log = Log::default();
        (0..=LINES).for_each(|n| log.line(&format!("line {n}")));
        let mut buffer = [0; 16];
        assert_eq!(log.next(&mut buffer), (6, Ok(())));
        assert_eq!(&buffer[..7], b"line 1\0");
        log.line(&"ä".repeat(1000));
        assert_eq!(log.lock().back().unwrap().chars().count(), LONGEST);
    }
}
