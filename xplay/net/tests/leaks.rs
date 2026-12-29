//! What games and failed ways into one leave behind: no thread and no socket. In a process of its own, because it counts them.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![cfg(target_os = "linux")]
#![allow(clippy::unwrap_used, clippy::panic, clippy::indexing_slicing)]

use std::fs;
use std::net::UdpSocket;
use std::sync::Arc;
use std::thread;
use std::time::{Duration, Instant};

use d2_tickets::{DeviceKey, Principal};
use d2_transport::JoinReach;
use xplay_core::login::Secret;
use xplay_fakes::{FakeNode, GAME_ID, GAME_TOKEN, Link, Offer, Relay, close, device_grant, on_free_port};
use xplay_net::{Dialer, Endpoint, Game, Hero, SeatKey, Stop};

fn count(of: &str) -> usize {
    fs::read_dir(format!("/proc/self/{of}")).unwrap().count()
}

/// How a try goes on after the ticket.
#[derive(Clone, Copy, Debug, PartialEq)]
enum End {
    Refused,
    Dropped,
    Stopped,
    LeftWell,
    Dead,
    /// To a server that doesn't knock back.
    Knocked,
    /// By its second address, while the first one stays silent.
    Second,
}

fn try_one(end: End) {
    let node = FakeNode::start(move |seat| {
        if end == End::Refused {
            seat.preface()?;
            return Err(seat.refuse(close::TICKET, "as the test says"));
        }
        seat.join(&Offer::default())?;
        while seat.read()? != [0x69] {}
        Ok(())
    });
    let relay = Relay::start(node.addr(), Link::default());
    let key = Arc::new(DeviceKey::generate().unwrap());
    let ticket = node.ticket("Tester", device_grant(Principal::InvitedClassic, key.public()));
    let nobody = (end == End::Second).then(|| on_free_port(UdpSocket::bind));
    let silent = nobody.iter().map(|socket| socket.local_addr().unwrap());
    let endpoint = Endpoint {
        candidates: silent.chain([relay.addr()]).collect(),
        certificate: node.fingerprint(),
        reach: if end == End::Knocked { JoinReach::Punch } else { JoinReach::Direct },
        ticket: Secret::new(ticket),
        token: GAME_ID,
        hash: GAME_TOKEN,
        hero: Hero { name: "Tester".into(), class: 1 },
    };
    if end == End::Dead {
        relay.set(Link { lost_percent: 100, delay: Duration::ZERO });
    }
    let (dialer, stop) = (Dialer::new().unwrap(), Stop::new());
    let until = Instant::now() + if end == End::Dead { Duration::from_millis(500) } else { Duration::from_secs(20) };
    let game = Game::open(endpoint, &SeatKey::Device(key), &dialer, &stop, until);
    assert_eq!(game.is_ok(), !matches!(end, End::Refused | End::Dead), "{end:?}");
    let Ok(mut game) = game else { return };
    match end {
        End::Stopped => {
            let running = thread::spawn({
                let stop = stop.clone();
                move || while game.reader.next(&stop, until).is_ok() {}
            });
            stop.stop();
            running.join().unwrap();
        }
        End::LeftWell => {
            game.writer.send(&[0x69], &stop, until).unwrap();
            game.writer.finish(&stop, until).unwrap();
        }
        _ => {}
    }
}

#[test]
fn nothing_stays_behind() {
    let ends = [End::Refused, End::Dropped, End::Stopped, End::LeftWell, End::Dead, End::Knocked, End::Second];
    let before = (count("task"), count("fd"));
    for end in ends {
        try_one(end);
        let until = Instant::now() + Duration::from_secs(10);
        // The transport's threads end a moment after their endpoint.
        while (count("task"), count("fd")) != before {
            assert!(Instant::now() < until, "after {end:?}: {:?} instead of {before:?}", (count("task"), count("fd")));
            thread::sleep(Duration::from_millis(10));
        }
    }
}
