//! What the tests of this crate share.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::HashMap;
use std::fs;
use std::net::{SocketAddr, UdpSocket};
use std::os::unix::fs::DirBuilderExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use d2_bnet::device_auth::SignedInAs;
use xplay_core::abi::{PRINCIPAL_INVITED, Reason, SIGN_IN_INVITE};
use xplay_core::login::{LoginStore, SavedLogin, Secret, Slot};
use xplay_fakes::on_free_port;
pub use xplay_fakes::{Gate, Lobby, SERVER_TOKEN, Server, choose_on_gateway, heroes};

use crate::frames::Writer;
use crate::{Gateway, Realm, SignIn, Stop, Trust, lock};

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

/// A store in memory that counts and can refuse to save.
#[derive(Default)]
pub struct Memory {
    slots: Mutex<HashMap<Slot, SavedLogin>>,
    pub refuses: Mutex<Option<Slot>>,
}

impl Memory {
    pub fn with(slot: Slot, login: SavedLogin) -> Arc<Self> {
        let store = Arc::new(Self::default());
        store.save(slot, &login).unwrap();
        store
    }

    pub fn get(&self, slot: Slot) -> Option<SavedLogin> {
        self.load(slot).unwrap()
    }
}

impl LoginStore for Memory {
    fn load(&self, slot: Slot) -> Result<Option<SavedLogin>, Reason> {
        Ok(lock(&self.slots).get(&slot).cloned())
    }

    fn save(&self, slot: Slot, login: &SavedLogin) -> Result<(), Reason> {
        if *lock(&self.refuses) == Some(slot) {
            return Err(Reason::Storage);
        }
        lock(&self.slots).insert(slot, login.clone());
        Ok(())
    }

    fn forget(&self, slot: Slot) -> Result<(), Reason> {
        lock(&self.slots).remove(&slot);
        Ok(())
    }
}

/// A signed-in player at a gateway that then runs `play`.
pub fn signed_in<T: Send + 'static>(play: impl FnOnce(Gate) -> T + Send + 'static) -> (Gateway, JoinHandle<T>) {
    let server = Server::start();
    let device_key = Secret::new(vec![1; 32]);
    let store = Memory::with(
        Slot::Current,
        SavedLogin { account: "a".into(), principal: PRINCIPAL_INVITED, method: SIGN_IN_INVITE, device_key },
    );
    let gate = server.serve(|next| {
        let mut gate = next();
        gate.greet();
        gate.device();
        gate.let_in(SignedInAs::InvitedClassic, "a");
        play(gate)
    });
    (Gateway::sign_in(&realm(&server), SignIn::Saved, &*store, &Stop::new(), limit()).unwrap(), gate)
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
