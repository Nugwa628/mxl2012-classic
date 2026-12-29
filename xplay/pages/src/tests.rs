//! Against the server's own codec (`d2-mod`).
// SPDX-License-Identifier: AGPL-3.0-or-later

use d2_mod::net::builtin_wire::pages::{
    self as theirs, Decoded, MoveMsg, MoveResult, PageEntry, Request, Verdict, decode_request, encode_move, encode_move_done,
    encode_page, encode_welcome, layout_frames,
};
use proptest::prelude::*;
use xplay_core::abi::Reason;

use super::*;

fn page(id: u8) -> PageEntry {
    PageEntry { id, cols: 16, rows: 16, name: "Charms".into(), rects: vec![[0, 0, 10, 6]] }
}

fn layout(index: u8, total: u8, pages: &[PageEntry]) -> Vec<u8> {
    let mut out = vec![103, 0, index, total, pages.len() as u8];
    pages.iter().for_each(|p| out.extend(encode_page(p)));
    out
}

fn asked(seq: u32) -> MoveMsg {
    MoveMsg { seq, guid: 1000 + seq, slot: 6, x: 1, y: 2 }
}

fn welcomed(frames: u8) -> Vec<u8> {
    encode_welcome(Verdict::Accepted, frames, "1.0.0")
}

struct Game(PlayerPages);

impl Game {
    fn begun() -> Self {
        let mut game = Self(PlayerPages::default());
        let mut out = PagesOutput::default();
        game.0.begin(0, &mut out);
        assert_eq!((out.to_engine.len(), out.to_server.len()), (0, 1));
        game
    }

    fn ready() -> Self {
        let mut game = Self::begun();
        game.good(&welcomed(1));
        game.good(&layout(0, 1, &[page(6)]));
        game
    }

    fn server(&mut self, payload: &[u8]) -> Result<PagesOutput, Fault> {
        let mut out = PagesOutput::default();
        self.0.server_message(payload, 0, &mut out).map(|()| out)
    }

    /// The engine gets exactly these bytes.
    fn good(&mut self, payload: &[u8]) {
        let want = PagesOutput { to_engine: vec![payload.to_vec()], to_server: vec![] };
        assert_eq!(self.server(payload), Ok(want));
    }

    fn bad(&mut self, payload: &[u8]) {
        assert_eq!(self.server(payload).unwrap_err().reason, Reason::Protocol, "{payload:?}");
    }

    fn engine(&mut self, payload: &[u8], now_ms: u64) -> Option<PagesOutput> {
        let mut out = PagesOutput::default();
        self.0.engine_message(payload, now_ms, &mut out).then_some(out)
    }

    /// True: it went to the server. False: it was answered here with `RateLimited`.
    fn sent(&mut self, seq: u32, now_ms: u64) -> bool {
        let out = self.engine(&encode_move(&asked(seq)), now_ms).unwrap();
        let limited = encode_move_done(&asked(seq), MoveResult::RateLimited);
        let went = out.to_server == [encode_move(&asked(seq))] && out.to_engine.is_empty();
        assert!(went || (out.to_server.is_empty() && out.to_engine == [limited]));
        went
    }
}

#[test]
fn hello_is_the_servers_hello() {
    let mut out = PagesOutput::default();
    PlayerPages::default().begin(5, &mut out);
    assert_eq!(out.to_server, [theirs::encode_hello(theirs::PROTOCOL, env!("CARGO_PKG_VERSION"))]);
    assert_eq!(decode_request(&out.to_server[0]), Decoded::Request(Request::Hello(1)));
    assert_eq!(wire::hello("0123456789abcdefXYZ\n"), theirs::encode_hello(1, "0123456789abcdefXYZ\n"));
}

#[test]
fn a_whole_game() {
    let mut game = Game::ready();
    assert!(!game.0.refused());
    for seq in 1..=3 {
        assert!(game.sent(seq, 0));
    }
    // In any order, each with its own result.
    game.good(&encode_move_done(&asked(3), MoveResult::Denied));
    game.good(&encode_move_done(&asked(1), MoveResult::Swapped));
    game.bad(&encode_move_done(&asked(1), MoveResult::Swapped));
}

#[test]
fn the_frames_that_the_server_makes_pass() {
    let entries: Vec<_> =
        [5, 6].map(|id| encode_page(&PageEntry { rects: (0..16).map(|n| [n, 0, 1, 1]).collect(), ..page(id) })).into();
    let mut game = Game::begun();
    let frames = layout_frames(&entries);
    game.good(&welcomed(frames.len() as u8));
    frames.iter().for_each(|f| game.good(f));
    assert_eq!(game.0.phase, Phase::Ready);
}

#[test]
fn a_refusing_welcome_ends_in_no_charm_page() {
    let other_protocol = {
        let mut w = welcomed(1);
        w[2] = 2;
        w
    };
    for refusing in [encode_welcome(Verdict::NoStash, 0, "1"), encode_welcome(Verdict::ProtocolMismatch, 0, "1"), other_protocol]
    {
        let mut game = Game::begun();
        assert_eq!(game.server(&refusing), Ok(PagesOutput::default()));
        assert!(game.0.refused());
        let out = game.engine(&encode_move(&asked(1)), 0).unwrap();
        assert_eq!(out.to_engine, [encode_move_done(&asked(1), MoveResult::NotWelcome)]);
        assert!(out.to_server.is_empty());
        game.bad(&layout(0, 1, &[page(6)]));
    }
}

#[test]
fn nothing_comes_at_a_wrong_moment() {
    let mut off = Game(PlayerPages::default());
    off.bad(&welcomed(1));
    off.bad(&layout(0, 1, &[page(6)]));
    Game::begun().bad(&layout(0, 1, &[page(6)]));
    Game::begun().bad(&welcomed(0));
    Game::begun().bad(&encode_move_done(&asked(1), MoveResult::Moved));
    Game::ready().bad(&welcomed(1));
    Game::ready().bad(&layout(0, 1, &[page(6)]));
}

#[test]
fn layouts_come_in_order_and_without_a_gap() {
    let start = || {
        let mut game = Game::begun();
        game.good(&welcomed(2));
        game
    };
    for first in [layout(1, 2, &[page(6)]), layout(0, 1, &[page(6)]), layout(0, 3, &[page(6)])] {
        start().bad(&first);
    }
    for second in [layout(0, 2, &[page(5)]), layout(2, 2, &[page(5)]), layout(1, 2, &[page(6)])] {
        let mut game = start();
        game.good(&layout(0, 2, &[page(6)]));
        game.bad(&second);
    }
    let mut game = start();
    game.good(&layout(0, 2, &[page(6)]));
    game.good(&layout(1, 2, &[page(5)]));
}

#[test]
fn pages_that_no_server_has_are_refused() {
    let bad = [
        PageEntry { id: 4, ..page(6) },
        PageEntry { id: 7, ..page(6) },
        PageEntry { id: 255, ..page(6) },
        PageEntry { cols: 0, ..page(6) },
        PageEntry { cols: 17, ..page(6) },
        PageEntry { rows: 17, ..page(6) },
        PageEntry { name: String::new(), ..page(6) },
        PageEntry { name: "12345678901234567".into(), ..page(6) },
        PageEntry { name: "a\nb".into(), ..page(6) },
        PageEntry { rects: vec![[0, 0, 17, 1]], ..page(6) },
        PageEntry { rects: vec![[255, 0, 1, 1]], ..page(6) },
        PageEntry { rects: vec![[0, 16, 1, 1]], ..page(6) },
        PageEntry { rects: vec![[0, 0, 0, 1]], ..page(6) },
        PageEntry { cols: 10, rects: vec![[0, 0, 11, 1]], ..page(6) },
        PageEntry { rows: 6, rects: vec![[0, 6, 1, 1]], ..page(6) },
        PageEntry { rects: vec![[0, 0, 1, 1]; 17], ..page(6) },
    ];
    for entry in bad {
        let mut game = Game::begun();
        game.good(&welcomed(1));
        game.bad(&layout(0, 1, &[entry]));
    }
    let mut game = Game::begun();
    game.good(&welcomed(1));
    game.bad(&layout(0, 1, &[page(6), page(6)]));
}

#[test]
fn a_message_that_is_cut_or_longer_is_refused() {
    let mut game = Game::ready();
    assert!(game.sent(1, 0));
    for whole in [welcomed(1), layout(0, 1, &[page(5), page(6)]), encode_move_done(&asked(1), MoveResult::Moved)] {
        for len in 0..whole.len() {
            game.bad(&whole[..len]);
        }
        game.bad(&[&whole[..], &[0]].concat());
    }
    game.bad(&encode_move(&asked(1)));
    game.bad(&[0; 225]);
    let mut unknown_result = encode_move_done(&asked(1), MoveResult::Moved);
    unknown_result[10] = 8;
    game.bad(&unknown_result);
    game.bad(&encode_move_done(&MoveMsg { guid: 5, ..asked(1) }, MoveResult::Moved));
    let mut endless = welcomed(1);
    endless[6..].fill(b'a');
    Game::begun().bad(&endless);
}

#[test]
fn only_a_move_with_a_higher_number_is_taken() {
    let mut game = Game::ready();
    let whole = encode_move(&asked(5));
    for len in 0..whole.len() {
        assert_eq!(game.engine(&whole[..len], 0), None);
    }
    for no_move in [[&whole[..], &[0]].concat(), theirs::encode_hello(1, "1"), welcomed(1), encode_move(&asked(0))] {
        assert_eq!(game.engine(&no_move, 0), None);
    }
    assert!(game.sent(5, 0));
    assert_eq!(game.engine(&encode_move(&asked(5)), 0), None);
    assert_eq!(game.engine(&encode_move(&asked(4)), 0), None);
    assert!(game.sent(6, 0));
}

/// The Hello has used one of the eight.
#[test]
fn eight_at_once_and_eight_a_second() {
    let mut game = Game::ready();
    let mut seq = 0..;
    let mut sent =
        |game: &mut Game, now_ms, tries: usize| (0..tries).filter(|_| game.sent(seq.next().unwrap() + 1, now_ms)).count();
    assert_eq!(sent(&mut game, 0, 20), 7);
    assert_eq!(sent(&mut game, 124, 1), 0);
    assert_eq!(sent(&mut game, 125, 2), 1);
    assert_eq!(sent(&mut game, 1125, 20), 8);
    // A clock that goes back gives nothing.
    assert_eq!(sent(&mut game, 0, 1), 0);
    assert_eq!(sent(&mut game, 1125, 1), 0);
    assert_eq!(sent(&mut game, 1_000_000, 20), 8);
}

#[test]
fn at_most_64_wait_for_an_answer() {
    let mut game = Game::ready();
    for seq in 1..=64 {
        assert!(game.sent(seq, u64::from(seq) * 1000));
    }
    assert!(!game.sent(65, 100_000));
    game.good(&encode_move_done(&asked(7), MoveResult::Moved));
    assert!(game.sent(66, 100_000));
    assert!(!game.sent(67, 200_000));
}

#[test]
fn a_new_game_starts_from_nothing() {
    let mut game = Game::ready();
    assert!(game.sent(9, 0));
    game.0.reset();
    assert_eq!(game.0.phase, Phase::Off);
    game.0.begin(0, &mut PagesOutput::default());
    game.bad(&encode_move_done(&asked(9), MoveResult::Moved));
    let mut game = Game::ready();
    assert!(game.sent(1, 0));
}

proptest! {
    /// Whatever the server says: no panic, and every Move is answered once at most, exactly once if the server does it.
    #[test]
    fn every_move_has_one_answer(steps in prop::collection::vec((any::<bool>(), 0u64..400, 0usize..80), 1..400)) {
        let (mut game, mut now, mut seq) = (Game::ready(), 0, 0);
        let mut waiting: Vec<u32> = Vec::new();
        for (ask, wait, pick) in steps {
            now += wait;
            if ask {
                seq += 1;
                if game.sent(seq, now) {
                    waiting.push(seq);
                }
            } else if !waiting.is_empty() {
                let answered = waiting.remove(pick % waiting.len());
                game.good(&encode_move_done(&asked(answered), MoveResult::Moved));
                game.bad(&encode_move_done(&asked(answered), MoveResult::Moved));
            }
            prop_assert!(waiting.len() <= MOST_OPEN);
            prop_assert_eq!(game.0.open.len(), waiting.len());
        }
    }

    /// What passes here is a message to the server's codec too.
    #[test]
    fn random_messages_do_no_harm(id in prop::sample::select(vec![1u16, 2, 101, 102, 103, 104]), body in prop::collection::vec(0u8..20, 0..230)) {
        let payload = [&id.to_le_bytes()[..], &body].concat();
        let mut game = Game::begun();
        let taken = wire::from_server(&payload).is_some();
        let reader = || theirs::Reader::new(&body);
        let known = match id {
            101 => theirs::decode_welcome(reader()).is_some(),
            102 => theirs::decode_move_done(reader()).is_some(),
            103 => theirs::decode_layout(reader()).is_some(),
            _ => false,
        };
        prop_assert!(!taken || known);
        prop_assert!(taken || game.server(&payload).is_err());
    }
}
