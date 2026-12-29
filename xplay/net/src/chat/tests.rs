// SPDX-License-Identifier: AGPL-3.0-or-later

use std::io::Write;
use std::sync::mpsc;
use std::thread;

use d2_bnet::bncs_client as client;
use d2_bnet::bncs_server as server;
use d2_bnet::frame::bncs_frame;
use d2_bnet::hash::password_proof;
use d2_bnet::wire::Body;

use super::*;
use crate::Gateway;
use crate::testing::{Gate, SERVER_TOKEN, fill, limit, signed_in, soon};

fn frame(id: u8, body: &impl Body) -> Vec<u8> {
    bncs_frame(id, &body.to_body().unwrap()).unwrap()
}

fn realm_list() -> Vec<u8> {
    frame(0x40, &server::QueryRealms2::default())
}

#[test]
fn frames_come_whole_whatever_the_pieces() {
    let (one, two) = (realm_list(), frame(0x26, &server::ReadUserData::default()));
    let (mut gateway, gate) = signed_in({
        let sent = [one.clone(), two.clone(), one.clone()].concat();
        move |mut gate| {
            for byte in sent {
                gate.stream.write_all(&[byte]).unwrap();
                gate.stream.flush().unwrap();
            }
            gate
        }
    });
    let mut frame = Vec::new();
    for expected in [&one, &two, &one] {
        assert!(gateway.reader.read(&mut frame, &Stop::new(), limit()).unwrap());
        assert_eq!(&frame, expected);
    }
    drop(gate.join().unwrap());
}

#[test]
fn half_a_frame_waits_for_the_next_read() {
    let (send, go_on) = mpsc::channel::<()>();
    let (mut gateway, gate) = signed_in(move |mut gate| {
        let list = realm_list();
        gate.stream.write_all(&list[..6]).unwrap();
        go_on.recv().unwrap();
        gate.stream.write_all(&list[6..]).unwrap();
        gate
    });
    let (mut frame, stop) = (Vec::new(), Stop::new());
    assert_eq!(gateway.reader.read(&mut frame, &stop, Instant::now() + Duration::from_millis(300)), Ok(false));
    assert_eq!(gateway.reader.read(&mut frame, &stop, Instant::now()), Ok(false));
    send.send(()).unwrap();
    assert_eq!(gateway.reader.read(&mut frame, &stop, limit()), Ok(true));
    assert_eq!(frame, realm_list());
    drop(gate.join().unwrap());
}

#[test]
fn pings_and_the_gateways_own_messages_stay_inside() {
    let (mut gateway, gate) = signed_in(|mut gate| {
        for cookie in [1, 1, 2] {
            gate.send(0x25, &server::Ping { cookie });
        }
        gate.stream.write_all(&[0xff, 0, 4, 0]).unwrap();
        gate.send(0xe6, &server::RealmIdentityProof::Challenge { challenge: vec![5; 32] });
        gate.stream.write_all(&realm_list()).unwrap();
        // The second of two equal ones is taken for an echo.
        [gate.take::<client::Ping>(0x25).cookie, gate.take::<client::Ping>(0x25).cookie]
    });
    let mut frame = Vec::new();
    assert_eq!(gateway.reader.read(&mut frame, &Stop::new(), limit()), Ok(true));
    assert_eq!(frame, realm_list());
    assert_eq!(gate.join().unwrap(), [1, 2]);
}

#[test]
fn the_realm_logon_gets_our_token_and_proof() {
    let (gateway, gate) = signed_in(|mut gate| {
        (gate.take::<client::LogonRealmEx>(0x3e), gate.client_token, gate.take::<client::Ping>(0x25).cookie)
    });
    let logon = client::LogonRealmEx { client_token: 1, realm_password_hash: [2; 20], realm_title: "Realm".into() };
    let send = |frame: &[u8]| gateway.writer.send(frame, &Stop::new(), limit());
    send(&frame(0x3e, &logon)).unwrap();
    for refused in [
        frame(0x25, &client::Ping { cookie: 1 }),
        frame(0xe8, &client::Ping { cookie: 1 }),
        vec![0xff, 0x3e, 5, 0, 1],
        vec![0xff, 0x0a],
    ] {
        assert_eq!(send(&refused).unwrap_err().reason, Reason::Internal);
    }
    // Shows that nothing of the refused ones went out.
    gateway.writer.writer.send(&frame(0x25, &client::Ping { cookie: 9 }), Call { stop: &Stop::new(), until: limit() }).unwrap();
    let (got, token, next) = gate.join().unwrap();
    let hash = d2_bnet::hash::xsha1(b"password");
    let proof = password_proof(token, SERVER_TOKEN, &hash);
    assert_eq!(got, client::LogonRealmEx { client_token: token, realm_password_hash: proof, realm_title: "Realm".into() });
    assert_eq!(next, 9);
}

#[test]
fn how_a_connection_ends() {
    use d2_transport::quic::LISTENER_BUSY_ERROR_CODE;
    type End = (fn(&mut Gate), Reason, u32);
    let ends: [End; 5] = [
        (
            |gate| {
                gate.stream.write_all(&realm_list()[..6]).unwrap();
                gate.finish()
            },
            Reason::Lost,
            0,
        ),
        (|gate| gate.finish(), Reason::Closed, 0),
        (|gate| gate.conn.close(7, b""), Reason::Closed, 7),
        (|gate| gate.conn.close(LISTENER_BUSY_ERROR_CODE, b""), Reason::Unavailable, 0),
        (|gate| gate.stream.write_all(&[0xfe, 0x40, 4, 0]).unwrap(), Reason::Protocol, 0),
    ];
    for (end, reason, detail) in ends {
        let (send, is_in) = mpsc::channel();
        let (mut gateway, gate) = signed_in(move |mut gate| {
            is_in.recv().unwrap();
            end(&mut gate);
            gate
        });
        send.send(()).unwrap();
        let ended = gateway.reader.read(&mut Vec::new(), &Stop::new(), limit()).unwrap_err();
        assert_eq!((ended.reason, ended.detail), (reason, detail), "{ended}");
        drop(gate.join().unwrap());
    }
}

#[test]
fn one_thread_reads_while_another_one_writes_until_the_stop() {
    let (gateway, gate) = signed_in(|mut gate| {
        let got: client::EnterChat = gate.take(0x0a);
        gate.stream.write_all(&realm_list()).unwrap();
        gate.gone();
        got
    });
    let stop = Stop::new();
    let (send, read) = mpsc::channel();
    let reader = thread::spawn({
        let (stop, mut reader) = (stop.clone(), gateway.reader);
        move || {
            let mut frame = Vec::new();
            loop {
                match reader.read(&mut frame, &stop, limit()) {
                    Ok(true) => send.send(frame.clone()).unwrap(),
                    other => return other,
                }
            }
        }
    });
    let enter = client::EnterChat::default();
    gateway.writer.send(&frame(0x0a, &enter), &stop, limit()).unwrap();
    assert_eq!(read.recv_timeout(Duration::from_secs(20)).unwrap(), realm_list());
    let stopping = Instant::now();
    stop.stop();
    assert!(reader.join().unwrap().unwrap_err().is_stopped());
    assert!(gateway.writer.send(&frame(0x0a, &enter), &stop, limit()).unwrap_err().is_stopped());
    assert_eq!(gate.join().unwrap(), enter);
    assert!(stopping.elapsed() < Duration::from_secs(10));
}

#[test]
fn a_stop_between_two_calls_ends_the_connection_too() {
    let (mut gateway, gate) = signed_in(|mut gate| gate.gone());
    let stop = Stop::new();
    stop.stop();
    assert!(gateway.reader.read(&mut Vec::new(), &stop, limit()).unwrap_err().is_stopped());
    gate.join().unwrap();
}

#[test]
fn a_ping_does_not_wait_for_a_send_that_hangs() {
    let (go_on, waits) = mpsc::channel::<()>();
    let (Gateway { mut reader, writer, player }, gate) = signed_in(move |mut gate| {
        waits.recv().unwrap();
        gate.send(0x25, &server::Ping { cookie: 5 });
        gate.stream.write_all(&realm_list()).unwrap();
        waits.recv().unwrap();
        let (mut chats, mut pings) = (0, Vec::new());
        while pings.last() != Some(&9) {
            match gate.read().unwrap() {
                (0x0e, body) => chats += usize::from(body == [b'a'; 8000]),
                (0x25, body) => {
                    pings.push(client::Ping::from_body(&body).unwrap().cookie);
                    gate.stream.write_all(&realm_list()).unwrap();
                }
                other => panic!("{:#04x}", other.0),
            }
        }
        (chats, pings)
    });
    // The halves keep the connection open by themselves.
    drop(player);
    let (chat, stop, mut frame) = (bncs_frame(0x0e, &[b'a'; 8000]).unwrap(), Stop::new(), Vec::new());
    let sent = fill(&writer.writer, &chat);
    go_on.send(()).unwrap();
    let sender = thread::spawn({
        let (writer, stop) = (writer.writer.clone(), stop.clone());
        move || writer.send(&chat, Call { stop: &stop, until: limit() })
    });
    assert!(soon(|| writer.writer.is_taken()));
    loop {
        let started = Instant::now();
        let got = reader.read(&mut frame, &stop, started + Duration::from_millis(50)).unwrap();
        assert!(started.elapsed() < Duration::from_secs(3), "took {:?} of 50 ms", started.elapsed());
        if got {
            break;
        }
    }
    assert_eq!(frame, realm_list());
    assert!(!reader.pong.is_empty());
    go_on.send(()).unwrap();
    // The gateway says this after the answer to its ping.
    assert_eq!(reader.read(&mut frame, &stop, limit()), Ok(true));
    sender.join().unwrap().unwrap();
    let last = frame_of_ping(9);
    writer.writer.send(&last, Call { stop: &stop, until: limit() }).unwrap();
    assert_eq!(gate.join().unwrap(), (sent + 1, vec![5, 9]));
}

fn frame_of_ping(cookie: u32) -> Vec<u8> {
    frame(0x25, &client::Ping { cookie })
}

#[test]
fn a_gateway_that_takes_nothing_ends_a_send() {
    let (hold, held) = mpsc::channel::<()>();
    let (gateway, gate) = signed_in(move |gate| {
        // The stream is open and nobody reads it.
        let _ = held.recv();
        drop(gate);
    });
    let chat = bncs_frame(0x0e, &[b'a'; 8000]).unwrap();
    let (stop, started) = (Stop::new(), Instant::now());
    let ended = loop {
        assert!(started.elapsed() < Duration::from_secs(20), "it all went somewhere");
        if let Err(ended) = gateway.writer.send(&chat, &stop, Instant::now() + Duration::from_millis(300)) {
            break ended;
        }
    };
    assert_eq!(ended.reason, Reason::Lost);
    drop(hold);
    gate.join().unwrap();
}
