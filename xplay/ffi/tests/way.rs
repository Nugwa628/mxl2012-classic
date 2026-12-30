//! The whole way through the C functions, twice, and what it leaves behind: nothing. In a process of its own, because it
//! counts threads and sockets.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![cfg(target_os = "linux")]
#![allow(clippy::unwrap_used, clippy::panic, clippy::indexing_slicing, reason = "a test")]

#[allow(dead_code, reason = "the other test uses the rest")]
mod realm;

mod c_api;

use std::ffi::{CStr, CString};
use std::os::unix::fs::DirBuilderExt;
use std::time::{Duration, Instant};
use std::{fs, thread};

use d2_xplay_client::*;
use xplay_core::abi::*;
use xplay_fakes::{PASSWORD, Server};

use c_api::{LONG, into_game, log, read, send};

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

fn go(server: &Server, folder: &CStr, new: bool) {
    let node = realm::node();
    let gate = realm::gateway_with(server, &node, node.addr(), new, realm::lobby);
    into_game(server, folder, new);
    let send = |frame: &[u8]| send(Channel::Game, frame);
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
    if !new {
        let mut login = LoginInfo { struct_size: size_of::<LoginInfo>() as u32, reserved: 0, account: [0; 32] };
        assert_eq!(xp_sign_out(), 0);
        assert_eq!(unsafe { xp_signed_in(&mut login) }, CallError::State as i32);
    }
    assert_eq!(xp_close(), 0);
    realm::good(node, gate);
}

#[test]
fn from_a_new_account_to_the_sign_out_and_once_more() {
    let folder = std::env::temp_dir().join(format!("xplay-whole-{}", std::process::id()));
    let _ = fs::remove_dir_all(&folder);
    fs::DirBuilder::new().mode(0o700).create(&folder).unwrap();
    let path = CString::new(folder.to_str().unwrap()).unwrap();
    let before = (count("task"), count("fd"));
    {
        let server = Server::start();
        go(&server, &path, true);
        go(&server, &path, false);
    }
    let lines = log();
    assert!(lines.iter().any(|line| line == "realm open"), "{lines:?}");
    let secret = PASSWORD.to_lowercase();
    assert!(!lines.iter().any(|line| line.to_lowercase().contains(&secret)), "{lines:?}");
    // The transport's threads end a moment after their endpoint. The made-up server goes only after 30 seconds if the player's last
    // word was lost.
    let start = Instant::now();
    while (count("task"), count("fd")) != before {
        assert!(start.elapsed() < 3 * LONG, "{:?} instead of {before:?}: {:?}", (count("task"), count("fd")), open_files());
        thread::sleep(Duration::from_millis(10));
    }
    assert_eq!(fs::read_dir(&folder).unwrap().count(), 0, "nothing is kept on the disk");
    fs::remove_dir_all(&folder).unwrap();
}
