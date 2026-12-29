//! The messages of `d2-mod/src/net/builtin_wire/pages.rs`, as far as they are looked at here. The tests compare both.
// SPDX-License-Identifier: AGPL-3.0-or-later

use xplay_core::abi::PAGES_MAX_PAYLOAD;

pub const PROTOCOL: u16 = 1;
const HELLO: u16 = 1;
const MOVE: u16 = 2;
const WELCOME: u16 = 101;
const MOVE_DONE: u16 = 102;
const LAYOUT: u16 = 103;
const VERSION_LEN: usize = 16;
/// The server takes no other extra pages, and none larger, from its configuration.
const PAGES: std::ops::RangeInclusive<u8> = 5..=6;
const EDGE: u8 = 16;
const MOST_RECTS: u8 = 16;
const LONGEST_NAME: usize = 16;

pub struct Welcome {
    pub protocol: u16,
    pub verdict: u8,
    pub layout_frames: u8,
}

pub struct Layout {
    pub index: u8,
    pub total: u8,
    /// Bit n for page n.
    pub pages: u8,
}

pub enum Message {
    Welcome(Welcome),
    MoveDone { seq: u32, guid: u32 },
    Layout(Layout),
}

struct Reader<'a>(&'a [u8]);

impl<'a> Reader<'a> {
    fn array<const N: usize>(&mut self) -> Option<[u8; N]> {
        let (head, rest) = self.0.split_first_chunk()?;
        self.0 = rest;
        Some(*head)
    }

    fn u8(&mut self) -> Option<u8> {
        self.array().map(|[b]| b)
    }

    fn u16(&mut self) -> Option<u16> {
        self.array().map(u16::from_le_bytes)
    }

    fn u32(&mut self) -> Option<u32> {
        self.array().map(u32::from_le_bytes)
    }

    fn bytes(&mut self, len: usize) -> Option<&'a [u8]> {
        let (head, rest) = self.0.split_at_checked(len)?;
        self.0 = rest;
        Some(head)
    }
}

fn printable(text: &[u8]) -> bool {
    text.iter().all(|b| (0x20..0x7F).contains(b))
}

/// `None`: not whole, longer than it says, or values that the server never sends.
pub fn from_server(payload: &[u8]) -> Option<Message> {
    if payload.len() > PAGES_MAX_PAYLOAD {
        return None;
    }
    let mut r = Reader(payload);
    let message = match r.u16()? {
        WELCOME => {
            let welcome = Welcome { protocol: r.u16()?, verdict: r.u8().filter(|v| *v <= 2)?, layout_frames: r.u8()? };
            let version = r.bytes(VERSION_LEN)?;
            printable(version.get(..version.iter().position(|b| *b == 0)?)?).then_some(Message::Welcome(welcome))?
        }
        MOVE_DONE => {
            let (seq, guid) = (r.u32()?, r.u32()?);
            r.u8().filter(|result| matches!(result, 0..=7 | 9))?;
            r.bytes(3)?;
            Message::MoveDone { seq, guid }
        }
        LAYOUT => {
            let (index, total, count) = (r.u8()?, r.u8()?, r.u8()?);
            let mut pages = 0;
            for _ in 0..count {
                let bit = 1u8 << page(&mut r)?;
                if pages & bit != 0 {
                    return None;
                }
                pages |= bit;
            }
            Message::Layout(Layout { index, total, pages })
        }
        _ => return None,
    };
    r.0.is_empty().then_some(message)
}

/// One entry of a Layout; gives the page's number.
fn page(r: &mut Reader<'_>) -> Option<u8> {
    let id = r.u8().filter(|id| PAGES.contains(id))?;
    let mut edge = || r.u8().filter(|n| (1..=EDGE).contains(n));
    let (cols, rows) = (edge()?, edge()?);
    let name_len = usize::from(r.u8()?);
    r.bytes(name_len).filter(|name| (1..=LONGEST_NAME).contains(&name.len()) && printable(name))?;
    for _ in 0..r.u8().filter(|n| *n <= MOST_RECTS)? {
        let [x, y, w, h] = r.array()?;
        let inside = |at: u8, size: u8, edge: u8| size > 0 && at.checked_add(size).is_some_and(|end| end <= edge);
        (inside(x, w, cols) && inside(y, h, rows)).then_some(())?;
    }
    Some(id)
}

/// `version`: at most 15 printable bytes.
pub fn hello(version: &str) -> Vec<u8> {
    let text = version.bytes().filter(|b| printable(&[*b])).take(VERSION_LEN - 1);
    let field = text.chain(std::iter::repeat(0)).take(VERSION_LEN);
    HELLO.to_le_bytes().into_iter().chain(PROTOCOL.to_le_bytes()).chain(field).collect()
}

/// A Move of the engine.
pub struct Move {
    pub seq: u32,
    pub guid: u32,
    to: [u8; 3],
}

impl Move {
    pub fn read(payload: &[u8]) -> Option<Self> {
        let mut r = Reader(payload);
        r.u16().filter(|id| *id == MOVE)?;
        let asked = Self { seq: r.u32()?, guid: r.u32()?, to: r.array()? };
        r.0.is_empty().then_some(asked)
    }

    /// The answer that the server would give.
    pub fn done(&self, result: u8) -> Vec<u8> {
        let mut out = MOVE_DONE.to_le_bytes().to_vec();
        out.extend(self.seq.to_le_bytes());
        out.extend(self.guid.to_le_bytes());
        out.push(result);
        out.extend(self.to);
        out
    }
}
