//! What sign-ins that end early leave behind: no thread and no socket. In a process of its own, because it counts them.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![cfg(target_os = "linux")]
#![allow(clippy::unwrap_used, clippy::panic, clippy::indexing_slicing)]

use std::fs;
use std::net::UdpSocket;
use std::thread;
use std::time::{Duration, Instant};

use d2_bnet::device_auth::DeviceRefusal;
use d2_transport::ServerTrust;
use d2_transport::quic::ALPN_GATEWAY;
use xplay_core::abi::Reason;
use xplay_core::login::Secret;
use xplay_fakes::{PASSWORD, Server, on_free_port};
use xplay_net::{Credentials, Dialer, Ended, Gateway, Realm, SignIn, Stop, Trust};

fn count(of: &str) -> usize {
    fs::read_dir(format!("/proc/self/{of}")).unwrap().count()
}

/// Far longer than the test waits for what should be gone.
fn limit() -> Instant {
    Instant::now() + Duration::from_secs(20)
}

fn silent() -> UdpSocket {
    let socket = on_free_port(UdpSocket::bind);
    socket.set_read_timeout(Some(Duration::from_secs(20))).unwrap();
    socket
}

fn sign_in(host: &str, pin: [u8; 32], new: bool, stop: &Stop) -> Result<Gateway, Ended> {
    let credentials = Credentials { account: "a".into(), password: Secret::new(PASSWORD.into()) };
    let how = if new { SignIn::New(credentials) } else { SignIn::Existing(credentials) };
    Gateway::sign_in(&Realm::new(host, None, Trust::Fingerprint(pin)).unwrap(), how, stop, limit())
}

fn stopped_while_it_dials() {
    let (nobody, stop) = (silent(), Stop::new());
    let client = thread::spawn({
        let (host, stop) = (nobody.local_addr().unwrap().to_string(), stop.clone());
        move || sign_in(&host, [1; 32], false, &stop).err().unwrap()
    });
    nobody.recv(&mut [0; 2048]).unwrap();
    stop.stop();
    assert!(client.join().unwrap().is_stopped());
}

fn a_silent_address_beside_the_good_one() {
    let (nobody, server, dialer) = (silent(), Server::start(), Dialer::new().unwrap());
    let to = [nobody.local_addr().unwrap(), server.addr()];
    let trust = ServerTrust::Pinned { fingerprint: server.fingerprint() };
    drop(dialer.dial(&to, ALPN_GATEWAY, &trust, &Stop::new(), limit()).unwrap());
}

#[derive(Clone, Copy, PartialEq)]
enum Answer {
    NotBound,
    WrongPassword,
    Exists,
    In,
    New,
}

fn answered(answer: Answer) {
    let server = Server::start();
    let gate = server.serve(move |next| {
        let mut gate = next();
        gate.info();
        gate.check();
        gate.announced();
        if answer == Answer::NotBound {
            gate.asked_to_bind();
            return gate.refuse_and_close(DeviceRefusal::BadProof);
        }
        gate.bound();
        if matches!(answer, Answer::Exists | Answer::New) {
            gate.asked_to_create();
            gate.say_created(if answer == Answer::Exists { 4 } else { 0 }, None);
        }
        if answer != Answer::Exists {
            gate.asked_to_log_on();
            gate.say_logged_on(if answer == Answer::WrongPassword { 2 } else { 0 }, None);
        }
        gate.gone();
    });
    let new = matches!(answer, Answer::Exists | Answer::New);
    let gateway = sign_in(&server.addr().to_string(), server.fingerprint(), new, &Stop::new());
    let reason = match answer {
        Answer::NotBound => Some(Reason::BadProof),
        Answer::WrongPassword => Some(Reason::WrongPassword),
        Answer::Exists => Some(Reason::Exists),
        Answer::In | Answer::New => None,
    };
    assert_eq!(gateway.as_ref().err().map(|ended| ended.reason), reason);
    drop(gateway);
    gate.join().unwrap();
}

#[test]
fn nothing_stays_behind() {
    let ways: [(&str, fn()); 7] = [
        ("a stop", stopped_while_it_dials),
        ("a silent address", a_silent_address_beside_the_good_one),
        ("a refused key", || answered(Answer::NotBound)),
        ("a wrong password", || answered(Answer::WrongPassword)),
        ("a name that is taken", || answered(Answer::Exists)),
        ("a good sign-in", || answered(Answer::In)),
        ("a new account", || answered(Answer::New)),
    ];
    let before = (count("task"), count("fd"));
    for (name, way) in ways {
        way();
        let until = Instant::now() + Duration::from_secs(10);
        // The transport's threads end a moment after their endpoint.
        while (count("task"), count("fd")) != before {
            assert!(Instant::now() < until, "after {name}: {:?} instead of {before:?}", (count("task"), count("fd")));
            thread::sleep(Duration::from_millis(10));
        }
    }
}
