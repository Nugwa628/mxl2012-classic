//! The whole way over loopback: sign in, choose a hero, join, play. The gateway and the game server are made up, with the
//! real codecs.
// SPDX-License-Identifier: AGPL-3.0-or-later

use d2_bnet::device_auth::SignedInAs;
use xplay_core::abi::{CallError, Channel, PRINCIPAL_INVITED, SIGN_IN_INVITE, State};
use xplay_core::login::{SavedLogin, Secret, Slot};
use xplay_fakes::{FakeNode, Gate, Link, Lobby, Offer, Relay, Server, choose_on_gateway};
use xplay_net::{FileStore, Trust};

use self::realm::{WALK, gateway, gateway_with, good, goodbye, items, joining, node, tables};
use super::*;
use crate::channels::Channels;
use crate::client::Client;
use crate::translate;

#[path = "../tests/realm/mod.rs"]
mod realm;

const LONG: Duration = Duration::from_secs(20);

/// One player from the saved login on.
struct Way {
    client: Client,
    channels: Arc<Channels>,
    log: Arc<Log>,
    folder: std::path::PathBuf,
}

impl Way {
    fn new(server: &Server, at: std::net::SocketAddr) -> Self {
        let folder = std::env::temp_dir().join(format!("xplay-way-{}-{}", std::process::id(), at.port()));
        let _ = std::fs::remove_dir_all(&folder);
        std::os::unix::fs::DirBuilderExt::mode(&mut std::fs::DirBuilder::new(), 0o700).create(&folder).unwrap();
        let realm = net::Realm::new(&at.to_string(), None, Trust::Fingerprint(server.fingerprint())).unwrap();
        let store = Arc::new(FileStore::new(&folder, &realm));
        store.save(Slot::Current, &login()).unwrap();
        let (channels, log) = (Arc::<Channels>::default(), Arc::<Log>::default());
        let network = Box::new(Network::new(realm, translate::world, Arc::clone(&log)));
        let client = Client::new(Arc::clone(&channels), Arc::clone(&log), network, store);
        Self { client, channels, log, folder }
    }

    fn until(&self, channel: Channel, state: State) {
        let start = Instant::now();
        while self.channels.info(channel).state != state {
            assert!(start.elapsed() < LONG, "{channel:?} is {:?}\n{}", self.channels.info(channel), self.lines().join("\n"));
            std::thread::sleep(Duration::from_millis(1));
        }
    }

    fn read(&self, channel: Channel) -> Vec<u8> {
        let start = Instant::now();
        let mut buffer = vec![0; 0x4000];
        loop {
            match self.channels.recv(channel, &mut buffer, Duration::from_millis(500)) {
                (size, Ok(())) => return buffer[..size].to_vec(),
                (_, Err(CallError::Empty)) if start.elapsed() < LONG => {}
                (_, error) => panic!("{channel:?} {error:?}\n{}", self.lines().join("\n")),
            }
        }
    }

    fn send(&self, channel: Channel, frame: &[u8]) {
        self.channels.send(channel, frame).unwrap();
    }

    fn lines(&self) -> Vec<String> {
        let mut buffer = [0; 2048];
        std::iter::from_fn(|| {
            let (size, result) = self.log.next(&mut buffer);
            result.ok().map(|()| String::from_utf8(buffer[..size].to_vec()).unwrap())
        })
        .collect()
    }

    /// To a joined game, as the engine goes there.
    fn join(&self) {
        self.client.sign_in(SignIn::Saved).unwrap();
        self.until(Channel::Bnet, State::Open);
        assert_eq!(self.client.signed_in().unwrap().account, "Guest");
        self.client.open_channel(Channel::Realm).unwrap();
        self.until(Channel::Realm, State::Open);
        assert_eq!(self.read(Channel::Realm)[0], 0x19);
        for (request, answer) in joining() {
            self.send(Channel::Realm, &request);
            assert_eq!(self.read(Channel::Realm)[0], answer);
        }
    }

    /// 0xAF from the server, the engine's 0x68 and 0x6B.
    fn enter(&self) {
        tables().into_iter().for_each(|(kind, rows)| self.client.set_table(kind, rows).unwrap());
        self.client.open_channel(Channel::Game).unwrap();
        self.until(Channel::Game, State::Open);
        assert_eq!(self.read(Channel::Game), [0xAF, 0]);
        self.send(Channel::Game, &[&[0x68][..], &[0; 36]].concat());
        self.send(Channel::Game, &[0x6B]);
        assert_eq!(self.read(Channel::Game), [4]);
    }

    fn close(&self) {
        let start = Instant::now();
        self.client.close();
        assert!(start.elapsed() < Duration::from_secs(2), "a thread is left");
    }
}

impl Drop for Way {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.folder);
    }
}

#[test]
fn from_the_sign_in_into_a_game_and_out() {
    let (server, node) = (Server::start(), node());
    let gate = gateway(&server, &node, node.addr());
    let way = Way::new(&server, server.addr());
    way.join();
    // 1.14d leaves the chat server for the game; the join stays good without it.
    way.channels.close(Channel::Bnet);
    way.enter();
    assert!(way.client.has_pages());
    way.send(Channel::Game, &WALK);
    assert_eq!(way.read(Channel::Game), [5]);
    way.send(Channel::Game, &[0x69]);
    way.channels.close(Channel::Game);
    // The ticket was used up.
    way.client.open_channel(Channel::Game).unwrap();
    way.until(Channel::Game, State::Ended);
    assert_eq!(way.channels.info(Channel::Game).reason, Reason::NoEndpoint);
    way.close();
    good(node, gate);
}

#[test]
fn a_bad_network_and_a_new_address_only_slow_it() {
    let (server, node) = (Server::start(), node());
    let bad = Link { lost_percent: 5, delay: Duration::from_millis(40) };
    let (to_gateway, to_node) = (Relay::start(server.addr(), bad), Relay::start(node.addr(), bad));
    let gate = gateway(&server, &node, to_node.addr());
    let way = Way::new(&server, to_gateway.addr());
    way.join();
    way.enter();
    for step in 0..30 {
        if step == 10 {
            // Behind the player's router.
            to_node.move_client();
        }
        if step == 20 {
            // On the player's side, as after a change from Wi-Fi to the phone network.
            way.client.network_changed();
        }
        way.send(Channel::Game, &WALK);
        assert_eq!(way.read(Channel::Game), [5]);
    }
    way.send(Channel::Game, &[0x69]);
    way.channels.close(Channel::Game);
    way.close();
    good(node, gate);
}

#[test]
fn after_a_change_of_network_the_server_sees_another_address() {
    let (server, seen) = (Server::start(), Arc::<Mutex<Vec<std::net::SocketAddr>>>::default());
    let node = Arc::new(FakeNode::start({
        let seen = Arc::clone(&seen);
        move |seat| {
            seat.join(&Offer::default())?;
            assert_eq!(seat.read()?, [0x6B]);
            seat.send(&[4])?;
            while seat.read()? != [0x69] {
                seen.lock().unwrap().push(seat.conn.remote_address());
                seat.send(&[5])?;
            }
            goodbye(seat)
        }
    }));
    let gate = gateway(&server, &node, node.addr());
    let way = Way::new(&server, server.addr());
    way.join();
    // The socket outlives the sign-in, for the game has it.
    way.channels.close(Channel::Bnet);
    way.enter();
    let walk = || {
        way.send(Channel::Game, &WALK);
        assert_eq!(way.read(Channel::Game), [5]);
        *seen.lock().unwrap().last().unwrap()
    };
    let before = walk();
    way.client.network_changed();
    let start = Instant::now();
    while walk() == before {
        assert!(start.elapsed() < LONG, "still {before}");
    }
    way.send(Channel::Game, &[0x69]);
    way.channels.close(Channel::Game);
    way.close();
    good(node, gate);
}

fn let_in(gate: &mut Gate) {
    gate.greet();
    gate.device();
    gate.let_in(SignedInAs::InvitedClassic, "Guest");
}

/// After a game the engine opens another realm stream and only names the hero, without a list.
#[test]
fn a_second_realm_stream_without_a_list_leads_into_a_game() {
    let (server, node) = (Server::start(), node());
    let gate = gateway_with(&server, &node, node.addr(), |gate| {
        let mut first = Lobby::accept(gate);
        choose_on_gateway(&mut first);
        assert!(first.read().is_none());
        drop(first);
        let mut second = Lobby::accept(gate);
        second.take::<d2_bnet::mcp_client::CharLogon>(7);
        second.send(7, &d2_bnet::mcp_server::CharLogon { result: 0 });
        second
    });
    let way = Way::new(&server, server.addr());
    way.client.sign_in(SignIn::Saved).unwrap();
    way.until(Channel::Bnet, State::Open);
    way.client.open_channel(Channel::Realm).unwrap();
    way.until(Channel::Realm, State::Open);
    assert_eq!(way.read(Channel::Realm)[0], 0x19);
    let [logon, join] = joining();
    way.send(Channel::Realm, &logon.0);
    assert_eq!(way.read(Channel::Realm), [7, 0, 0, 0, 0]);
    way.channels.close(Channel::Realm);
    way.client.open_channel(Channel::Realm).unwrap();
    way.until(Channel::Realm, State::Open);
    way.send(Channel::Realm, &logon.0);
    assert_eq!(way.read(Channel::Realm), [7, 0, 0, 0, 0]);
    way.send(Channel::Realm, &join.0);
    assert_eq!(way.read(Channel::Realm)[15..], [0; 4]);
    way.enter();
    way.send(Channel::Game, &WALK);
    assert_eq!(way.read(Channel::Game), [5]);
    way.send(Channel::Game, &[0x69]);
    way.channels.close(Channel::Game);
    way.close();
    good(node, gate);
}

/// Else the realm says that the account is in use.
#[test]
fn a_new_sign_in_comes_after_the_end_of_the_last_one() {
    let server = Server::start();
    let gate = server.serve(|next| {
        let mut first = next();
        let_in(&mut first);
        let mut second = next();
        // The end of the first one may be a moment behind.
        std::thread::sleep(Duration::from_millis(50));
        let gone = first.conn.is_closed();
        let_in(&mut second);
        second.gone();
        gone
    });
    let way = Way::new(&server, server.addr());
    way.client.sign_in(SignIn::Saved).unwrap();
    way.until(Channel::Bnet, State::Open);
    way.channels.close(Channel::Bnet);
    way.client.sign_in(SignIn::Saved).unwrap();
    way.until(Channel::Bnet, State::Open);
    way.close();
    assert!(gate.join().unwrap(), "both were there at once");
}

/// Its connection is dropped, and the player who came after it stays.
#[test]
fn a_sign_in_that_ends_late_changes_nothing() {
    use crate::client::Realm as _;
    let server = Server::start();
    let gate = server.serve(|next| {
        let _both = [(); 2].map(|()| {
            let mut gate = next();
            let_in(&mut gate);
            gate
        });
    });
    let realm = net::Realm::new(&server.addr().to_string(), None, Trust::Fingerprint(server.fingerprint())).unwrap();
    let network = Network::new(realm, translate::world, Arc::default());
    let store: Arc<dyn LoginStore> = Arc::new(Saved);
    let (first, second) = (network.sign_in(SignIn::Saved, Arc::clone(&store)), network.sign_in(SignIn::Saved, store));
    let (_, line) = second(&Stop::new(), Instant::now() + LONG).ok().unwrap();
    let there = || lock(&network.state).player.as_ref().map(Arc::as_ptr);
    let player = there();
    assert!(player.is_some());
    assert!(first(&Stop::new(), Instant::now() + LONG).is_err_and(|ended| ended.is_stopped()));
    assert_eq!(there(), player);
    drop(line);
    gate.join().unwrap();
}

/// The end of a socket takes a moment, and the engine's thread, which signs in, may not wait.
#[test]
fn the_last_player_s_socket_ends_on_the_connecting_thread() {
    use crate::client::Realm as _;
    let server = Server::start();
    let gate = server.serve(|next| {
        let mut gate = next();
        let_in(&mut gate);
        gate.gone();
    });
    let realm = net::Realm::new(&server.addr().to_string(), None, Trust::Fingerprint(server.fingerprint())).unwrap();
    let network = Network::new(realm, translate::world, Arc::default());
    let (_, line) = network.sign_in(SignIn::Saved, Arc::new(Saved))(&Stop::new(), Instant::now() + LONG).ok().unwrap();
    let (seat, dialer) = lock(&network.state).player.as_ref().map(|player| (player.seat.clone(), player.dialer.clone())).unwrap();
    drop(line);
    gate.join().unwrap();
    let endpoint = Endpoint {
        candidates: Vec::new(),
        certificate: [0; 32],
        reach: d2_transport::JoinReach::Direct,
        ticket: Secret::new(Vec::new()),
        token: 0,
        hash: 0,
        hero: net::Hero { name: "Hero".into(), class: 3 },
    };
    let socket = Arc::downgrade(dialer.endpoint());
    lock(&network.state).join = Some(Join { endpoint, seat, dialer });
    let next = network.sign_in(SignIn::Saved, Arc::new(Saved));
    assert!(lock(&network.state).join.is_none());
    assert_eq!(socket.strong_count(), 1);
    let stop = Stop::new();
    stop.stop();
    assert!(next(&stop, Instant::now() + LONG).is_err_and(|ended| ended.is_stopped()));
    assert_eq!(socket.strong_count(), 0);
}

struct Saved;

impl LoginStore for Saved {
    fn load(&self, slot: Slot) -> Result<Option<SavedLogin>, Reason> {
        Ok((slot == Slot::Current).then(login))
    }

    fn save(&self, _: Slot, _: &SavedLogin) -> Result<(), Reason> {
        Ok(())
    }

    fn forget(&self, _: Slot) -> Result<(), Reason> {
        Ok(())
    }
}

fn login() -> SavedLogin {
    let device_key = Secret::new(vec![1; 32]);
    SavedLogin { account: "Guest".into(), principal: PRINCIPAL_INVITED, method: SIGN_IN_INVITE, device_key }
}

#[test]
fn a_join_is_not_for_the_next_player() {
    let node = Arc::new(FakeNode::start(|_| panic!("somebody came")));
    let server = Server::start();
    let way = Way::new(&server, server.addr());
    let gate = gateway(&server, &node, node.addr());
    way.join();
    way.channels.close(Channel::Bnet);
    gate.join().unwrap();
    let gate = server.serve(|next| {
        let mut gate = next();
        let_in(&mut gate);
        gate.gone();
    });
    way.client.sign_in(SignIn::Saved).unwrap();
    way.until(Channel::Bnet, State::Open);
    way.client.open_channel(Channel::Game).unwrap();
    way.until(Channel::Game, State::Ended);
    assert_eq!(way.channels.info(Channel::Game).reason, Reason::NoEndpoint);
    way.close();
    gate.join().unwrap();
    assert!(Arc::into_inner(node).unwrap().finish().is_empty());
}

/// The key, the ticket and the socket of a player who has signed out are gone, and nobody can play on.
#[test]
fn a_sign_out_takes_the_join_with_it() {
    let node = Arc::new(FakeNode::start(|_| panic!("somebody came")));
    let server = Server::start();
    let way = Way::new(&server, server.addr());
    let gate = gateway(&server, &node, node.addr());
    way.join();
    way.client.sign_out().unwrap();
    way.client.open_channel(Channel::Game).unwrap();
    way.until(Channel::Game, State::Ended);
    assert_eq!(way.channels.info(Channel::Game).reason, Reason::NoEndpoint);
    way.close();
    gate.join().unwrap();
    assert!(Arc::into_inner(node).unwrap().finish().is_empty());
}

/// The items wait 3 seconds for the runes of a runeword, by the clock of a call that must come whatever else happens.
#[test]
fn a_runeword_without_its_runes_comes_while_the_engine_walks_on() {
    let node = Arc::new(FakeNode::start(|seat| {
        seat.join(&Offer::default())?;
        assert_eq!(seat.read()?, [0x6B]);
        seat.send(&[4])?;
        let tables = items::tables();
        seat.send(&items::world(1, &items::plain(items::RING), &tables))?;
        seat.send(&items::world(2, &items::runeword(items::SWORD, 2), &tables))?;
        while seat.read()? != [0x69] {}
        goodbye(seat)
    }));
    let server = Server::start();
    let gate = gateway(&server, &node, node.addr());
    let way = Way::new(&server, server.addr());
    way.join();
    way.enter();
    let guid = |frame: &[u8]| (frame[0], frame[4]);
    assert_eq!(guid(&way.read(Channel::Game)), (0x9C, 1));
    let start = Instant::now();
    while way.channels.info(Channel::Game).waiting == 0 {
        assert!(start.elapsed() < LONG, "{}", way.lines().join("\n"));
        way.send(Channel::Game, &WALK);
        std::thread::sleep(Duration::from_millis(5));
    }
    assert_eq!(guid(&way.read(Channel::Game)), (0x9C, 2));
    way.send(Channel::Game, &[0x69]);
    way.channels.close(Channel::Game);
    way.close();
    good(node, gate);
}

#[test]
fn the_last_connection_is_waited_for() {
    let player = Arc::new(());
    let last = Arc::downgrade(&player);
    let leaving = std::thread::spawn(move || {
        std::thread::sleep(Duration::from_millis(50));
        drop(player);
    });
    wait_for_the_last(&last, &Stop::new()).unwrap();
    assert_eq!(last.strong_count(), 0);
    leaving.join().unwrap();
}

#[test]
fn wrong_tables_cost_no_ticket() {
    let node = Arc::new(FakeNode::start(|_| panic!("somebody came")));
    let server = Server::start();
    let gate = gateway(&server, &node, node.addr());
    let way = Way::new(&server, server.addr());
    way.join();
    way.client.open_channel(Channel::Game).unwrap();
    way.until(Channel::Game, State::Ended);
    assert_eq!(way.channels.info(Channel::Game).reason, Reason::Internal);
    assert!(way.lines().iter().any(|line| line == "the game's tables: counts: missing"));
    way.close();
    gate.join().unwrap();
    assert!(Arc::into_inner(node).unwrap().finish().is_empty());
}

#[test]
fn a_close_ends_an_open_game_and_the_server_s_end_is_told() {
    let server = Server::start();
    // The server ends the first game itself.
    let node = Arc::new(FakeNode::start(|seat| {
        seat.join(&Offer::default())?;
        assert_eq!(seat.read()?, [0x6B]);
        seat.send(&[4])?;
        seat.send(&[5])?;
        goodbye(seat)
    }));
    let gate = gateway(&server, &node, node.addr());
    let way = Way::new(&server, server.addr());
    way.join();
    way.enter();
    assert_eq!(way.read(Channel::Game), [5]);
    way.until(Channel::Game, State::Ended);
    assert_eq!(way.channels.info(Channel::Game).reason, Reason::Closed);
    // The chat server goes on.
    assert_eq!(way.channels.info(Channel::Bnet).state, State::Open);
    way.close();
    good(node, gate);
}
