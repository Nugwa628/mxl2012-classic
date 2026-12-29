//! The whole way through the C functions, twice, and what it leaves behind: nothing. In a process of its own, because it
//! counts threads and sockets.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![cfg(target_os = "linux")]
#![allow(clippy::unwrap_used, clippy::panic, clippy::indexing_slicing, reason = "a test")]

#[allow(dead_code, reason = "the other test uses the rest")]
mod realm;

use std::ffi::{CStr, CString};
use std::os::unix::fs::DirBuilderExt;
use std::ptr::null;
use std::time::{Duration, Instant};
use std::{fs, thread};

use d2_xplay_client::*;
use xplay_core::abi::*;
use xplay_fakes::Server;

const LONG: Duration = Duration::from_secs(20);
const CODE: &CStr = c"ABCD-EFGH-JKMN-PQRS";

fn count(of: &str) -> usize {
    fs::read_dir(format!("/proc/self/{of}")).unwrap().count()
}

/// What is open, for a test that fails; a socket with its port: 24000 to 24999 is a made-up server, any other this side.
fn open_files() -> Vec<String> {
    let table = |name| fs::read_to_string(format!("/proc/self/net/{name}")).unwrap_or_default();
    let sockets = [table("udp"), table("udp6")].concat();
    let port = |link: &str| {
        let inode = link.strip_prefix("socket:[")?.strip_suffix(']')?;
        let line = sockets.lines().find(|line| line.split_whitespace().nth(9) == Some(inode))?;
        u16::from_str_radix(line.split_whitespace().nth(1)?.rsplit(':').next()?, 16).ok()
    };
    let files = fs::read_dir("/proc/self/fd").unwrap();
    let names = files.filter_map(|file| Some(fs::read_link(file.ok()?.path()).ok()?.display().to_string()));
    names.map(|name| port(&name).map_or(name.clone(), |port| format!("port {port}"))).collect()
}

fn info(channel: Channel) -> ChannelInfo {
    let struct_size = size_of::<ChannelInfo>() as u32;
    let mut out = ChannelInfo { struct_size, state: 0, reason: 0, detail: 0, opened: 0, waiting: 0 };
    assert_eq!(unsafe { xp_get_channel(channel as i32, &mut out) }, 0);
    out
}

fn until(channel: Channel, state: State) {
    let start = Instant::now();
    while info(channel).state != state as i32 {
        assert!(start.elapsed() < LONG, "{channel:?} {:?}", info(channel));
        thread::sleep(Duration::from_millis(1));
    }
}

fn read(channel: Channel) -> Vec<u8> {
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

fn log() -> Vec<String> {
    let mut buffer = [0u8; 2048];
    std::iter::from_fn(|| {
        let ok = unsafe { xp_next_log(buffer.as_mut_ptr().cast(), 2048, &mut 0) } == 0;
        ok.then(|| CStr::from_bytes_until_nul(&buffer).unwrap().to_str().unwrap().to_owned())
    })
    .collect()
}

fn go(server: &Server, folder: &CStr, how: u32) {
    let node = realm::node();
    let gate = realm::gateway(server, &node, node.addr());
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
    let request = SignInRequest {
        struct_size: size_of::<SignInRequest>() as u32,
        method: how,
        code: if how == SIGN_IN_INVITE { CODE.as_ptr() } else { null() },
        account: if how == SIGN_IN_INVITE { c"Guest".as_ptr() } else { null() },
        password: null(),
        device_label: null(),
        owner_file: null(),
        owner_file_size: 0,
        reserved: 0,
        owner_machine: null(),
        owner_volume: null(),
    };
    assert_eq!(unsafe { xp_open(&config) }, 0);
    assert_eq!(unsafe { xp_sign_in(&request) }, 0);
    until(Channel::Bnet, State::Open);
    let mut login =
        LoginInfo { struct_size: size_of::<LoginInfo>() as u32, principal: 0, method: 0, reserved: 0, account: [0; 32] };
    assert_eq!(unsafe { xp_signed_in(&mut login) }, 0);
    assert_eq!((&login.account[..6], login.principal), (&b"Guest\0"[..], PRINCIPAL_INVITED));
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
    let send = |frame: &[u8]| assert_eq!(unsafe { xp_send(Channel::Game as i32, frame.as_ptr(), frame.len() as u32) }, 0);
    assert_eq!(read(Channel::Game), [0xAF, 0]);
    send(&[&[0x68][..], &[0; 36]].concat());
    send(&[0x6B]);
    assert_eq!(read(Channel::Game), [4]);
    assert_eq!(xp_has_player_pages(), 1);
    assert_eq!((xp_notify(EVENT_BACKGROUND), xp_notify(EVENT_FOREGROUND)), (0, 0));
    for _ in 0..10 {
        send(&realm::WALK);
        assert_eq!(read(Channel::Game), [5]);
    }
    send(&[0x69]);
    assert_eq!(xp_close_channel(Channel::Game as i32), 0);
    if how == SIGN_IN_SAVED {
        assert_eq!(xp_sign_out(), 0);
        assert_eq!(unsafe { xp_saved_login(&mut login) }, CallError::Empty as i32);
    }
    assert_eq!(xp_close(), 0);
    realm::good(node, gate);
}

#[test]
fn twice_from_an_invite_to_the_sign_out() {
    let folder = std::env::temp_dir().join(format!("xplay-whole-{}", std::process::id()));
    let _ = fs::remove_dir_all(&folder);
    fs::DirBuilder::new().mode(0o700).create(&folder).unwrap();
    let path = CString::new(folder.to_str().unwrap()).unwrap();
    let before = (count("task"), count("fd"));
    {
        let server = Server::start();
        go(&server, &path, SIGN_IN_INVITE);
        go(&server, &path, SIGN_IN_SAVED);
    }
    let lines = log();
    assert!(lines.iter().any(|line| line == "realm open"), "{lines:?}");
    assert!(!lines.iter().any(|line| line.contains(CODE.to_str().unwrap())), "{lines:?}");
    // The transport's threads end a moment after their endpoint. The made-up server goes only after 30 seconds if the player's last
    // word was lost.
    let start = Instant::now();
    while (count("task"), count("fd")) != before {
        assert!(start.elapsed() < 3 * LONG, "{:?} instead of {before:?}: {:?}", (count("task"), count("fd")), open_files());
        thread::sleep(Duration::from_millis(10));
    }
    assert_eq!(fs::read_dir(&folder).unwrap().count(), 0, "a sign-out leaves no file");
    fs::remove_dir_all(&folder).unwrap();
}
