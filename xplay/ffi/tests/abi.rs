//! The C functions from outside, with everything a caller can get wrong. No server answers here.
// SPDX-License-Identifier: AGPL-3.0-or-later

#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing, reason = "a test")]

use std::ffi::{CStr, CString, c_char};
use std::net::UdpSocket;
use std::ptr::{null, null_mut};
use std::sync::{Mutex, MutexGuard, PoisonError};
use std::thread;
use std::time::{Duration, Instant};

use d2_xplay_client::*;
use xplay_core::abi::*;

const OK: i32 = 0;
const ARGUMENT: i32 = CallError::Argument as i32;
const STATE: i32 = CallError::State as i32;
const BNET: i32 = Channel::Bnet as i32;
const REALM: i32 = Channel::Realm as i32;
const GAME: i32 = Channel::Game as i32;

/// There is one client in a process, so one test at a time. Closes it at the end.
struct Turn {
    _lock: MutexGuard<'static, ()>,
}

impl Turn {
    fn new() -> Self {
        static ONE: Mutex<()> = Mutex::new(());
        let lock = ONE.lock().unwrap_or_else(PoisonError::into_inner);
        while log().is_some() {}
        Self { _lock: lock }
    }

    fn open(&self, host: &str) -> i32 {
        self.open_with(host, |_| {})
    }

    fn open_with(&self, host: &str, change: impl FnOnce(&mut Config)) -> i32 {
        let host = text(host);
        let trust = [1; 32];
        let mut config = Config {
            struct_size: size_of::<Config>() as u32,
            abi_version: ABI_VERSION,
            host: host.as_ptr(),
            server_name: null(),
            trust: trust.as_ptr(),
            trust_size: 32,
            trust_kind: TRUST_FINGERPRINT,
            data_dir: null(),
            client_version: c"1.0".as_ptr(),
        };
        change(&mut config);
        unsafe { xp_open(&config) }
    }
}

impl Drop for Turn {
    fn drop(&mut self) {
        xp_close();
    }
}

fn text(text: &str) -> CString {
    CString::new(text).unwrap()
}

fn log() -> Option<String> {
    let (mut buffer, mut size) = ([0u8; 2048], 9);
    match unsafe { xp_next_log(buffer.as_mut_ptr().cast(), 2048, &mut size) } {
        OK => Some(CStr::from_bytes_with_nul(&buffer[..=size as usize]).unwrap().to_str().unwrap().into()),
        error => {
            assert_eq!((error, size), (CallError::Empty as i32, 0));
            None
        }
    }
}

fn info(channel: i32) -> ChannelInfo {
    let mut out =
        ChannelInfo { struct_size: size_of::<ChannelInfo>() as u32, state: 9, reason: 9, detail: 9, opened: 9, waiting: 9 };
    assert_eq!(unsafe { xp_get_channel(channel, &mut out) }, OK);
    out
}

fn login_info() -> LoginInfo {
    LoginInfo { struct_size: size_of::<LoginInfo>() as u32, reserved: 9, account: [9; 32] }
}

fn recv(channel: i32, wait: u32) -> i32 {
    let (mut buffer, mut size) = ([0; 64], 9);
    let result = unsafe { xp_recv(channel, buffer.as_mut_ptr(), 64, &mut size, wait) };
    assert!(result == OK || size == 0);
    result
}

fn guest() -> Credentials {
    let (account, password) = (c"Guest".as_ptr(), c"word".as_ptr());
    Credentials { struct_size: size_of::<Credentials>() as u32, reserved: 0, account, password }
}

fn sign_in(credentials: &Credentials) -> i32 {
    unsafe { xp_sign_in(credentials) }
}

fn create(credentials: &Credentials) -> i32 {
    unsafe { xp_create_account(credentials) }
}

fn set_tables(kind: TableKind, rows: &[u8]) -> i32 {
    let count = rows.len() / kind.row_size();
    unsafe { xp_set_tables(kind as u32, kind.row_size() as u32, count as u32, rows.as_ptr().cast()) }
}

/// Takes packets and says nothing.
fn silent() -> UdpSocket {
    let socket = (24000..25000).find_map(|port| UdpSocket::bind(("127.0.0.1", port)).ok()).unwrap();
    socket.set_read_timeout(Some(Duration::from_secs(20))).unwrap();
    socket
}

fn wait_for(channel: i32, state: State) {
    let start = Instant::now();
    while info(channel).state != state as i32 {
        assert!(start.elapsed() < Duration::from_secs(20), "{:?}", info(channel));
        thread::sleep(Duration::from_millis(2));
    }
}

#[test]
fn before_and_after_a_client() {
    let turn = Turn::new();
    assert_eq!(xp_abi_version(), 4);
    assert_eq!((WARLOCK_CHANNEL, WARLOCK_MAX_PAYLOAD), (12, 255));
    assert!(!unsafe { CStr::from_ptr(xp_build_info()) }.to_str().unwrap().starts_with("stub"));
    for _ in 0..2 {
        assert_eq!((xp_close(), xp_close()), (OK, OK));
        assert_eq!((sign_in(&guest()), create(&guest())), (STATE, STATE));
        assert_eq!(xp_sign_out(), STATE);
        assert_eq!(set_tables(TableKind::Skills, &[1, 2]), STATE);
        assert_eq!((xp_open_channel(REALM), xp_open_channel(GAME)), (STATE, STATE));
        assert_eq!(xp_notify(EVENT_BACKGROUND), STATE);
        assert_eq!(xp_has_player_pages(), 0);
        assert_eq!((xp_has_dev_menu(), xp_has_vendor_refresh(), xp_has_belt_refill()), (0, 0, 0));
        assert_eq!(unsafe { xp_signed_in(&mut login_info()) }, STATE);
        for channel in [BNET, REALM, GAME] {
            assert_eq!(info(channel).state, State::Closed as i32);
            assert_eq!((recv(channel, 0), xp_close_channel(channel)), (STATE, OK));
        }
        assert_eq!(turn.open("127.0.0.1:24999"), OK);
        assert_eq!(turn.open("127.0.0.1:24999"), STATE);
        assert_eq!((xp_open_channel(REALM), xp_open_channel(BNET)), (STATE, ARGUMENT));
        assert_eq!(set_tables(TableKind::Skills, &[1, 2]), OK);
        assert_eq!(
            (xp_notify(EVENT_BACKGROUND), xp_notify(EVENT_FOREGROUND), xp_notify(0), xp_notify(4)),
            (OK, OK, ARGUMENT, ARGUMENT)
        );
        let mut login = login_info();
        assert_eq!(unsafe { xp_signed_in(&mut login) }, STATE);
        assert_eq!(login.account, [9; 32], "unchanged after an error");
        assert_eq!(xp_sign_out(), OK);
    }
}

#[test]
fn a_build_that_does_not_fit_or_names_no_realm() {
    let turn = Turn::new();
    let good = "127.0.0.1:24999";
    let long = text(&"a".repeat(5000));
    let zeros = [0; 32];
    assert_eq!(unsafe { xp_open(null()) }, ARGUMENT);
    // A size and no room for more: nothing behind it is read.
    let short = Box::new(4u32);
    assert_eq!(unsafe { xp_open((&raw const *short).cast()) }, ARGUMENT);
    assert_eq!(turn.open_with(good, |c| c.abi_version = 1), CallError::Abi as i32);
    let changes: [&dyn Fn(&mut Config); 14] = [
        &|c| c.struct_size -= 1,
        &|c| c.host = null(),
        &|c| c.host = long.as_ptr(),
        &|c| c.host = c"\xFF".as_ptr(),
        &|c| c.host = c"two words".as_ptr(),
        &|c| c.server_name = c"".as_ptr(),
        &|c| c.trust = null(),
        &|c| c.trust_size = 31,
        &|c| c.trust_kind = 3,
        &|c| c.trust_kind = TRUST_CA,
        &|c| c.data_dir = c"".as_ptr(),
        &|c| c.data_dir = long.as_ptr(),
        &|c| c.client_version = null(),
        &|c| c.client_version = long.as_ptr(),
    ];
    for (n, change) in changes.iter().enumerate() {
        assert_eq!(turn.open_with(good, change), ARGUMENT, "{n}");
    }
    assert_eq!(turn.open(""), CallError::NoRealm as i32);
    assert_eq!(turn.open_with(good, |c| c.trust = zeros.as_ptr()), CallError::NoRealm as i32);
    let folder = text(&"a".repeat(4096));
    assert_eq!(turn.open_with(good, |c| c.data_dir = folder.as_ptr()), OK);
    assert_eq!(xp_close(), OK);
    assert_eq!(turn.open(good), OK);
}

#[test]
fn credentials_are_checked_before_anything_happens() {
    let turn = Turn::new();
    assert_eq!(turn.open("127.0.0.1:24999"), OK);
    let opened = info(BNET).opened;
    let (name_16, name_32, password_65) = (text(&"a".repeat(16)), text(&"a".repeat(32)), text(&"a".repeat(65)));
    let bad = [
        Credentials { struct_size: 8, ..guest() },
        Credentials { reserved: 1, ..guest() },
        Credentials { account: null(), ..guest() },
        Credentials { account: c"".as_ptr(), ..guest() },
        Credentials { account: c"\xFF".as_ptr(), ..guest() },
        Credentials { account: name_32.as_ptr(), ..guest() },
        Credentials { password: null(), ..guest() },
        Credentials { password: c"".as_ptr(), ..guest() },
        Credentials { password: c"\xFF".as_ptr(), ..guest() },
        Credentials { password: password_65.as_ptr(), ..guest() },
    ];
    for (n, credentials) in bad.iter().enumerate() {
        assert_eq!((sign_in(credentials), create(credentials)), (ARGUMENT, ARGUMENT), "{n}");
    }
    assert_eq!(create(&Credentials { account: name_16.as_ptr(), ..guest() }), ARGUMENT);
    assert_eq!(unsafe { (xp_sign_in(null()), xp_create_account(null())) }, (ARGUMENT, ARGUMENT));
    assert_eq!((info(BNET).state, info(BNET).opened), (State::Closed as i32, opened));
}

#[test]
fn the_longest_names_and_passwords_go_through() {
    let turn = Turn::new();
    let silent = silent();
    let password = text(&"a".repeat(64));
    for (new, longest) in [(false, 31), (true, 15)] {
        assert_eq!(turn.open(&silent.local_addr().unwrap().to_string()), OK);
        let account = text(&"a".repeat(longest));
        let credentials = Credentials { account: account.as_ptr(), password: password.as_ptr(), ..guest() };
        assert_eq!(if new { create(&credentials) } else { sign_in(&credentials) }, OK);
        assert_eq!(xp_close(), OK);
    }
}

#[test]
fn wrong_numbers_and_null_pointers() {
    let _turn = Turn::new();
    let (mut size, mut byte) = (9, 0u8);
    unsafe {
        for channel in [-1, 3, i32::MAX] {
            assert_eq!(xp_get_channel(channel, &mut info(BNET)), ARGUMENT);
            assert_eq!(xp_send(channel, &byte, 1), ARGUMENT);
            assert_eq!(xp_recv(channel, &mut byte, 1, &mut size, 0), ARGUMENT);
            assert_eq!((xp_open_channel(channel), xp_close_channel(channel)), (ARGUMENT, ARGUMENT));
        }
        assert_eq!(size, 0, "always set");
        assert_eq!(xp_get_channel(BNET, null_mut()), ARGUMENT);
        assert_eq!(xp_get_channel(BNET, &mut ChannelInfo { struct_size: 4, ..info(BNET) }), ARGUMENT);
        assert_eq!(xp_signed_in(null_mut()), ARGUMENT);
        assert_eq!(xp_signed_in(&mut LoginInfo { struct_size: 39, ..login_info() }), ARGUMENT);
        assert_eq!(xp_recv(BNET, &mut byte, 1, null_mut(), 0), ARGUMENT);
        assert_eq!(xp_recv(BNET, null_mut(), 1, &mut size, 0), ARGUMENT);
        assert_eq!(xp_recv(BNET, null_mut(), 0, &mut size, 0), STATE);
        assert_eq!(xp_next_log(null_mut::<c_char>(), 1, &mut size), ARGUMENT);
        assert_eq!(xp_next_log(null_mut::<c_char>(), 0, null_mut()), ARGUMENT);
        assert_eq!(xp_set_tables(0, 1, 1, (&raw const byte).cast()), ARGUMENT);
        assert_eq!(xp_set_tables(5, 1, 1, null()), ARGUMENT);
        assert_eq!(xp_send(BNET, null(), 1), ARGUMENT);
        assert_eq!(xp_send(BNET, &byte, 0), ARGUMENT);
        assert_eq!(xp_send(GAME, &byte, 513), ARGUMENT, "refused before a byte is read");
        // The frame first, then the state.
        assert_eq!(xp_send(GAME, [0x6C].as_ptr(), 1), CallError::Refused as i32);
        // A good request of an optional mod is a matter of state, a broken one or an unused number is refused.
        for (frame, result) in [
            (&[0xEC, 8, 0, 1, 0, 5][..], STATE),
            (&[0xEC, 9, 0, 5, 0, 1, 1, 0, 0, 0], STATE),
            (&[0xEC, 10, 0, 1, 0, 2], STATE),
            (&[0xEC, 8, 0, 1, 0, 9], CallError::Refused as i32),
            (&[0xEC, 7, 0, 1, 0, 2], CallError::Refused as i32),
        ] {
            assert_eq!(xp_send(GAME, frame.as_ptr(), frame.len() as u32), result, "{frame:?}");
        }
        assert_eq!(xp_send(GAME, [0x69].as_ptr(), 1), STATE);
    }
}

#[test]
fn a_reader_wakes_when_the_client_closes_while_it_connects() {
    let turn = Turn::new();
    let silent = silent();
    assert_eq!(turn.open(&silent.local_addr().unwrap().to_string()), OK);
    let before = info(BNET).opened;
    assert_eq!(sign_in(&guest()), OK);
    assert_eq!(info(BNET).opened, before + 1);
    silent.recv(&mut [0; 2048]).unwrap();
    assert_eq!(info(BNET).state, State::Opening as i32);
    assert_eq!((sign_in(&guest()), create(&guest())), (STATE, STATE));
    let start = Instant::now();
    assert_eq!(xp_close(), OK);
    assert!(start.elapsed() < Duration::from_secs(3));
    assert_eq!((info(BNET).state, info(BNET).reason), (State::Closed as i32, 0));
}

#[test]
fn a_game_that_nobody_joined() {
    let turn = Turn::new();
    assert_eq!(turn.open("127.0.0.1:24999"), OK);
    assert_eq!(xp_open_channel(GAME), OK);
    wait_for(GAME, State::Ended);
    assert_eq!(info(GAME).reason, Reason::NoEndpoint as i32);
    assert_eq!(recv(GAME, 100), CallError::Ended as i32);
    assert!(std::iter::from_fn(log).any(|line| line.contains("game ended")));
    assert_eq!(xp_has_player_pages(), 0);
}
