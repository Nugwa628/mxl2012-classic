// SPDX-License-Identifier: AGPL-3.0-or-later
use super::*;
use d2_mod::net::builtin_wire::stash_send::{Request, SendStatus, encode_reply, encode_request};
use xplay_core::abi::STASHSEND_CHANNEL;
use xplay_core::stash::SYNTHETIC_GUIDS;

fn sends(payload: &[u8]) -> Result<(), CallError> {
    let size = u16::try_from(payload.len()).unwrap().to_le_bytes();
    let frame = [&[0xEC][..], &STASHSEND_CHANNEL.to_le_bytes(), &size, payload].concat();
    engine_frame(Channel::Game, &frame)
}

#[test]
fn the_engine_sends_only_a_good_stash_send() {
    for tab in [0, 4, 255] {
        assert_eq!(sends(&encode_request(Request { guid: SYNTHETIC_GUIDS - 1, tab })), Ok(()), "{tab}");
    }
    let good = encode_request(Request { guid: 7, tab: 0 });
    let mut other_op = good.clone();
    other_op[0] = 2;
    let bad = [
        good[..5].to_vec(),
        [&good[..], &[0]].concat(),
        other_op,
        encode_request(Request { guid: 7, tab: 5 }),
        encode_request(Request { guid: 7, tab: 254 }),
        encode_request(Request { guid: SYNTHETIC_GUIDS, tab: 0 }),
        encode_request(Request { guid: u32::MAX, tab: 0 }),
    ];
    for payload in bad {
        assert_eq!(sends(&payload), Err(CallError::Refused), "{payload:?}");
    }
    assert_eq!(optional_mod(&[0xEC, 11, 0]), Some(ModChannel::StashSend));
}

#[test]
fn only_a_stash_send_reply_comes_from_the_server() {
    for status in SendStatus::ALL {
        let good = encode_reply(status, Request { guid: 7, tab: 255 });
        assert!(from_mod(ModChannel::StashSend, &good), "{status:?}");
        assert!(!from_mod(ModChannel::StashSend, &good[..good.len() - 1]));
        assert!(!from_mod(ModChannel::StashSend, &[&good[..], &[0]].concat()));
        assert!(!from_mod(ModChannel::PlayerPages, &good));
    }
    assert!(!from_mod(ModChannel::StashSend, &encode_request(Request { guid: 7, tab: 0 })));
}

#[test]
fn a_charm_page_move_never_names_a_shared_stash_item() {
    let moved = |guid: u32| {
        let payload = [&[2, 0, 1, 0, 0, 0][..], &guid.to_le_bytes(), &[0, 0, 0]].concat();
        let frame = [&[0xEC, 6, 0, 13, 0][..], &payload].concat();
        engine_frame(Channel::Game, &frame)
    };
    assert_eq!(moved(SYNTHETIC_GUIDS - 1), Ok(()));
    for guid in [SYNTHETIC_GUIDS, SYNTHETIC_GUIDS | 0x0001_0203, u32::MAX] {
        assert_eq!(moved(guid), Err(CallError::Refused), "{guid:#x}");
    }
}
