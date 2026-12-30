//! The way through the C functions that the whole-process tests share.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::ffi::{CStr, CString};
use std::ptr::null;
use std::time::{Duration, Instant};
use std::thread;

use d2_xplay_client::*;
use xplay_core::abi::*;
use xplay_fakes::{PASSWORD, Server};

use crate::realm;

pub const LONG: Duration = Duration::from_secs(20);

pub fn info(channel: Channel) -> ChannelInfo {
    let struct_size = size_of::<ChannelInfo>() as u32;
    let mut out = ChannelInfo { struct_size, state: 0, reason: 0, detail: 0, opened: 0, waiting: 0 };
    assert_eq!(unsafe { xp_get_channel(channel as i32, &mut out) }, 0);
    out
}

pub fn until(channel: Channel, state: State) {
    let start = Instant::now();
    while info(channel).state != state as i32 {
        assert!(start.elapsed() < LONG, "{channel:?} {:?}", info(channel));
        thread::sleep(Duration::from_millis(1));
    }
}

pub fn read(channel: Channel) -> Vec<u8> {
    let start = Instant::now();
    let mut buffer = vec![0; 0x4000];
    loop {
        let mut size = 0;
        match unsafe { xp_recv(channel as i32, buffer.as_mut_ptr(), buffer.len() as u32, &mut size, 500) } {
            0 => return buffer[..size as usize].to_vec(),
            error => assert!(error == CallError::Empty as i32 && start.elapsed() < LONG, "{channel:?} {error}"),
        }
    }
}

pub fn log() -> Vec<String> {
    let mut buffer = [0u8; 2048];
    std::iter::from_fn(|| {
        let ok = unsafe { xp_next_log(buffer.as_mut_ptr().cast(), 2048, &mut 0) } == 0;
        ok.then(|| CStr::from_bytes_until_nul(&buffer).unwrap().to_str().unwrap().to_owned())
    })
    .collect()
}

pub fn send(channel: Channel, frame: &[u8]) {
    assert_eq!(unsafe { xp_send(channel as i32, frame.as_ptr(), frame.len() as u32) }, 0);
}

/// From `xp_open` to an open game channel.
pub fn into_game(server: &Server, folder: &CStr, new: bool) {
    let (host, trust) = (CString::new(server.addr().to_string()).unwrap(), server.fingerprint());
    let config = Config {
        struct_size: size_of::<Config>() as u32,
        abi_version: ABI_VERSION,
        host: host.as_ptr(),
        server_name: null(),
        trust: trust.as_ptr(),
        trust_size: 32,
        trust_kind: TRUST_FINGERPRINT,
        data_dir: folder.as_ptr(),
        client_version: c"1.0".as_ptr(),
    };
    let password = CString::new(PASSWORD).unwrap();
    let credentials = Credentials {
        struct_size: size_of::<Credentials>() as u32,
        reserved: 0,
        account: c"Guest".as_ptr(),
        password: password.as_ptr(),
    };
    assert_eq!(unsafe { xp_open(&config) }, 0);
    assert_eq!(unsafe { if new { xp_create_account(&credentials) } else { xp_sign_in(&credentials) } }, 0);
    until(Channel::Bnet, State::Open);
    let mut login = LoginInfo { struct_size: size_of::<LoginInfo>() as u32, reserved: 9, account: [9; 32] };
    assert_eq!(unsafe { xp_signed_in(&mut login) }, 0);
    assert_eq!((&login.account[..6], login.reserved), (&b"Guest\0"[..], 0));
    assert_eq!(xp_open_channel(Channel::Realm as i32), 0);
    until(Channel::Realm, State::Open);
    assert_eq!(read(Channel::Realm)[0], 0x19);
    for (request, answer) in realm::joining() {
        assert_eq!(unsafe { xp_send(Channel::Realm as i32, request.as_ptr(), request.len() as u32) }, 0);
        assert_eq!(read(Channel::Realm)[0], answer);
    }
    assert_eq!(xp_close_channel(Channel::Bnet as i32), 0);
    for (kind, rows) in realm::tables() {
        let row_count = (rows.len() / kind.row_size()) as u32;
        assert_eq!(unsafe { xp_set_tables(kind as u32, kind.row_size() as u32, row_count, rows.as_ptr().cast()) }, 0);
    }
    assert_eq!(xp_open_channel(Channel::Game as i32), 0);
    until(Channel::Game, State::Open);
}
