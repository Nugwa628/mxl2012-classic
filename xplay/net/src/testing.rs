//! Small servers for the tests of this crate.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::fs;
use std::io;
use std::net::{SocketAddr, UdpSocket};
use std::os::unix::fs::DirBuilderExt;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::sync::atomic::{AtomicU32, Ordering};
use std::thread;
use std::time::{Duration, Instant};

use d2_transport::quic::{ALPN_GATEWAY, Identity, QuicConn, QuicEndpoint, QuicListener, ServerEndpointConfig};

const PORTS: std::ops::Range<u16> = 24000..25000;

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

/// Binds to a free port of the range the tests may use.
fn on_free_port<T>(mut bind: impl FnMut(SocketAddr) -> io::Result<T>) -> T {
    static NEXT: AtomicU32 = AtomicU32::new(0);
    let first = std::process::id().wrapping_mul(37);
    for _ in PORTS {
        let step = first.wrapping_add(NEXT.fetch_add(1, Ordering::Relaxed));
        let port = PORTS.start + (step % u32::from(PORTS.end - PORTS.start)) as u16;
        match bind(([127, 0, 0, 1], port).into()) {
            Err(error) if error.kind() == io::ErrorKind::AddrInUse => {}
            bound => return bound.unwrap(),
        }
    }
    panic!("no free port");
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
}

/// A QUIC server with the gateway's protocol name and a certificate of its own for `realm.test`.
pub struct Server {
    endpoint: Arc<QuicEndpoint>,
    listener: QuicListener,
    identity: Identity,
}

impl Server {
    pub fn start() -> Self {
        let identity = Identity::generate_self_signed(&["realm.test".into()]).unwrap();
        let config = |addr| ServerEndpointConfig::new(addr, identity.clone(), vec![ALPN_GATEWAY.to_vec()]);
        let (endpoint, listener) = on_free_port(|addr| QuicEndpoint::server(config(addr)));
        listener.set_nonblocking(true).unwrap();
        Self { endpoint, listener, identity }
    }

    pub fn addr(&self) -> SocketAddr {
        self.endpoint.local_addr().unwrap()
    }

    pub fn fingerprint(&self) -> [u8; 32] {
        self.identity.fingerprint()
    }

    pub fn cert(&self) -> Vec<u8> {
        self.identity.leaf_der().to_vec()
    }

    /// How many clients took the certificate and opened a stream since the last call.
    pub fn connections(&self) -> usize {
        std::iter::from_fn(|| self.listener.accept_conn().ok()).map(|conn: QuicConn| conn.close(0, b"")).count()
    }
}

/// A folder for this user only, removed at the end.
pub struct Folder(PathBuf);

impl Folder {
    pub fn new() -> Self {
        static NEXT: AtomicU32 = AtomicU32::new(0);
        let name = format!("xplay-net-{}-{}", std::process::id(), NEXT.fetch_add(1, Ordering::Relaxed));
        let path = std::env::temp_dir().join(name);
        fs::DirBuilder::new().mode(0o700).create(&path).unwrap();
        Self(path)
    }

    pub fn path(&self) -> &Path {
        &self.0
    }

    pub fn names(&self) -> Vec<String> {
        let mut names: Vec<_> =
            fs::read_dir(&self.0).unwrap().map(|entry| entry.unwrap().file_name().into_string().unwrap()).collect();
        names.sort();
        names
    }
}

impl Drop for Folder {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}
