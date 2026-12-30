// SPDX-License-Identifier: AGPL-3.0-or-later
use super::*;
use proptest::prelude::*;
use xplay_world::rules::{Rule, client_rule};

fn cat(parts: &[&[u8]]) -> Vec<u8> {
    parts.concat()
}

fn realm(mut frame: Vec<u8>) -> Option<(Pass, Vec<u8>)> {
    let pass = realm_frame(&mut frame).ok()?;
    Some((pass, frame))
}

fn bnet_bytes(id: u8, body: &[u8]) -> Vec<u8> {
    let size = u16::try_from(body.len() + 4).unwrap().to_le_bytes();
    cat(&[&[0xFF, id], &size, body])
}

fn bnet(id: u8, body: &[u8]) -> Option<(Pass, Vec<u8>)> {
    let mut frame = bnet_bytes(id, body);
    let pass = bnet_frame(&mut frame).ok()?;
    assert_eq!(bnet_id(&frame), Some(id), "the size fits what is left");
    Some((pass, frame.split_off(4)))
}

fn text(n: usize) -> Vec<u8> {
    let mut text = vec![b'a'; n];
    text.push(0);
    text
}

fn unchanged(result: Option<(Pass, Vec<u8>)>, input: &[u8]) -> bool {
    result.is_some_and(|(pass, out)| pass == Pass::Hand && out == input)
}

#[test]
fn realm_messages_need_their_numbers() {
    let least = [
        (0x01, 4),
        (0x02, 4),
        (0x03, 10),
        (0x04, 18),
        (0x07, 4),
        (0x0A, 6),
        (0x0B, 4),
        (0x0C, 4),
        (0x0D, 4),
        (0x0F, 4),
        (0x10, 16),
        (0x14, 4),
        (0x18, 4),
    ];
    for (id, n) in least {
        let frame = cat(&[&[id], &vec![1; n]]);
        assert!(unchanged(realm(frame.clone()), &frame), "0x{id:02X}");
        assert_eq!(realm(frame[..n].to_vec()), None, "0x{id:02X} is one byte short");
    }
}

#[test]
fn realm_ids_without_a_handler_are_dropped_and_one_is_a_fault() {
    for id in [0x00, 0x08, 0x09, 0x13, 0x15, 0x16, 0x1A, 0x7F, 0xE2, 0xE4, 0xE5, 0xFF] {
        assert_eq!(realm(vec![id]), Some((Pass::Drop, vec![id])));
    }
    assert_eq!(realm(vec![0x0E; 40]), None);
    assert_eq!(realm(vec![]), None);
    assert!(realm(vec![0x01; 1024]).is_some());
    assert_eq!(realm(vec![0x01; 1025]), None);
}

#[test]
fn a_listed_game_has_two_short_texts_and_the_end_none() {
    let game = |token: u32, texts: &[&[u8]]| realm(cat(&[&[0x05; 8], &token.to_le_bytes(), &texts.concat()]));
    assert!(game(7, &[&text(31), &text(32)]).is_some());
    assert_eq!(game(7, &[&text(32), &text(32)]), None);
    assert_eq!(game(7, &[&text(31), &text(33)]), None);
    assert_eq!(game(7, &[&text(31), b"no end"]), None);
    assert_eq!(game(7, &[]), None);
    assert!(game(0xFFFF_FFFE, &[]).is_some());
    assert!(game(0xFFFF_FFFF, &[]).is_some());
    assert_eq!(realm(vec![0x05; 11]), None);
}

#[test]
fn a_game_s_text_is_cut_to_the_engine_s_31_bytes() {
    let info = |token: u32, players: u8, rest: &[&[u8]]| {
        cat(&[&[0x06, 1, 0], &token.to_le_bytes(), &[2; 7], &[players], &[3; 32], &rest.concat()])
    };
    let head = info(9, 2, &[]);
    let names = cat(&[&text(15), &text(1)]);

    let fits = info(9, 2, &[&text(31), &names]);
    assert!(unchanged(realm(fits.clone()), &fits));
    let long = info(9, 2, &[&text(32), &names]);
    assert_eq!(realm(long), Some((Pass::Hand, fits)));
    // 30 letters and one of two bytes: it goes as a whole.
    let split = info(9, 2, &[&[b'a'; 30], "ä".as_bytes(), &[0], &names]);
    assert_eq!(realm(split), Some((Pass::Hand, cat(&[&head, &text(30), &names]))));

    assert_eq!(realm(info(9, 2, &[&text(3), &text(16), &text(1)])), None, "a name of 16");
    assert_eq!(realm(info(9, 3, &[&text(3), &names])), None, "a name too few");
    assert!(realm(info(9, 16, &[&text(3), &[0; 16]])).is_some());
    assert_eq!(realm(info(9, 17, &[&text(3), &[0; 17]])), None);
    assert!(realm(info(0xFFFF_FFFF, 17, &[])).is_some(), "no such game");
}

#[test]
fn a_ladder_part_stays_inside_the_whole() {
    let part = |total: u16, size: u16, offset: u16, bytes: usize| {
        let numbers = [total, size, offset].map(u16::to_le_bytes).concat();
        realm(cat(&[&[0x11, 0], &numbers, &vec![5; bytes]]))
    };
    assert!(part(28672, 100, 28572, 100).is_some());
    // The engine's buffer ends at 28680, and its last 8 bytes are not for the list.
    assert_eq!(part(28673, 100, 0, 100), None);
    assert_eq!(part(28680, 100, 0, 100), None);
    assert_eq!(part(28672, 100, 28573, 100), None);
    assert_eq!(part(28672, 101, 0, 100), None);
    assert_eq!(part(28672, u16::MAX, u16::MAX, 100), None);
    assert_eq!(realm(vec![0x11; 7]), None);
}

#[test]
fn heroes_have_names_and_whole_looks() {
    let looks = |class: u8, n: usize| cat(&[&[1; 13], &[class], &vec![1; n - 14], &[0]]);
    let list = |id: u8, words: [u16; 4], entries: &[Vec<u8>]| {
        realm(cat(&[&[id], &words.map(u16::to_le_bytes).concat(), &entries.concat()]))
    };
    let hero = |name: usize, class: u8, n: usize| cat(&[&text(name), &looks(class, n)]);
    let timed = |hero: Vec<u8>| cat(&[&[0; 4], &hero]);

    assert!(list(0x17, [8, 1, 0, 1], &[hero(15, 8, 33)]).is_some());
    assert!(list(0x19, [8, 2, 0, 2], &[timed(hero(1, 1, 33)), timed(hero(15, 7, 60))]).is_some());
    assert!(list(0x19, [8, 0, 0, 0], &[]).is_some());
    assert_eq!(list(0x19, [8, 2, 0, 2], &[timed(hero(1, 1, 33))]), None, "one too few");
    assert_eq!(list(0x17, [8, 1, 0, 1], &[hero(0, 1, 33)]), None);
    assert_eq!(list(0x17, [8, 1, 0, 1], &[hero(16, 1, 33)]), None);
    assert_eq!(list(0x17, [8, 1, 0, 1], &[hero(3, 1, 32)]), None);
    assert_eq!(list(0x17, [8, 1, 0, 1], &[hero(3, 9, 33)]), None);
    for word in 0..3 {
        let mut words = [0; 4];
        words[word] = 255;
        assert!(list(0x19, words, &[]).is_some());
        words[word] = 256;
        assert_eq!(list(0x19, words, &[]), None, "word {word} halts the engine");
    }
}

#[test]
fn chat_frames_have_their_own_size() {
    let mut wrong_size = bnet_bytes(0x1C, &[0; 4]);
    wrong_size[2] += 1;
    assert!(bnet_frame(&mut wrong_size).is_err());
    assert!(bnet_frame(&mut vec![0xFE, 0x1C, 8, 0, 0, 0, 0, 0]).is_err());
    assert!(bnet_frame(&mut vec![0xFF, 0x1C, 3]).is_err());
    assert!(bnet_frame(&mut bnet_bytes(0x0B, &[0; 8188])).is_ok());
    assert!(bnet_frame(&mut bnet_bytes(0x0B, &[0; 8189])).is_err());
    for id in [0x00, 0x25, 0x3A, 0x50, 0x51, 0xE6, 0xE8] {
        assert_eq!(bnet(id, b""), Some((Pass::Drop, vec![])), "0x{id:02X}");
    }
}

#[test]
fn chat_answers_have_their_texts() {
    assert!(bnet(0x0A, &cat(&[&text(49), &text(200), &text(0)])).is_some());
    assert_eq!(bnet(0x0A, &cat(&[&text(50), &text(0), &text(0)])), None);
    assert_eq!(bnet(0x0A, &cat(&[&text(5), &text(0)])), None);

    assert!(bnet(0x0B, &cat(&[&text(255), &text(1), &text(0)])).is_some());
    assert_eq!(bnet(0x0B, &cat(&[&text(256), &text(0)])), None);
    assert_eq!(bnet(0x0B, &text(5)), None, "no empty name at the end");

    assert!(bnet(0x1C, &[0; 4]).is_some());
    assert_eq!(bnet(0x1C, &[0; 3]), None);

    let profile = |accounts: u32, keys: u32, texts: usize| {
        bnet(0x26, &cat(&[&accounts.to_le_bytes(), &keys.to_le_bytes(), &[0; 4], &vec![0; texts]]))
    };
    assert!(profile(1, 64, 64).is_some());
    assert_eq!(profile(1, 64, 63), None);
    assert_eq!(profile(5, 13, 65), None);
    assert_eq!(profile(0x1_0000, 0x1_0000, 64), None, "the product does not wrap");

    assert!(bnet(0x3E, &[1; 8]).is_some());
    assert_eq!(bnet(0x3E, &[1; 9]), None);
    assert!(bnet(0x3E, &cat(&[&[1; 0x48], &text(0xFF)])).is_some());
    assert_eq!(bnet(0x3E, &cat(&[&[1; 0x48], &text(0x100)])), None);
    assert_eq!(bnet(0x3E, &[1; 0x60]), None);

    let realms = |count: u32, body: &[u8]| bnet(0x40, &cat(&[&[0; 4], &count.to_le_bytes(), body]));
    assert!(realms(0x1FF, &[0; 0x1FF * 6]).is_some());
    assert_eq!(realms(0x200, &[0; 0x200 * 6]), None);
    assert_eq!(realms(2, &[0; 11]), None);
}

fn chat_event(kind: u32, name: &[u8], shown: &[u8]) -> Option<(Pass, Vec<u8>)> {
    let body = cat(&[&kind.to_le_bytes(), &[7; 20], name, shown]);
    let (pass, out) = bnet(0x0F, &body)?;
    if pass == Pass::Drop {
        return Some((pass, vec![]));
    }
    let head = 24 + name.len();
    assert_eq!(out[..head], body[..head]);
    assert!(out.len() <= 0x120, "the engine's buffer");
    Some((pass, out[head..].to_vec()))
}

#[test]
fn an_event_s_text_is_cut_to_its_room() {
    let shown = |kind, name: &[u8], shown: &[u8]| chat_event(kind, name, shown).map(|(_, text)| text);
    // 0x120 bytes less 24 of numbers, the name and two zeros.
    assert_eq!(shown(5, &text(49), &text(213)), Some(text(213)));
    assert_eq!(shown(5, &text(49), &text(214)), Some(text(213)));
    assert_eq!(shown(5, &text(0), &text(300)), Some(text(262)));
    assert_eq!(shown(5, &text(0), &cat(&["€".repeat(100).as_bytes(), &[0]])), Some(cat(&["€".repeat(87).as_bytes(), &[0]])));
    assert_eq!(shown(7, &text(3), &text(31)), Some(text(31)));
    assert_eq!(shown(7, &text(3), &text(32)), Some(text(31)));
    assert_eq!(shown(5, &text(3), b"hello\0and more"), Some(b"hello\0".to_vec()));

    assert_eq!(chat_event(5, &text(50), &text(1)), Some((Pass::Drop, vec![])));
    assert_eq!(chat_event(5, &text(3), b"no end"), None);
    assert_eq!(bnet(0x0F, &[0; 25]), None, "one text only");
}

#[test]
fn a_hero_that_the_engine_can_t_read_is_not_shown() {
    let looks = |class: u8, n: usize| cat(&[&[b'l'; 13], &[class], &vec![b'l'; n - 14]]);
    let stats =
        |realm: usize, name: usize, looks: &[u8]| cat(&[b"PX2D", &vec![b'r'; realm], b",", &vec![b'n'; name], b",", looks, &[0]]);
    let shown = |kind, stats: &[u8]| chat_event(kind, &text(3), stats).unwrap().1;
    for kind in [1, 2, 9] {
        for good in
            [stats(31, 15, &looks(7, 33)), stats(1, 1, &looks(1, 40)), b"PX2D\0".to_vec(), b"RATS whatever\0".to_vec(), text(2)]
        {
            assert_eq!(shown(kind, &good), good);
        }
        let bad = [
            stats(32, 15, &looks(7, 33)),
            stats(31, 16, &looks(7, 33)),
            stats(31, 15, &looks(7, 32)),
            stats(31, 15, &looks(8, 33)),
            b"VD2Drealm\0".to_vec(),
            b"VD2Drealm,name\0".to_vec(),
        ];
        for stats in bad {
            assert_eq!(shown(kind, &stats), cat(&[&stats[..4], &[0]]));
        }
    }
    let said = b"PX2D is no hero here\0";
    assert_eq!(shown(5, said), said);
}

#[test]
fn news_are_cut_and_counted() {
    let news = |count: u8, entries: &[u8]| bnet(0x46, &cat(&[&[count], &[1; 12], entries]));
    let entry = |n: usize| cat(&[&[9; 4], &text(n)]);
    let head = cat(&[&[2], &[1; 12]]);
    let cut = cat(&[&head, &entry(0x3FF), &entry(5)]);
    assert_eq!(news(2, &cat(&[&entry(0x3FF), &entry(5)])), Some((Pass::Hand, cut.clone())));
    assert_eq!(news(2, &cat(&[&entry(0x400), &entry(5)])), Some((Pass::Hand, cut)));
    assert_eq!(news(2, &entry(5)), None);
    assert_eq!(news(127, &entry(0).repeat(127)).unwrap().0, Pass::Hand);
    assert_eq!(news(128, &entry(0).repeat(128)).unwrap().0, Pass::Drop);
    assert_eq!(bnet(0x46, &[0; 12]), None);
}

#[test]
fn the_engine_s_chat_and_realm_messages() {
    let result = |id: u8| engine_frame(Channel::Bnet, &bnet_bytes(id, b"x"));
    let refused = [0x02, 0x1A, 0x25, 0x29, 0x2A, 0x31, 0x3A, 0x3D].into_iter().chain(0x50..=0x5B).chain(0xE0..=0xFF);
    let refused: Vec<u8> = refused.collect();
    for id in 0..=u8::MAX {
        let want = if refused.contains(&id) { Err(CallError::Refused) } else { Ok(()) };
        assert_eq!(result(id), want, "0x{id:02X}");
        let want = if id >= 0xE0 { Err(CallError::Refused) } else { Ok(()) };
        assert_eq!(engine_frame(Channel::Realm, &[id]), want, "0x{id:02X}");
    }
    let argument = Err(CallError::Argument);
    assert_eq!(engine_frame(Channel::Bnet, &[0xFF, 0x0E, 5, 0]), argument);
    assert_eq!(engine_frame(Channel::Bnet, &[0x01, 0x0E, 4, 0]), argument);
    assert_eq!(engine_frame(Channel::Realm, &[]), argument);
    assert_eq!(engine_frame(Channel::Realm, &[1; 1025]), argument);
}

/// The sizes in the scripted library: 0 is refused, 255 has no fixed size.
fn stub_sizes() -> Vec<usize> {
    let source = include_str!("../../../stub/stub.cpp");
    let table = source.split_once("kGameSizes[] = {").unwrap().1.split_once("};").unwrap().0;
    let numbers = table.lines().flat_map(|line| line.split("//").next().unwrap().split(','));
    numbers.map(str::trim).filter(|n| !n.is_empty()).map(|n| n.parse().unwrap()).collect()
}

#[test]
fn game_messages_have_the_sizes_of_the_stub_and_the_rules_of_world() {
    let sizes = stub_sizes();
    assert_eq!(sizes.len(), 0x71);
    for id in (0..=u8::MAX).filter(|&id| id != 0xEC) {
        let good: Vec<usize> = (1..=512)
            .filter(|&n| {
                let mut frame = vec![0; n];
                frame[0] = id;
                engine_frame(Channel::Game, &frame).is_ok()
            })
            .collect();
        let refused = engine_frame(Channel::Game, &[id]) == Err(CallError::Refused);
        assert_eq!(refused, matches!(client_rule(id), Rule::Refuse | Rule::Stop), "0x{id:02X}");
        match sizes.get(usize::from(id)).copied().unwrap_or(0) {
            0 => assert!(refused && good.is_empty(), "0x{id:02X}"),
            // The stub takes any size from 3 on.
            255 => assert!(!refused && good.len() == 1, "0x{id:02X}: {good:?}"),
            n => assert_eq!(good, [n], "0x{id:02X}"),
        }
    }
}

#[test]
fn chat_in_a_game_ends_where_its_texts_and_its_count_say() {
    let game = |frame: &[u8]| engine_frame(Channel::Game, frame);
    assert_eq!(game(b"\x15\x01\0hello\0\0\0"), Ok(()));
    assert_eq!(game(b"\x15\x01\0hello\0name\0\0"), Ok(()));
    assert_eq!(game(b"\x15\x01\0hello\0\0"), Err(CallError::Argument));
    assert_eq!(game(b"\x15\x01\0hello\0\0\0\0"), Err(CallError::Argument));
    assert_eq!(game(b"\x15\x01\0hello\0\0\x02ab"), Ok(()));
    assert_eq!(game(b"\x15\x01"), Err(CallError::Argument));
}

#[test]
fn only_a_move_goes_to_the_charm_page() {
    let pages = |channel: u16, size: u16, payload: &[u8]| {
        engine_frame(Channel::Game, &cat(&[&[0xEC], &channel.to_le_bytes(), &size.to_le_bytes(), payload]))
    };
    let mut a_move = [0; 13];
    a_move[0] = 2;
    assert_eq!(pages(6, 13, &a_move), Ok(()));
    assert_eq!(pages(7, 13, &a_move), Err(CallError::Refused));
    assert_eq!(pages(6, 12, &a_move), Err(CallError::Argument));
    assert_eq!(pages(6, 12, &a_move[..12]), Err(CallError::Refused));
    assert_eq!(pages(6, 13, &[0; 13]), Err(CallError::Refused));
    assert_eq!(pages(6, 224, &[2; 224]), Err(CallError::Refused));
    assert_eq!(pages(6, 225, &[2; 225]), Err(CallError::Argument));
    assert_eq!(engine_frame(Channel::Game, &[0xEC, 6, 0, 0]), Err(CallError::Argument));
}

/// Ids and small numbers come often, so that random bytes get far.
fn bytes(most: usize) -> impl Strategy<Value = Vec<u8>> {
    prop::collection::vec(prop_oneof![4 => 0u8..4, 1 => 0u8..0x40, 1 => any::<u8>()], 0..most)
}

proptest! {
    #![proptest_config(ProptestConfig { failure_persistence: None, ..ProptestConfig::with_cases(1000) })]

    #[test]
    fn a_checked_frame_passes_again_unchanged(id in 0u8..0x1A, chat in prop::sample::select(vec![0x0A, 0x0B, 0x0F, 0x1C, 0x26, 0x3E, 0x40, 0x46]), body in bytes(400)) {
        if let Some((Pass::Hand, once)) = realm(cat(&[&[id], &body])) {
            prop_assert!(unchanged(realm(once.clone()), &once));
        }
        if let Some((Pass::Hand, once)) = bnet(chat, &body) {
            prop_assert!(unchanged(bnet(chat, &once), &once));
        }
    }
}

fn mod_frame(channel: u16, payload: &[u8]) -> Vec<u8> {
    let size = u16::try_from(payload.len()).unwrap().to_le_bytes();
    cat(&[&[0xEC], &channel.to_le_bytes(), &size, payload])
}

fn sends(channel: u16, payload: &[u8]) -> Result<(), CallError> {
    engine_frame(Channel::Game, &mod_frame(channel, payload))
}

#[test]
fn the_dev_menu_s_requests() {
    let good: [&[u8]; 7] = [
        &[1, 0, 5, 0],
        &[1, 1, 0xFF, 0xFF],
        &[2, 7, 0],
        &[3, 99],
        &[5],
        &[6],
        &[7, 1, 0],
    ];
    for payload in good {
        assert_eq!(sends(8, payload), Ok(()), "{payload:?}");
        // One byte longer or shorter is no request.
        assert_eq!(sends(8, &cat(&[payload, &[0]])), Err(CallError::Refused), "{payload:?}");
        assert_eq!(sends(8, &payload[..payload.len() - 1]), Err(CallError::Refused), "{payload:?}");
    }
    // SetStat (0x04) is deliberately refused even when well-formed.
    for payload in [
        &[][..],
        &[0],
        &[8],
        &[0x80, 1, 0, 0],
        &[4, 0xFF, 3, 1, 2, 3, 4],
        &[4, 0, 0, 0, 0, 0, 0],
        &[4, 0, 4, 0, 0, 0, 0],
    ] {
        assert_eq!(sends(8, payload), Err(CallError::Refused), "{payload:?}");
    }
}

#[test]
fn the_vendor_s_and_the_belt_s_requests() {
    assert_eq!(sends(9, &[1, 4, 3, 2, 1]), Ok(()));
    for payload in [&[][..], &[1], &[1, 4, 3, 2], &[1, 4, 3, 2, 1, 0], &[2, 4, 3, 2, 1]] {
        assert_eq!(sends(9, payload), Err(CallError::Refused), "{payload:?}");
    }
    for payload in [&[1, 0][..], &[1, 1], &[2]] {
        assert_eq!(sends(10, payload), Ok(()), "{payload:?}");
    }
    for payload in [&[][..], &[1], &[1, 2], &[1, 0, 0], &[2, 0], &[3], &[0x81, 1]] {
        assert_eq!(sends(10, payload), Err(CallError::Refused), "{payload:?}");
    }
}

#[test]
fn a_mod_s_frame_has_its_size_and_a_known_channel() {
    for channel in [0, 1, 5, 7, 11, 0x108, u16::MAX] {
        assert_eq!(sends(channel, &[5]), Err(CallError::Refused), "{channel}");
    }
    assert_eq!(engine_frame(Channel::Game, &[0xEC, 8, 0, 2, 0, 5]), Err(CallError::Argument));
    assert_eq!(engine_frame(Channel::Game, &[0xEC, 8, 0, 0, 0, 5]), Err(CallError::Argument));
    assert_eq!(sends(8, &[5; 225]), Err(CallError::Argument));
    assert_eq!(sends(8, &[5; 224]), Err(CallError::Refused));
}

#[test]
fn only_a_mod_s_reply_comes_from_the_server() {
    let dev = |op, text: &[u8]| cat(&[&[0x80, op, 0, text.len() as u8], text]);
    let vendor = |text: &[u8]| cat(&[&[2, 0, 9, 0, 0, 0, 12, 0, 1, 0, 0, 0, text.len() as u8], text]);
    for (channel, good) in [
        (ModChannel::DevMenu, dev(2, b"ok")),
        (ModChannel::DevMenu, dev(1, &[b'a'; 200])),
        (ModChannel::VendorRefresh, vendor(b"")),
        (ModChannel::VendorRefresh, vendor(&[b'a'; 200])),
        (ModChannel::BeltRefill, vec![0x81, 0]),
        (ModChannel::BeltRefill, vec![0x81, 1]),
    ] {
        assert!(from_mod(channel, &good), "{channel:?} {good:?}");
        assert!(!from_mod(channel, &cat(&[&good, &[0]])), "{channel:?}");
        assert!(!from_mod(channel, &good[..good.len() - 1]), "{channel:?}");
        assert!(!from_mod(ModChannel::PlayerPages, &good) && !from_mod(ModChannel::WideStates, &good));
    }
    assert!(!from_mod(ModChannel::DevMenu, &dev(1, &[0xFF])));
    assert!(!from_mod(ModChannel::VendorRefresh, &vendor(&[b'a'; 201])));
    assert!(!from_mod(ModChannel::BeltRefill, &[0x81, 2]));
    assert!(!from_mod(ModChannel::BeltRefill, &[1, 1]));
}

#[test]
fn the_optional_mods_are_known_by_their_channel() {
    assert_eq!(optional_mod(&[0xEC, 8, 0]), Some(ModChannel::DevMenu));
    assert_eq!(optional_mod(&[0xEC, 9, 0, 1]), Some(ModChannel::VendorRefresh));
    assert_eq!(optional_mod(&[0xEC, 10, 0]), Some(ModChannel::BeltRefill));
    for frame in [&[0xEC, 6, 0, 13, 0][..], &[0xEC, 7, 0], &[0xEC, 8], &[0xEC, 8, 1], &[0x10, 8, 0]] {
        assert_eq!(optional_mod(frame), None, "{frame:?}");
    }
}

proptest! {
    #![proptest_config(ProptestConfig { failure_persistence: None, ..ProptestConfig::with_cases(1000) })]

    #[test]
    fn no_random_mod_frame_passes_but_a_request(channel in 0u16..12, payload in bytes(240)) {
        let want = match ModChannel::from_local(channel) {
            _ if payload.len() > PAGES_MAX_PAYLOAD => Err(CallError::Argument),
            Some(ModChannel::PlayerPages) => (payload.len() == 13 && payload.starts_with(&[2, 0]) && payload[9] != 0xFF).then_some(()).ok_or(CallError::Refused),
            Some(ModChannel::DevMenu) => dev_menu::decode_request(&payload).map(drop).map_err(|_| CallError::Refused),
            Some(ModChannel::VendorRefresh) => vendor_refresh::decode_request(&payload).map(drop).ok_or(CallError::Refused),
            Some(ModChannel::BeltRefill) => belt_refill::decode_request(&payload).map(drop).ok_or(CallError::Refused),
            Some(ModChannel::StashSend) => stash_send::parse_request(&payload)
                .filter(|r| (usize::from(r.tab) < 5 || r.tab == u8::MAX) && r.guid < 0xFF00_0000)
                .map(drop)
                .ok_or(CallError::Refused),
            _ => Err(CallError::Refused),
        };
        prop_assert_eq!(sends(channel, &payload), want);
    }
}
