//! What the tests of this crate share.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::net::{SocketAddr, UdpSocket};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use xplay_core::login::Secret;
use xplay_fakes::on_free_port;
pub use xplay_fakes::{Gate, Lobby, PASSWORD, SERVER_TOKEN, Server, choose_on_gateway, heroes};

use crate::frames::Writer;
use crate::{Credentials, Gateway, Realm, SignIn, Stop, Trust};

/// A deadline that no good test reaches.
pub fn limit() -> Instant {
    Instant::now() + Duration::from_secs(20)
}

/// Whether `done` comes true, looking again for a few seconds: for what gives no event.
pub fn soon(mut done: impl FnMut() -> bool) -> bool {
    let until = Instant::now() + Duration::from_secs(5);
    while !done() {
        if Instant::now() > until {
            return false;
        }
        thread::yield_now();
    }
    true
}

/// A UDP socket that never answers.
pub struct Silent(UdpSocket);

impl Silent {
    pub fn start() -> Self {
        let socket = on_free_port(UdpSocket::bind);
        socket.set_read_timeout(Some(Duration::from_secs(20))).unwrap();
        Self(socket)
    }

    pub fn addr(&self) -> SocketAddr {
        self.0.local_addr().unwrap()
    }

    pub fn wait_for_a_packet(&self) {
        self.0.recv(&mut [0; 2048]).unwrap();
    }

    /// What is there now.
    pub fn count_packets(&self) -> usize {
        self.0.set_nonblocking(true).unwrap();
        std::iter::from_fn(|| self.0.recv(&mut [0; 2048]).ok()).count()
    }
}

/// Sends frames until the other side, which reads nothing, takes no more for half a second. Gives how many go out in the end.
pub fn fill(writer: &Writer, frame: &[u8]) -> usize {
    let mut sent = 0;
    loop {
        let (mut next, started) = (frame.to_vec(), Instant::now());
        while !writer.offer(&mut next, &Stop::new()).unwrap() {
            if started.elapsed() > Duration::from_millis(500) {
                return sent + usize::from(next.is_empty());
            }
        }
        sent += 1;
    }
}

pub fn realm(server: &Server) -> Realm {
    Realm::new(&server.addr().to_string(), None, Trust::Fingerprint(server.fingerprint())).unwrap()
}

pub fn credentials(account: &str) -> Credentials {
    Credentials { account: account.into(), password: Secret::new(PASSWORD.into()) }
}

/// A signed-in player at a gateway that then runs `play`.
pub fn signed_in<T: Send + 'static>(play: impl FnOnce(Gate) -> T + Send + 'static) -> (Gateway, JoinHandle<T>) {
    signed_in_to(false, play)
}

/// [`signed_in`] at a gateway that grants class 7 or does not.
pub fn signed_in_to<T: Send + 'static>(
    class7: bool,
    play: impl FnOnce(Gate) -> T + Send + 'static,
) -> (Gateway, JoinHandle<T>) {
    let server = Server::start();
    let gate = server.serve(move |next| {
        let mut gate = next();
        gate.class7 = class7;
        gate.greet();
        gate.let_in();
        play(gate)
    });
    let how = SignIn::Existing(credentials("a"));
    (Gateway::sign_in(&realm(&server), how, &Stop::new(), limit()).unwrap(), gate)
}
