//! The server's side of the charm page.
// SPDX-License-Identifier: AGPL-3.0-or-later

use d2_mod::net::builtin_wire::pages::{
    Decoded, MSG_LAYOUT, MoveResult, PageEntry, Request, Verdict, decode_request, encode_move_done, encode_page, encode_welcome,
};

/// Answers like the realm: one page of 10 by 6 charms on page 6.
#[derive(Clone, Copy, Debug)]
pub struct CharmPages {
    pub verdict: Verdict,
    pub result: MoveResult,
}

impl Default for CharmPages {
    fn default() -> Self {
        Self { verdict: Verdict::Accepted, result: MoveResult::Moved }
    }
}

impl CharmPages {
    /// The payloads that answer one of the client's.
    pub fn answer(&self, payload: &[u8]) -> Vec<Vec<u8>> {
        match decode_request(payload) {
            Decoded::Request(Request::Hello(_)) if self.verdict == Verdict::Accepted => {
                vec![encode_welcome(self.verdict, 1, "0.1.0"), layout()]
            }
            Decoded::Request(Request::Hello(_)) => vec![encode_welcome(self.verdict, 0, "0.1.0")],
            Decoded::Request(Request::Move(asked)) => vec![encode_move_done(&asked, self.result)],
            _ => Vec::new(),
        }
    }
}

fn layout() -> Vec<u8> {
    let page = PageEntry { id: 6, cols: 16, rows: 16, name: "Charms".into(), rects: vec![[0, 0, 10, 6]] };
    let mut out = MSG_LAYOUT.to_le_bytes().to_vec();
    out.extend_from_slice(&[0, 1, 1]);
    out.extend(encode_page(&page));
    out
}
