// SPDX-License-Identifier: AGPL-3.0-or-later

use std::sync::mpsc;
use std::thread;
use std::time::Duration;

use d2_bnet::bncs_server as server;
use d2_bnet::device_auth::{DeviceRefusal, DeviceReply};
use d2_bnet::wire::{Body, CBytes};

use super::*;
use crate::testing::{Gate, PASSWORD, Server, credentials, fill, limit, realm};

fn existing() -> SignIn {
    SignIn::Existing(credentials("Guest"))
}

fn new() -> SignIn {
    SignIn::New(credentials("Guest"))
}

fn sign_in(server: &Server, how: SignIn) -> Result<Gateway, Ended> {
    Gateway::sign_in(&realm(server), how, &Stop::new(), limit())
}

/// Nothing that is for the log may tell the password or how it looks on the wire.
fn failed(server: &Server, how: SignIn) -> Ended {
    let ended = sign_in(server, how).err().expect("signed in");
    let told = format!("{ended} {ended:?}").to_lowercase();
    let secret = PASSWORD.to_lowercase();
    assert!(!told.contains(&secret) && !told.contains(&format!("{:?}", secret.as_bytes())), "{told}");
    ended
}

#[test]
fn an_account_signs_in_with_its_password() {
    let server = Server::start();
    let gate = server.serve(|next| {
        let mut gate = next();
        gate.greet();
        let account = gate.let_in();
        gate.gone();
        (account, gate.session_key)
    });
    let gateway = sign_in(&server, existing()).unwrap();
    let (account, key) = (gateway.player.account.clone(), gateway.player.key.public());
    drop(gateway);
    assert_eq!(account, "Guest");
    assert_eq!(gate.join().unwrap(), (account, key));
}

/// The gateway signs nobody in for having made an account, so 0x3A has to follow on the same connection.
#[test]
fn a_new_account_is_made_and_then_signed_in() {
    let server = Server::start();
    let gate = server.serve(|next| {
        let mut gate = next();
        gate.greet();
        let created = gate.asked_to_create();
        gate.say_created(0, None);
        let account = gate.let_in();
        gate.gone();
        (created, account, gate.session_key)
    });
    let gateway = sign_in(&server, new()).unwrap();
    let key = gateway.player.key.public();
    assert_eq!(gateway.player.account, "Guest");
    drop(gateway);
    assert_eq!(gate.join().unwrap(), ("Guest".into(), "Guest".into(), key));
}

#[test]
fn every_connection_has_a_key_of_its_own() {
    let server = Server::start();
    let gate = server.serve(|next| {
        [(); 2].map(|()| {
            let mut gate = next();
            gate.greet();
            gate.let_in();
            gate.gone();
            gate.session_key
        })
    });
    for _ in 0..2 {
        drop(sign_in(&server, existing()).unwrap());
    }
    let [first, second] = gate.join().unwrap();
    assert_ne!(first, second);
}

#[test]
fn the_old_gateways_answer_locks_class7() {
    for class7 in [false, true] {
        let server = Server::start();
        let gate = server.serve(move |next| {
            let mut gate = next();
            gate.class7 = class7;
            gate.greet();
            gate.let_in();
            gate.gone();
        });
        let gateway = sign_in(&server, existing()).unwrap();
        assert_eq!(gateway.player.class7, class7);
        drop(gateway);
        gate.join().unwrap();
    }
}

#[test]
fn an_echo_of_an_unasked_form_is_garbled() {
    let announced = DeviceReply::Announced { forms: 1, mod_channels: 0xBF, nonce: [1; 32] };
    let mut body = announced.to_body().unwrap();
    // After the version and the kind.
    body[2] |= 1 << 2;
    let answer = d2_bnet::frame::bncs_frame(0xe8, &body).unwrap();
    let server = Server::start();
    let gate = server.serve(move |next| {
        let mut gate = next();
        gate.info();
        gate.check();
        gate.read();
        std::io::Write::write_all(&mut gate.stream, &answer).unwrap();
        gate.gone();
    });
    assert_eq!(failed(&server, existing()).reason, Reason::Protocol);
    gate.join().unwrap();
}

#[test]
fn what_is_secret_is_not_printed() {
    for how in [existing(), new()] {
        let text = format!("{how:?}");
        assert!(
            text.contains("Guest") && !text.contains(PASSWORD) && !text.contains(&format!("{:?}", PASSWORD.as_bytes())),
            "{text}"
        );
    }
    let key = SessionKey::generate().unwrap();
    assert!(!format!("{key:?}").contains(&format!("{:?}", &key.seed()[..4])[1..]));
}

#[test]
fn a_name_that_no_account_can_have_is_not_sent() {
    let server = Server::start();
    let long = "a".repeat(32);
    for name in ["", "a\nb", "\u{3a9}mega", &long] {
        assert_eq!(failed(&server, SignIn::Existing(credentials(name))).reason, Reason::NoAccount, "{name:?}");
        assert_eq!(failed(&server, SignIn::New(credentials(name))).reason, Reason::InvalidName, "{name:?}");
    }
    assert_eq!(failed(&server, SignIn::New(credentials(&long[..16]))).reason, Reason::InvalidName);
    assert_eq!(server.connections(), 0);
}

#[test]
fn an_older_account_may_have_a_long_name_in_latin_1() {
    let server = Server::start();
    let gate = server.serve(|next| {
        let mut gate = next();
        gate.greet();
        gate.let_in()
    });
    let name = format!("Zo\u{eb}{}", "a".repeat(27));
    drop(sign_in(&server, SignIn::Existing(credentials(&name))).unwrap());
    assert_eq!(gate.join().unwrap(), name);
}

#[test]
fn a_gateway_with_another_certificate_gets_nothing() {
    let server = Server::start();
    let other = Realm::new(&server.addr().to_string(), None, crate::Trust::Fingerprint([1; 32])).unwrap();
    for how in [existing(), new()] {
        let ended = Gateway::sign_in(&other, how, &Stop::new(), limit()).err().unwrap();
        assert_eq!(ended.reason, Reason::Certificate);
    }
    assert_eq!(server.connections(), 0);
}

#[test]
fn what_the_gateway_says_to_a_password() {
    const CASES: [(u32, Option<&str>, Reason, u32); 10] = [
        (1, None, Reason::NoAccount, 1),
        (2, None, Reason::WrongPassword, 2),
        (6, Some("Account closed."), Reason::AccountClosed, 6),
        (6, Some("Account banned."), Reason::Banned, 6),
        (6, Some("Account already in use."), Reason::InUse, 6),
        (6, Some("Too many logon attempts. Try again later."), Reason::RateLimited, 0),
        (6, Some("Realm temporarily unavailable."), Reason::Unavailable, 6),
        (6, Some("Something else."), Reason::AccountClosed, 6),
        (6, None, Reason::AccountClosed, 6),
        (9, None, Reason::NotAllowed, 9),
    ];
    let server = Server::start();
    let gate = server.serve(|next| {
        for is_new in [false, true] {
            for (status, info, ..) in CASES {
                let mut gate = next();
                gate.greet();
                if is_new {
                    gate.asked_to_create();
                    gate.say_created(0, None);
                }
                gate.asked_to_log_on();
                gate.say_logged_on(status, info);
                gate.gone();
            }
        }
    });
    for how in [existing, new] {
        for (status, info, reason, detail) in CASES {
            let ended = failed(&server, how());
            assert_eq!((ended.reason, ended.detail), (reason, detail), "{status} {info:?}");
        }
    }
    gate.join().unwrap();
}

/// None of them is followed by a sign-in.
#[test]
fn what_the_gateway_says_to_a_new_account() {
    const CASES: [(u32, Option<&str>, Reason, u32); 13] = [
        (1, None, Reason::InvalidName, 1),
        (2, None, Reason::InvalidName, 2),
        (3, None, Reason::InvalidName, 3),
        (4, None, Reason::Exists, 4),
        (5, None, Reason::RateLimited, 0),
        (6, None, Reason::InvalidName, 6),
        (7, None, Reason::InvalidName, 7),
        (8, None, Reason::InvalidName, 8),
        (9, Some("Account closed."), Reason::AccountClosed, 9),
        (9, Some("Account banned."), Reason::Banned, 9),
        (9, Some("Realm temporarily unavailable."), Reason::Unavailable, 9),
        (9, Some("Guest2"), Reason::NotAllowed, 9),
        (9, None, Reason::NotAllowed, 9),
    ];
    let server = Server::start();
    let gate = server.serve(|next| {
        for (status, suggestion, ..) in CASES {
            let mut gate = next();
            gate.greet();
            gate.asked_to_create();
            gate.say_created(status, suggestion);
            gate.gone();
        }
    });
    for (status, suggestion, reason, detail) in CASES {
        let ended = failed(&server, new());
        assert_eq!((ended.reason, ended.detail), (reason, detail), "{status} {suggestion:?}");
    }
    gate.join().unwrap();
}

/// The refusal ends the sign-in whether or not the gateway would take another key, and no name or password follows it.
#[test]
fn what_the_gateway_says_to_the_session_key() {
    let reason_of = |refusal: DeviceRefusal| match refusal {
        DeviceRefusal::Disabled => (Reason::ClassicOff, 1),
        DeviceRefusal::BadProof => (Reason::BadProof, 2),
        DeviceRefusal::RateLimited => (Reason::RateLimited, 0),
        DeviceRefusal::NotAllowed => (Reason::NotAllowed, 4),
        DeviceRefusal::Unavailable => (Reason::Unavailable, 5),
    };
    let server = Server::start();
    let gate = server.serve(|next| {
        for refusal in DeviceRefusal::ALL {
            let mut gate = next();
            gate.info();
            gate.check();
            gate.read();
            gate.refuse_and_close(refusal);
            let mut gate = next();
            gate.info();
            gate.check();
            gate.announced();
            gate.asked_to_bind();
            gate.refuse(refusal);
            gate.gone();
        }
    });
    for refusal in DeviceRefusal::ALL {
        for step in ["announcement", "key"] {
            let ended = failed(&server, existing());
            assert_eq!((ended.reason, ended.detail), reason_of(refusal), "{refusal:?} to the {step}");
        }
    }
    gate.join().unwrap();
}

#[test]
fn a_gateway_that_takes_nothing_does_not_answer() {
    let (go_on, waits) = mpsc::channel::<()>();
    let server = Server::start();
    let gate = server.serve(move |next| {
        let mut gate = next();
        gate.info();
        gate.check();
        let _ = waits.recv();
    });
    let (stop, key) = (Stop::new(), SessionKey::generate().unwrap());
    let mut session = Session::open(&realm(&server), Call { stop: &stop, until: limit() }).unwrap();
    fill(&session.writer, &[0; 8000]);
    let ended = session.bind(&key, Call { stop: &stop, until: Instant::now() + Duration::from_millis(100) }).unwrap_err();
    assert_eq!(ended.reason, Reason::NoAnswer);
    drop(go_on);
    gate.join().unwrap();
}

#[test]
fn a_gateway_that_takes_no_1_14d_client() {
    let server = Server::start();
    let gate = server.serve(|next| {
        // Only a plain end says that.
        let ends: [fn(&mut Gate); 4] = [
            |gate| gate.conn.close(7, b""),
            |gate| {
                std::io::Write::write_all(&mut gate.stream, &[0xff, 0xe8]).unwrap();
                gate.finish();
            },
            |gate| gate.conn.close(0, b""),
            |gate| gate.finish(),
        ];
        for end in ends {
            let mut gate = next();
            gate.info();
            gate.check();
            gate.read();
            end(&mut gate);
        }
        let mut gate = next();
        gate.info();
        gate.read();
        gate.send(0x51, &server::AuthCheck { result: 0x101, info: String::new() });
        gate.gone();
        let mut gate = next();
        gate.read();
        gate.send(0x50, &server::AuthInfo { logon_type: 2, value_string: CBytes(b"AAECAw==".to_vec()), ..Default::default() });
        gate.gone();
    });
    let off = (Reason::ClassicOff, 0);
    let others = [(Reason::ClientTooOld, 0x101), (Reason::Protocol, 0)];
    for expected in [(Reason::Closed, 7), (Reason::Lost, 0), off, off].into_iter().chain(others) {
        let ended = failed(&server, existing());
        assert_eq!((ended.reason, ended.detail), expected);
    }
    gate.join().unwrap();
}

#[test]
fn answers_that_make_no_sense() {
    let frame = |id, body: &dyn Fn() -> Vec<u8>| d2_bnet::frame::bncs_frame(id, &body()).unwrap();
    let reply = |reply: DeviceReply| frame(0xe8, &|| reply.to_body().unwrap());
    let longer = |mut frame: Vec<u8>| {
        frame.push(0);
        frame[2] += 1;
        frame
    };
    let announced = DeviceReply::Announced { forms: 1, mod_channels: 0xB3, nonce: [1; 32] };
    let logged_on = frame(0x3a, &|| server::LogonResponse2 { status: 0, info: None }.to_body().unwrap());
    let created = frame(0x3d, &|| server::CreateAccount2 { status: 0, suggestion: None }.to_body().unwrap());
    let broken = [vec![0, 0xe8, 4, 0], vec![0xff, 0xe8, 3, 0], vec![0xff, 0xe8, 1, 0x20], vec![0xff, 0x25, 7, 0, 1, 2, 3]];
    type Step = (fn(&mut Gate), Vec<Vec<u8>>);
    let steps: [Step; 4] = [
        (|_| (), vec![reply(DeviceReply::Bound), logged_on.clone()]),
        (Gate::announced, vec![reply(announced), longer(reply(DeviceReply::Bound)), logged_on.clone()]),
        (
            |gate| {
                gate.announced();
                gate.bound();
            },
            vec![reply(DeviceReply::Bound), logged_on, vec![0xff, 0x3d, 5, 0, 0]],
        ),
        (
            |gate| {
                gate.announced();
                gate.bound();
                gate.asked_to_create();
                gate.say_created(0, None);
            },
            vec![reply(DeviceReply::Bound), created, vec![0xff, 0x3a, 5, 0, 0]],
        ),
    ];
    let cases: Vec<_> =
        steps.into_iter().flat_map(|(step, answers)| answers.into_iter().chain(broken.clone()).map(move |a| (step, a))).collect();
    let count = cases.len();
    let server = Server::start();
    let gate = server.serve(move |next| {
        for (step, answer) in cases {
            let mut gate = next();
            gate.info();
            gate.check();
            step(&mut gate);
            gate.read();
            std::io::Write::write_all(&mut gate.stream, &answer).unwrap();
            gate.gone();
        }
    });
    for at in 0..count {
        assert_eq!(failed(&server, new()).reason, Reason::Protocol, "{at}");
    }
    gate.join().unwrap();
}

#[derive(Clone, Copy, PartialEq, Debug)]
enum Act {
    Silent,
    Close,
    Stop,
}

/// The gateway goes along for `phase` steps of a new account and then does something else.
fn in_phase(phase: usize, act: Act) {
    let steps: [fn(&mut Gate); 5] = [Gate::info, Gate::check, Gate::announced, Gate::bound, |gate| {
        gate.asked_to_create();
        gate.say_created(0, None);
    }];
    let (server, stop) = (Server::start(), Stop::new());
    let (send, reached) = mpsc::channel();
    let gate = server.serve(move |next| {
        let mut gate = next();
        steps[..phase].iter().for_each(|step| step(&mut gate));
        gate.read().unwrap();
        send.send(()).unwrap();
        match act {
            Act::Close => gate.conn.close(0, b""),
            Act::Silent | Act::Stop => while gate.read().is_some() {},
        }
    });
    let client = thread::spawn({
        let (realm, stop) = (realm(&server), stop.clone());
        let until = if act == Act::Silent { Instant::now() + Duration::from_secs(4) } else { limit() };
        move || Gateway::sign_in(&realm, new(), &stop, until).err().expect("signed in")
    });
    reached.recv_timeout(Duration::from_secs(20)).unwrap();
    let acted = Instant::now();
    if act == Act::Stop {
        stop.stop();
    }
    let ended = client.join().unwrap();
    let expected = match act {
        Act::Silent => Reason::NoAnswer,
        Act::Close if phase == 2 => Reason::ClassicOff,
        // During the handshake QUIC says only that the connection has ended, not that the server closed it.
        Act::Close if phase == 0 && ended.reason == Reason::Lost => Reason::Lost,
        Act::Close => Reason::Closed,
        Act::Stop => Reason::None,
    };
    assert_eq!(ended.reason, expected, "phase {phase}, {act:?}: {ended}");
    assert!(acted.elapsed() < Duration::from_secs(10), "phase {phase}, {act:?} took {:?}", acted.elapsed());
    gate.join().unwrap();
}

fn in_every_phase(act: Act) {
    thread::scope(|scope| (0..6).for_each(|phase| drop(scope.spawn(move || in_phase(phase, act)))));
}

#[test]
fn silence_ends_every_phase_at_the_deadline() {
    in_every_phase(Act::Silent);
}

#[test]
fn a_close_ends_every_phase() {
    in_every_phase(Act::Close);
}

#[test]
fn a_stop_ends_every_phase_at_once() {
    in_every_phase(Act::Stop);
}
