//! Finds a server's addresses and connects to one of them.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::io::{self, ErrorKind};
use std::net::{IpAddr, Ipv4Addr, Ipv6Addr, SocketAddr, UdpSocket};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, mpsc};
use std::thread;
use std::time::{Duration, Instant};

use d2_transport::ServerTrust;
use d2_transport::quic::{QuicConn, QuicEndpoint};
use d2_transport::udp::{canonical_addr, check_bind_addr, resolve_host_port};
use xplay_core::abi::Reason;

use crate::{Ended, Stop};

/// How long one address is tried alone before the next one is tried beside it (RFC 8305).
const HEAD_START: Duration = Duration::from_millis(250);
const MAX_ADDRESSES: usize = 8;

fn left(until: Instant) -> Duration {
    until.saturating_duration_since(Instant::now())
}

/// Runs `work` on its own thread, because nothing can end it early; its result goes to `done`. `stop` counts the thread.
fn beside<T: Send + 'static>(
    name: &str,
    stop: &Stop,
    done: mpsc::Sender<Option<T>>,
    work: impl FnOnce() -> T + Send + 'static,
) -> Result<(), Ended> {
    let beside = stop.beside();
    let run = move || {
        let _beside = beside;
        // Nobody may want it any more.
        let _ = done.send(Some(work()));
    };
    let spawned = thread::Builder::new().name(name.to_owned()).spawn(run);
    spawned.map(drop).map_err(|error| Ended::new(Reason::Internal, format!("starting a thread for {name}: {}", error.kind())))
}

/// Whether the system knows a way to the address. Connecting a UDP socket sends nothing.
fn has_route(to: SocketAddr) -> bool {
    let any: IpAddr = if to.is_ipv4() { Ipv4Addr::UNSPECIFIED.into() } else { Ipv6Addr::UNSPECIFIED.into() };
    let any = SocketAddr::new(any, 0);
    // A test build may not open this socket and only talks to itself.
    check_bind_addr(any).is_err() || UdpSocket::bind(any).and_then(|socket| socket.connect(to)).is_ok()
}

fn unless_offline(to: &[SocketAddr], ended: Ended) -> Ended {
    if to.iter().any(|to| has_route(*to)) { ended } else { Ended::new(Reason::NoNetwork, ended.what) }
}

/// What `work` gives, or `None` at the deadline. After that, and after a stop, its thread runs on until `work` ends.
pub(crate) fn wait_beside<T: Send + 'static>(
    name: &str,
    stop: &Stop,
    until: Instant,
    work: impl FnOnce() -> T + Send + 'static,
) -> Result<Option<T>, Ended> {
    let (done, results) = mpsc::channel();
    let _wake = stop.on_stop({
        let done = done.clone();
        move || drop(done.send(None))
    })?;
    beside(name, stop, done, work)?;
    match results.recv_timeout(left(until)) {
        Ok(Some(result)) => Ok(Some(result)),
        Ok(None) => Err(Ended::stopped()),
        Err(_) => Ok(None),
    }
}

/// The addresses of `host`, a name or an address. The system's own lookup can't be ended: after a stop or the deadline its
/// thread stays until the system gives up, and holds nothing but the name.
pub fn lookup(host: &str, port: u16, stop: &Stop, until: Instant) -> Result<Vec<SocketAddr>, Ended> {
    stop.check()?;
    if let Ok(ip) = host.parse::<IpAddr>() {
        return Ok(vec![canonical_addr(SocketAddr::new(ip, port))]);
    }
    let name = host.to_owned();
    match wait_beside("xplay-lookup", stop, until, move || resolve_host_port(&name, port))? {
        Some(Ok(found)) => Ok(found),
        Some(Err(_)) => {
            // Addresses for documentation: any that is not in a near network does.
            let far =
                [SocketAddr::from(([192, 0, 2, 1], 9)), SocketAddr::from((Ipv6Addr::new(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1), 9))];
            Err(unless_offline(&far, Ended::new(Reason::NoAddress, "looking up the server's name")))
        }
        None => Err(Ended::new(Reason::NoAnswer, "looking up the server's name took too long")),
    }
}

fn dial_failed(error: &io::Error) -> Ended {
    let (reason, what) = match error.kind() {
        // The transport's word for every failure of TLS on this side: wrong certificate, name or signature.
        ErrorKind::PermissionDenied => (Reason::Certificate, "the server is not the one it should be"),
        ErrorKind::ConnectionAborted => (Reason::Unavailable, "the server refused the connection"),
        ErrorKind::TimedOut => (Reason::NoAnswer, "the server does not answer"),
        _ => (Reason::NoAnswer, "the server can't be reached"),
    };
    Ended::new(reason, what)
}

/// How long a socket stays after the end of its connections. They only have to hand their last packet to the system.
const LAST_WORDS: Duration = Duration::from_millis(50);

/// The UDP socket that all connections of one sign-in share, so that a game server sees the address that the gateway saw.
/// With the last clone every connection and every running dial of it ends, so each connection keeps one.
#[derive(Clone, Debug)]
pub struct Dialer(Arc<Socket>);

/// The second: whether there ever was a connection.
#[derive(Debug)]
struct Socket(Arc<QuicEndpoint>, AtomicBool);

impl Drop for Socket {
    fn drop(&mut self) {
        // A dial that nobody waits for holds the endpoint too.
        self.0.close();
        // The transport's threads end with the endpoint, also when they have not sent the last packet yet. A gateway that does not
        // get it takes the account for signed in until its idle limit.
        if self.1.load(Ordering::SeqCst) {
            thread::sleep(LAST_WORDS);
        }
    }
}

impl Dialer {
    pub fn new() -> Result<Self, Ended> {
        let endpoint = QuicEndpoint::client_default();
        endpoint
            .map(|endpoint| Self(Arc::new(Socket(endpoint, AtomicBool::new(false)))))
            .map_err(|error| Ended::new(Reason::NoNetwork, format!("opening a UDP socket: {}", error.kind())))
    }

    pub fn endpoint(&self) -> &Arc<QuicEndpoint> {
        &self.0.0
    }

    /// Ends every connection and every running dial of this socket at once.
    pub fn close(&self) {
        self.0.0.close();
    }

    /// Connects to the first of the addresses that answers with the right certificate. A wrong certificate at any of them ends it.
    /// The attempts that still run then end by themselves at the deadline, or with the last clone.
    pub fn dial(
        &self,
        to: &[SocketAddr],
        alpn: &'static [u8],
        trust: &ServerTrust,
        stop: &Stop,
        until: Instant,
    ) -> Result<QuicConn, Ended> {
        let (done, results) = mpsc::channel();
        let _wake = stop.on_stop({
            let done = done.clone();
            move || drop(done.send(None))
        })?;
        let mut next = to.iter().take(MAX_ADDRESSES).copied().peekable();
        let mut running = 0usize;
        let mut failed = Ended::new(Reason::NoAddress, "the server has no address");
        loop {
            if left(until).is_zero() {
                return Err(unless_offline(to, Ended::new(Reason::NoAnswer, "the server does not answer")));
            }
            if let Some(addr) = next.next() {
                let (endpoint, trust) = (Arc::clone(self.endpoint()), trust.clone());
                beside("xplay-dial", stop, done.clone(), move || {
                    endpoint.connect_timeout(addr, alpn, &trust, None, left(until))
                })?;
                running += 1;
            } else if running == 0 {
                return Err(if failed.reason == Reason::NoAnswer { unless_offline(to, failed) } else { failed });
            }
            let wait = if next.peek().is_some() { left(until).min(HEAD_START) } else { left(until) };
            match results.recv_timeout(wait) {
                Ok(None) => return Err(Ended::stopped()),
                Ok(Some(Ok(conn))) => {
                    self.0.1.store(true, Ordering::SeqCst);
                    return Ok(conn);
                }
                Ok(Some(Err(error))) => {
                    running -= 1;
                    let ended = dial_failed(&error);
                    if ended.reason == Reason::Certificate {
                        return Err(ended);
                    }
                    if failed.reason != Reason::Unavailable {
                        failed = ended;
                    }
                }
                // The next address, or the deadline.
                Err(_) => {}
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use std::io::Write;

    use d2_transport::quic::{ALPN_GATEWAY, ALPN_GS};

    use super::*;
    use crate::testing::{Server, Silent, limit, soon};

    fn pin(fingerprint: [u8; 32]) -> ServerTrust {
        ServerTrust::Pinned { fingerprint }
    }

    #[test]
    fn a_silent_address_does_not_hold_up_the_good_one() {
        let (silent, server) = (Silent::start(), Server::start());
        let dialer = Dialer::new().unwrap();
        let started = Instant::now();
        let conn = dialer
            .dial(&[silent.addr(), server.addr()], ALPN_GATEWAY, &pin(server.fingerprint()), &Stop::new(), limit())
            .unwrap();
        assert_eq!(conn.remote_address().port(), server.addr().port());
        assert!(started.elapsed() < Duration::from_secs(5), "{:?}", started.elapsed());
    }

    #[test]
    fn a_wrong_certificate_ends_it_although_another_address_is_good() {
        let (wrong, server) = (Server::start(), Server::start());
        let trust = pin(server.fingerprint());
        let ended = Dialer::new()
            .unwrap()
            .dial(&[wrong.addr(), server.addr()], ALPN_GATEWAY, &trust, &Stop::new(), limit())
            .err()
            .unwrap();
        assert_eq!(ended.reason, Reason::Certificate);
        assert_eq!(server.connections(), 0);
    }

    #[test]
    fn a_ca_signs_for_one_name_only() {
        let server = Server::start();
        let ca =
            |name: &str| ServerTrust::RealmCa { roots_der: vec![server.cert()], server_name: name.into(), spki_pins: Vec::new() };
        let dialer = Dialer::new().unwrap();
        assert!(dialer.dial(&[server.addr()], ALPN_GATEWAY, &ca("realm.test"), &Stop::new(), limit()).is_ok());
        let ended = dialer.dial(&[server.addr()], ALPN_GATEWAY, &ca("other.test"), &Stop::new(), limit()).err().unwrap();
        assert_eq!(ended.reason, Reason::Certificate);
    }

    #[test]
    fn a_server_without_the_protocol_refuses() {
        let server = Server::start();
        let ended = Dialer::new()
            .unwrap()
            .dial(&[server.addr()], ALPN_GS, &pin(server.fingerprint()), &Stop::new(), limit())
            .err()
            .unwrap();
        assert_eq!(ended.reason, Reason::Unavailable);
    }

    #[test]
    fn silence_ends_at_the_deadline() {
        let silent = Silent::start();
        let until = Instant::now() + Duration::from_millis(400);
        let ended =
            Dialer::new().unwrap().dial(&[silent.addr()], ALPN_GATEWAY, &pin([1; 32]), &Stop::new(), until).err().unwrap();
        assert_eq!(ended.reason, Reason::NoAnswer);
        assert!(Instant::now() >= until && Instant::now() < until + Duration::from_secs(5));
    }

    #[test]
    fn stop_ends_a_dial_at_once_and_the_last_clone_ends_its_thread() {
        let silent = Silent::start();
        let (dialer, stop) = (Dialer::new().unwrap(), Stop::new());
        let running = thread::spawn({
            let (dialer, stop, addr) = (dialer.clone(), stop.clone(), silent.addr());
            move || dialer.dial(&[addr], ALPN_GATEWAY, &pin([1; 32]), &stop, limit()).err().unwrap()
        });
        silent.wait_for_a_packet();
        stop.stop();
        assert!(soon(|| running.is_finished()));
        assert!(running.join().unwrap().is_stopped());
        let socket = Arc::downgrade(dialer.endpoint());
        drop(dialer);
        assert!(soon(|| socket.strong_count() == 0), "a dial still holds the socket");
    }

    #[test]
    fn the_server_hears_of_every_end() {
        const ROUNDS: usize = 20;
        let server = Server::start();
        let (send, is_in) = mpsc::channel();
        let gate = server.serve(move |next| {
            for _ in 0..ROUNDS {
                let mut gate = next();
                send.send(()).unwrap();
                assert_eq!(gate.read(), None);
            }
        });
        let started = Instant::now();
        for _ in 0..ROUNDS {
            let dialer = Dialer::new().unwrap();
            let conn = dialer.dial(&[server.addr()], ALPN_GATEWAY, &pin(server.fingerprint()), &Stop::new(), limit()).unwrap();
            let mut stream = conn.open_bi_timeout(Duration::from_secs(5)).unwrap();
            stream.write_all(&[1]).unwrap();
            is_in.recv().unwrap();
            // As a stop does it.
            conn.close(0, b"");
            drop((stream, conn));
            // The loss of the last packet is too rare to wait for, so this looks for the time it has.
            let dropped = Instant::now();
            drop(dialer);
            assert!(dropped.elapsed() >= LAST_WORDS);
        }
        gate.join().unwrap();
        assert!(started.elapsed() < Duration::from_secs(20), "a server waited for its client");
    }

    #[test]
    fn a_stopped_token_starts_nothing() {
        let stop = Stop::new();
        stop.stop();
        assert!(lookup("localhost", 1, &stop, limit()).err().unwrap().is_stopped());
        let dialed = Dialer::new().unwrap().dial(&[([127, 0, 0, 1], 24999).into()], ALPN_GATEWAY, &pin([1; 32]), &stop, limit());
        assert!(dialed.err().unwrap().is_stopped());
    }

    #[test]
    fn lookups() {
        let stop = Stop::new();
        assert_eq!(lookup("127.0.0.1", 24001, &stop, limit()).unwrap(), [SocketAddr::from(([127, 0, 0, 1], 24001))]);
        assert!(
            lookup("localhost", 24001, &stop, limit())
                .unwrap()
                .iter()
                .all(|addr| addr.ip().is_loopback() && addr.port() == 24001)
        );
        // .invalid never exists; without a network the reason is the other one.
        let reason = lookup("no-such-realm.invalid", 1, &stop, limit()).err().unwrap().reason;
        assert!(matches!(reason, Reason::NoAddress | Reason::NoNetwork), "{reason:?}");
    }
}
