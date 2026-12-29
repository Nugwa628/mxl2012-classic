//! A bad network between a client and a server: loses, delays, and gives the client another address.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::BTreeMap;
use std::io;
use std::net::{SocketAddr, UdpSocket};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::mpsc::{self, Receiver, RecvTimeoutError, Sender};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use crate::on_free_port;

/// What happens to packets, the same both ways.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Link {
    /// Of a hundred packets, how many are lost; 100 is a dead network.
    pub lost_percent: u8,
    pub delay: Duration,
}

struct Shared {
    server: SocketAddr,
    front: UdpSocket,
    /// The client's address as the server sees it.
    back: Mutex<Arc<UdpSocket>>,
    client: Mutex<Option<SocketAddr>>,
    link: Mutex<Link>,
    stopped: AtomicBool,
    passed: AtomicU64,
    lost: AtomicU64,
}

struct Packet {
    due: Instant,
    to_server: bool,
    bytes: Vec<u8>,
}

/// Dial its address instead of the server's.
pub struct Relay {
    shared: Arc<Shared>,
    threads: Vec<JoinHandle<()>>,
}

impl Relay {
    pub fn start(server: SocketAddr, link: Link) -> Self {
        let shared = Arc::new(Shared {
            server,
            front: on_free_port(UdpSocket::bind),
            back: Mutex::new(Arc::new(on_free_port(UdpSocket::bind))),
            client: Mutex::new(None),
            link: Mutex::new(link),
            stopped: AtomicBool::new(false),
            passed: AtomicU64::new(0),
            lost: AtomicU64::new(0),
        });
        let (queue, packets) = mpsc::channel();
        let run = |work: Box<dyn FnOnce(&Shared) + Send>| {
            let shared = Arc::clone(&shared);
            thread::spawn(move || work(&shared))
        };
        let threads = vec![
            run(Box::new({
                let queue = queue.clone();
                move |shared| from_client(shared, &queue)
            })),
            run(Box::new(move |shared| from_server(shared, &queue))),
            run(Box::new(move |shared| deliver(shared, &packets))),
        ];
        Self { shared, threads }
    }

    pub fn addr(&self) -> SocketAddr {
        self.shared.front.local_addr().unwrap()
    }

    pub fn set(&self, link: Link) {
        *lock(&self.shared.link) = link;
    }

    /// From now on the server sees the client at another port, and what it still sends to the old one is lost.
    pub fn move_client(&self) -> SocketAddr {
        let new = Arc::new(on_free_port(UdpSocket::bind));
        let addr = new.local_addr().unwrap();
        let old = std::mem::replace(&mut *lock(&self.shared.back), Arc::clone(&new));
        // Wakes the thread that still reads the old one.
        new.send_to(&[], old.local_addr().unwrap()).unwrap();
        addr
    }

    /// Packets passed on and lost so far.
    pub fn counts(&self) -> (u64, u64) {
        (self.shared.passed.load(Ordering::Relaxed), self.shared.lost.load(Ordering::Relaxed))
    }
}

impl Drop for Relay {
    fn drop(&mut self) {
        let shared = &self.shared;
        shared.stopped.store(true, Ordering::SeqCst);
        let back = Arc::clone(&lock(&shared.back));
        let _ = back.send_to(&[], shared.front.local_addr().unwrap());
        let _ = shared.front.send_to(&[], back.local_addr().unwrap());
        for thread in self.threads.drain(..) {
            let _ = thread.join();
        }
    }
}

fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(PoisonError::into_inner)
}

/// The next packet; `None` when the relay stops. Empty ones only wake. An error is an ICMP answer to an earlier packet.
fn receive(shared: &Shared, socket: &UdpSocket, buffer: &mut [u8]) -> Option<io::Result<(usize, SocketAddr)>> {
    let received = socket.recv_from(buffer);
    (!shared.stopped.load(Ordering::SeqCst)).then_some(received)
}

fn from_client(shared: &Shared, queue: &Sender<Packet>) {
    let (mut buffer, mut dice) = ([0; 2048], 0x9E37_79B9_7F4A_7C15);
    while let Some(received) = receive(shared, &shared.front, &mut buffer) {
        if let Ok((n @ 1.., from)) = received {
            *lock(&shared.client) = Some(from);
            pass(shared, queue, &buffer[..n], true, &mut dice);
        }
    }
}

fn from_server(shared: &Shared, queue: &Sender<Packet>) {
    let (mut buffer, mut dice) = ([0; 2048], 0xD1B5_4A32_D192_ED03);
    loop {
        let back = Arc::clone(&lock(&shared.back));
        let Some(received) = receive(shared, &back, &mut buffer) else { return };
        if let Ok((n @ 1.., from)) = received
            && from == shared.server
        {
            pass(shared, queue, &buffer[..n], false, &mut dice);
        }
    }
}

/// The same packets are lost in each run as long as they come in the same order.
fn pass(shared: &Shared, queue: &Sender<Packet>, bytes: &[u8], to_server: bool, dice: &mut u64) {
    let link = *lock(&shared.link);
    *dice ^= *dice << 13;
    *dice ^= *dice >> 7;
    *dice ^= *dice << 17;
    if (*dice >> 32) % 100 < u64::from(link.lost_percent) {
        shared.lost.fetch_add(1, Ordering::Relaxed);
        return;
    }
    shared.passed.fetch_add(1, Ordering::Relaxed);
    let _ = queue.send(Packet { due: Instant::now() + link.delay, to_server, bytes: bytes.to_vec() });
}

/// Ends when both readers are gone.
fn deliver(shared: &Shared, packets: &Receiver<Packet>) {
    let mut waiting: BTreeMap<(Instant, u64), Packet> = BTreeMap::new();
    let mut count = 0;
    loop {
        let now = Instant::now();
        while let Some(entry) = waiting.first_entry().filter(|entry| entry.key().0 <= now) {
            let packet = entry.remove();
            if packet.to_server {
                let back = Arc::clone(&lock(&shared.back));
                let _ = back.send_to(&packet.bytes, shared.server);
            } else if let Some(client) = *lock(&shared.client) {
                let _ = shared.front.send_to(&packet.bytes, client);
            }
        }
        let next = match waiting.first_key_value() {
            Some((&(due, _), _)) => packets.recv_timeout(due.saturating_duration_since(now)),
            None => packets.recv().map_err(|_| RecvTimeoutError::Disconnected),
        };
        match next {
            Ok(packet) => {
                count += 1;
                waiting.insert((packet.due, count), packet);
            }
            Err(RecvTimeoutError::Timeout) => {}
            Err(RecvTimeoutError::Disconnected) => return,
        }
    }
}
