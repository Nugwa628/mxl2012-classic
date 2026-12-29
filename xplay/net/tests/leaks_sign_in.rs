//! What sign-ins that end early leave behind: no thread and no socket. In a process of its own, because it counts them.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![cfg(target_os = "linux")]
#![allow(clippy::unwrap_used, clippy::panic, clippy::indexing_slicing)]

use std::fs;
use std::net::UdpSocket;
use std::thread;
use std::time::{Duration, Instant};

use d2_bnet::device_auth::{DeviceRefusal, SignedInAs};
use d2_transport::ServerTrust;
use d2_transport::quic::ALPN_GATEWAY;
use xplay_core::abi::{PRINCIPAL_INVITED, Reason, SIGN_IN_INVITE};
use xplay_core::login::{LoginStore, SavedLogin, Secret, Slot};
use xplay_fakes::{Server, on_free_port};
use xplay_net::{Dialer, Ended, Gateway, Realm, SignIn, Stop, Trust};

fn count(of: &str) -> usize {
    fs::read_dir(format!("/proc/self/{of}")).unwrap().count()
}

/// Far longer than the test waits for what should be gone.
fn limit() -> Instant {
    Instant::now() + Duration::from_secs(20)
}

struct Saved;

impl LoginStore for Saved {
    fn load(&self, _: Slot) -> Result<Option<SavedLogin>, Reason> {
        let device_key = Secret::new(vec![1; 32]);
        Ok(Some(SavedLogin { account: "a".into(), principal: PRINCIPAL_INVITED, method: SIGN_IN_INVITE, device_key }))
    }

    fn save(&self, _: Slot, _: &SavedLogin) -> Result<(), Reason> {
        Ok(())
    }

    fn forget(&self, _: Slot) -> Result<(), Reason> {
        Ok(())
    }
}

fn silent() -> UdpSocket {
    let socket = on_free_port(UdpSocket::bind);
    socket.set_read_timeout(Some(Duration::from_secs(20))).unwrap();
    socket
}

fn sign_in(host: &str, pin: [u8; 32], stop: &Stop) -> Result<Gateway, Ended> {
    Gateway::sign_in(&Realm::new(host, None, Trust::Fingerprint(pin)).unwrap(), SignIn::Saved, &Saved, stop, limit())
}

fn stopped_while_it_dials() {
    let (nobody, stop) = (silent(), Stop::new());
    let client = thread::spawn({
        let (host, stop) = (nobody.local_addr().unwrap().to_string(), stop.clone());
        move || sign_in(&host, [1; 32], &stop).err().unwrap()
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

fn signed_in(good: bool) {
    let server = Server::start();
    let gate = server.serve(move |next| {
        let mut gate = next();
        gate.greet();
        gate.device();
        if good {
            gate.let_in(SignedInAs::InvitedClassic, "a");
            gate.gone();
        } else {
            gate.refuse_and_close(DeviceRefusal::BadProof);
        }
    });
    let gateway = sign_in(&server.addr().to_string(), server.fingerprint(), &Stop::new());
    assert_eq!(gateway.as_ref().err().map(|ended| ended.reason), (!good).then_some(Reason::BadProof));
    drop(gateway);
    gate.join().unwrap();
}

#[test]
fn nothing_stays_behind() {
    let ways: [(&str, fn()); 4] = [
        ("a stop", stopped_while_it_dials),
        ("a silent address", a_silent_address_beside_the_good_one),
        ("a refusal", || signed_in(false)),
        ("a good sign-in", || signed_in(true)),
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
