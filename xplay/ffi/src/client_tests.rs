//! The client with a realm that does what a test says. No network.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::{HashMap, VecDeque};
use std::sync::mpsc;
use std::time::Instant;

use xplay_core::abi::Reason;
use xplay_core::login::Secret;
use xplay_core::translate::{Fault, ModChannel, Mods, Output, ServerMessage, Skipped, Translator};
use xplay_net::{Credentials, Ended, Stop};

use super::*;
use crate::line::{Reading, Sending, Turn};
use crate::play::{self, FromServer, ToServer};

/// Longer than anything here takes, shorter than a test may hang.
const LONG: Duration = Duration::from_secs(20);

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
enum Phase {
    Dial,
    Read,
    Send,
    Finish,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Act {
    /// Until it is stopped, as every call of net does.
    Hang,
    Slow,
    Fail(Reason),
    Panic,
}

#[derive(Default)]
struct Fake {
    plan: Mutex<HashMap<(Channel, Phase), Act>>,
    to_engine: Mutex<HashMap<Channel, VecDeque<Vec<u8>>>>,
    sent: Mutex<Vec<(Channel, Vec<u8>)>>,
    finished: Mutex<Vec<Channel>>,
    /// Phases that were reached.
    seen: Mutex<Vec<(Channel, Phase)>>,
    networks: Mutex<u32>,
    /// The optional mods of the games to come.
    mods: Mutex<Mods>,
    /// Another beat for the game.
    beat: Mutex<Option<Duration>>,
    /// A sign-in goes no further until this has gone.
    hold: Mutex<Option<mpsc::Receiver<()>>>,
    /// Each connecting thread starts another one that runs for this long after the stop.
    beside: Mutex<Option<Duration>>,
    beside_gone: AtomicBool,
    /// The gateway grants class 7.
    class7: AtomicBool,
}

impl Fake {
    fn reach(self: &Arc<Self>, channel: Channel, phase: Phase, stop: &Stop) -> Result<(), Ended> {
        lock(&self.seen).push((channel, phase));
        if let Some(time) = lock(&self.beside).filter(|_| phase == Phase::Dial) {
            let (fake, stop, beside) = (Arc::clone(self), stop.clone(), stop.beside());
            std::thread::spawn(move || {
                let _ = stop.pause(LONG);
                std::thread::sleep(time);
                fake.beside_gone.store(true, Ordering::SeqCst);
                drop(beside);
            });
        }
        let act = lock(&self.plan).get(&(channel, phase)).copied();
        match act {
            None => Ok(()),
            Some(Act::Slow) => stop.pause(Duration::from_millis(10)),
            Some(Act::Hang) => stop.pause(LONG).and(Err(Ended::new(Reason::NoAnswer, "nobody stopped it"))),
            Some(Act::Fail(reason)) => Err(Ended::new(reason, "as planned").with_detail(7)),
            Some(Act::Panic) => panic!("as planned"),
        }
    }

    fn say(&self, channel: Channel, frame: &[u8]) {
        lock(&self.to_engine).entry(channel).or_default().push_back(frame.to_vec());
    }

    fn hear(self: &Arc<Self>, channel: Channel, stop: &Stop, until: Instant) -> Result<Option<Vec<u8>>, Ended> {
        self.reach(channel, Phase::Read, stop)?;
        loop {
            stop.check()?;
            if let Some(frame) = lock(&self.to_engine).entry(channel).or_default().pop_front() {
                return Ok(Some(frame));
            }
            if Instant::now() >= until {
                return Ok(None);
            }
            stop.pause(Duration::from_millis(1))?;
        }
    }

    fn take(self: &Arc<Self>, channel: Channel, frame: &[u8], stop: &Stop) -> Result<(), Ended> {
        self.reach(channel, Phase::Send, stop)?;
        lock(&self.sent).push((channel, frame.to_vec()));
        Ok(())
    }

    fn finish(self: &Arc<Self>, channel: Channel, stop: &Stop) -> Result<(), Ended> {
        self.reach(channel, Phase::Finish, stop)?;
        lock(&self.finished).push(channel);
        Ok(())
    }

    fn sent(&self, channel: Channel) -> Vec<Vec<u8>> {
        lock(&self.sent).iter().filter(|(on, _)| *on == channel).map(|(_, frame)| frame.clone()).collect()
    }
}

struct Half(Arc<Fake>, Channel);

impl Reading for Half {
    fn read(&mut self, turn: &Turn<'_>) -> Result<(), Ended> {
        if let Some(frame) = self.0.hear(self.1, turn.stop, turn.until)? {
            turn.give(&frame);
        }
        Ok(())
    }
}

impl Sending for Half {
    fn send(&mut self, frame: &[u8], turn: &Turn<'_>) -> Result<(), Ended> {
        self.0.take(self.1, frame, turn.stop)
    }

    fn finish(&mut self, turn: &Turn<'_>) -> Result<(), Ended> {
        self.0.finish(self.1, turn.stop)
    }
}

/// Says everything back as it came, answers 0x01 to the server and 0x05 with much, and holds 0x02 until it is idle or a page
/// message comes.
#[derive(Default)]
struct Echo {
    held: Vec<Vec<u8>>,
}

impl Translator for Echo {
    fn server_message(&mut self, message: ServerMessage<'_>, out: &mut Output) -> Result<(), Fault> {
        match message {
            ServerMessage::Packet([0x66]) => panic!("as planned"),
            ServerMessage::Packet([0x67]) => return Err(Fault::not_translatable("as planned")),
            ServerMessage::Packet([0x02]) => self.held.push(vec![0x02]),
            ServerMessage::Packet(message) => {
                out.to_engine.push(message)?;
                match message {
                    [0x01] => out.to_server.push(&[0xA1])?,
                    [0x05] => (0..32).try_for_each(|_| out.to_server.push(&[0xA5; 256]))?,
                    _ => {}
                }
            }
            ServerMessage::Mod { .. } | ServerMessage::Stash(_) => self.idle(0, out)?,
        }
        Ok(())
    }

    fn engine_message(&mut self, message: &[u8], out: &mut Output) -> Result<(), Fault> {
        out.to_server.push(message)?;
        if message == [0x03] {
            out.to_engine.push(&[0xA3])?;
        }
        Ok(())
    }

    fn idle(&mut self, _: u64, out: &mut Output) -> Result<(), Fault> {
        self.held.drain(..).try_for_each(|message| out.to_engine.push(&message))?;
        Ok(())
    }

    fn skipped(&self) -> Vec<Skipped> {
        vec![Skipped { from_server: true, id: 0x5F, why: "no such thing", count: 3 }]
    }
}

struct Node(Arc<Fake>, Vec<u8>);

impl FromServer for Node {
    /// A frame that begins with 0xEC is a payload for the charm page; 0xED, then a channel, one for another mod.
    fn next(&mut self, stop: &Stop, until: Instant) -> Result<Option<ServerMessage<'_>>, Ended> {
        let Some(frame) = self.0.hear(Channel::Game, stop, until)? else { return Ok(None) };
        self.1 = frame;
        Ok(Some(match self.1.as_slice() {
            [0xEC, payload @ ..] => ServerMessage::Mod { channel: ModChannel::PlayerPages, payload },
            [0xED, channel, payload @ ..] => {
                let channel = ModChannel::from_local(u16::from(*channel)).unwrap_or(ModChannel::WideStates);
                ServerMessage::Mod { channel, payload }
            }
            message => ServerMessage::Packet(message),
        }))
    }
}

impl ToServer for Node {
    fn send(&mut self, message: &[u8], stop: &Stop, _: Instant) -> Result<(), Ended> {
        self.0.take(Channel::Game, message, stop)
    }

    fn send_stash_request(&mut self, _: &[u8; 29], _: &Stop, _: Instant) -> Result<(), Ended> {
        panic!("these games have no shared stash")
    }

    fn send_mod(&mut self, channel: ModChannel, payload: &[u8], stop: &Stop, _: Instant) -> Result<(), Ended> {
        let head = match channel {
            ModChannel::PlayerPages => vec![0xEC],
            other => vec![0xED, other.local().unwrap_or(0) as u8],
        };
        self.0.take(Channel::Game, &[&head[..], payload].concat(), stop)
    }

    fn finish(&mut self, stop: &Stop, _: Instant) -> Result<(), Ended> {
        self.0.finish(Channel::Game, stop)
    }
}

struct FakeRealm(Arc<Fake>, Arc<Log>);

impl FakeRealm {
    fn line(fake: Arc<Fake>, channel: Channel) -> Line {
        let half = || Box::new(Half(Arc::clone(&fake), channel));
        Line { reader: half(), sender: half(), beat: LONG }
    }
}

impl Realm for FakeRealm {
    fn sign_in(&self, how: SignIn) -> Dial<(Account, Line)> {
        let fake = Arc::clone(&self.0);
        let hold = lock(&fake.hold).take();
        if let Some(hold) = hold {
            lock(&fake.seen).push((Channel::Bnet, Phase::Finish));
            let _ = hold.recv();
        }
        Box::new(move |stop, _| {
            fake.reach(Channel::Bnet, Phase::Dial, stop)?;
            let (SignIn::Existing(login) | SignIn::New(login)) = how;
            let who = Account { name: login.account, class7: fake.class7.load(Ordering::SeqCst) };
            Ok((who, Self::line(fake, Channel::Bnet)))
        })
    }

    fn characters(&self) -> Dial<Line> {
        let fake = Arc::clone(&self.0);
        Box::new(move |stop, _| {
            fake.reach(Channel::Realm, Phase::Dial, stop)?;
            Ok(Self::line(fake, Channel::Realm))
        })
    }

    fn game(&self, _: Arc<RowTables>) -> Dial<(Features, Line)> {
        let (fake, log) = (Arc::clone(&self.0), Arc::clone(&self.1));
        Box::new(move |stop, _| {
            fake.reach(Channel::Game, Phase::Dial, stop)?;
            let node = || Box::new(Node(Arc::clone(&fake), Vec::new()));
            let pages = Arc::new(AtomicBool::new(true));
            let mods = *lock(&fake.mods);
            let features = Features { pages, mods, ..Features::default() };
            let mut line = play::line(node(), node(), Box::new(Echo::default()), features.clone(), false, log);
            line.beat = lock(&fake.beat).unwrap_or(line.beat);
            Ok((features, line))
        })
    }

    fn network_changed(&self) {
        *lock(&self.0.networks) += 1;
    }

    fn forget(&self) {}
}

fn guest() -> SignIn {
    SignIn::Existing(Credentials { account: "Guest".into(), password: Secret::new(b"word".to_vec()) })
}

struct Test {
    client: Client,
    channels: Arc<Channels>,
    fake: Arc<Fake>,
    log: Arc<Log>,
}

impl Test {
    fn new(plan: &[(Channel, Phase, Act)]) -> Self {
        let (channels, fake, log) = (Arc::default(), Arc::<Fake>::default(), Arc::default());
        lock(&fake.plan).extend(plan.iter().map(|&(channel, phase, act)| ((channel, phase), act)));
        let realm = Box::new(FakeRealm(Arc::clone(&fake), Arc::clone(&log)));
        let client = Client::new(Arc::clone(&channels), Arc::clone(&log), realm);
        Self { client, channels, fake, log }
    }

    fn wait(&self, what: &str, ready: impl Fn() -> bool) {
        let start = Instant::now();
        while !ready() {
            assert!(start.elapsed() < LONG, "{what}");
            std::thread::sleep(Duration::from_millis(1));
        }
    }

    fn state(&self, channel: Channel) -> State {
        self.channels.info(channel).state
    }

    /// Starts to open the channels up to this one.
    fn start(&self, channel: Channel) {
        if channel != Channel::Game {
            self.client.sign_in(guest()).unwrap();
        }
        if channel == Channel::Realm {
            self.wait("sign-in", || self.state(Channel::Bnet) == State::Open);
        }
        if channel != Channel::Bnet {
            self.client.open_channel(channel).unwrap();
        }
    }

    fn open(&self, channel: Channel) {
        self.start(channel);
        self.wait("open", || self.state(channel) == State::Open);
    }

    fn read(&self, channel: Channel) -> Result<Vec<u8>, CallError> {
        let start = Instant::now();
        let mut buffer = [0; 1024];
        loop {
            let (size, result) = self.channels.recv(channel, &mut buffer, Duration::from_millis(100));
            if result != Err(CallError::Empty) || start.elapsed() > LONG {
                return result.map(|()| buffer[..size].to_vec());
            }
        }
    }

    fn lines(&self) -> Vec<String> {
        let mut buffer = [0; 2048];
        std::iter::from_fn(|| {
            let (size, result) = self.log.next(&mut buffer);
            result.ok().map(|()| String::from_utf8(buffer[..size].to_vec()).unwrap())
        })
        .collect()
    }

    /// All as `xp_close` does it.
    fn close(&self) {
        let start = Instant::now();
        self.client.close();
        assert!(self.client.threads.wait(Duration::ZERO), "a thread is left");
        assert!(start.elapsed() < LEAVING);
    }
}

#[test]
fn from_the_sign_in_to_the_characters() {
    let test = Test::new(&[]);
    assert_eq!(test.client.signed_in(), None);
    assert_eq!(test.client.open_channel(Channel::Realm), Err(CallError::State));
    assert_eq!(test.client.open_channel(Channel::Bnet), Err(CallError::Argument));
    test.open(Channel::Bnet);
    assert_eq!(test.client.signed_in().map(|who| who.name), Some("Guest".into()));
    assert_eq!(test.client.sign_in(guest()), Err(CallError::State));
    test.client.open_channel(Channel::Realm).unwrap();
    test.wait("realm", || test.state(Channel::Realm) == State::Open);
    for channel in [Channel::Bnet, Channel::Realm] {
        test.fake.say(channel, &[1, 2]);
        assert_eq!(test.read(channel), Ok(vec![1, 2]));
        test.channels.send(channel, &[3]).unwrap();
        test.wait("sent", || test.fake.sent(channel) == [[3]]);
    }
    test.channels.close(Channel::Bnet);
    assert_eq!(test.client.signed_in(), None);
    assert_eq!(test.state(Channel::Realm), State::Closed);
    // The old login does not show while the next sign-in runs.
    lock(&test.fake.plan).insert((Channel::Bnet, Phase::Dial), Act::Hang);
    test.start(Channel::Bnet);
    assert_eq!(test.client.signed_in(), None);
    test.close();
}

#[test]
fn a_close_ends_every_phase() {
    for channel in [Channel::Bnet, Channel::Realm, Channel::Game] {
        for phase in [Phase::Dial, Phase::Read, Phase::Send, Phase::Finish] {
            let test = Test::new(&[(channel, phase, Act::Hang)]);
            if phase == Phase::Dial {
                test.start(channel);
            } else {
                test.open(channel);
                test.channels.send(channel, &[3]).unwrap();
            }
            if phase != Phase::Finish {
                test.wait("the phase", || lock(&test.fake.seen).contains(&(channel, phase)));
            }
            test.close();
            assert_eq!(test.channels.info(channel).reason, Reason::None, "{channel:?} {phase:?}");
        }
    }
}

#[test]
fn a_failure_in_every_phase_ends_the_channel_with_its_reason() {
    for channel in [Channel::Bnet, Channel::Realm, Channel::Game] {
        for phase in [Phase::Dial, Phase::Read, Phase::Send] {
            let test = Test::new(&[(channel, phase, Act::Fail(Reason::Banned))]);
            test.start(channel);
            if phase == Phase::Send {
                test.wait("open", || test.state(channel) == State::Open);
                test.channels.send(channel, &[3]).unwrap();
            }
            test.wait("the end", || test.state(channel) == State::Ended);
            let info = test.channels.info(channel);
            assert_eq!((info.reason, info.detail), (Reason::Banned, 7), "{channel:?} {phase:?}");
            assert!(test.lines().iter().any(|line| line.ends_with("ended: as planned (Banned, 7)")));
            // Its threads go without a close; those of the chat server stay for the realm.
            if channel == Channel::Realm {
                test.channels.close(Channel::Bnet);
            }
            assert!(test.client.threads.wait(LONG));
            // And it can be opened again.
            lock(&test.fake.plan).clear();
            test.channels.close(Channel::Bnet);
            test.open(channel);
            test.close();
        }
    }
}

#[test]
fn a_panic_ends_everything_and_nothing_more() {
    for channel in [Channel::Bnet, Channel::Realm, Channel::Game] {
        for phase in [Phase::Dial, Phase::Read, Phase::Send, Phase::Finish] {
            let test = Test::new(&[(channel, phase, Act::Panic)]);
            test.start(channel);
            if matches!(phase, Phase::Send | Phase::Finish) {
                test.wait("open", || test.state(channel) == State::Open);
                test.channels.send(channel, &[3]).unwrap();
            }
            if phase == Phase::Finish {
                test.channels.close(channel);
                test.wait("the fault", || test.lines().iter().any(|line| line.starts_with("a fault")));
            } else {
                test.wait("the end", || test.state(channel) == State::Ended);
                assert_eq!(test.channels.info(channel).reason, Reason::Internal, "{channel:?} {phase:?}");
            }
            assert!(test.client.threads.wait(LONG));
            lock(&test.fake.plan).clear();
            test.channels.close(Channel::Bnet);
            test.open(channel);
            test.close();
        }
    }
}

#[test]
fn what_was_taken_before_a_close_still_goes_out() {
    // Longer than a reader's turn altogether.
    let test = Test::new(&[(Channel::Game, Phase::Send, Act::Slow)]);
    test.open(Channel::Game);
    let last: Vec<Vec<u8>> = (0..50).map(|n| vec![0x10, n]).chain([vec![0x69]]).collect();
    last.iter().for_each(|frame| test.channels.send(Channel::Game, frame).unwrap());
    test.close();
    assert_eq!(test.fake.sent(Channel::Game), last);
    assert_eq!(*lock(&test.fake.finished), [Channel::Game]);
}

#[test]
fn signing_out_ends_all_and_lets_the_next_one_in() {
    let test = Test::new(&[(Channel::Bnet, Phase::Dial, Act::Hang)]);
    test.client.sign_out();
    test.start(Channel::Bnet);
    test.wait("the sign-in", || !lock(&test.fake.seen).is_empty());
    test.client.sign_out();
    assert!(test.client.threads.wait(Duration::ZERO));
    assert_eq!((test.state(Channel::Bnet), test.client.signed_in()), (State::Closed, None));
    lock(&test.fake.plan).clear();
    test.open(Channel::Realm);
    test.open(Channel::Game);
    test.client.sign_out();
    for channel in [Channel::Bnet, Channel::Realm, Channel::Game] {
        assert_eq!(test.state(channel), State::Closed, "{channel:?}");
    }
    assert_eq!(test.client.signed_in(), None);
    test.open(Channel::Bnet);
    assert_eq!(test.client.signed_in().map(|who| who.name), Some("Guest".into()));
    test.close();
}

#[test]
fn login_info_carries_class7() {
    assert_eq!(size_of::<LoginInfo>(), 40);
    for (class7, bits) in [(false, 0), (true, LOGIN_CLASS7)] {
        let test = Test::new(&[]);
        test.fake.class7.store(class7, Ordering::SeqCst);
        test.open(Channel::Bnet);
        let info = login_info(&test.client.signed_in().unwrap());
        assert_eq!((info.struct_size, info.reserved), (40, bits));
        assert_eq!(info.account[..6], *b"Guest\0");
        test.close();
    }
}

#[test]
fn an_end_waits_for_a_sign_in_that_just_begins() {
    let test = Test::new(&[(Channel::Bnet, Phase::Dial, Act::Hang)]);
    let (go, hold) = mpsc::channel();
    *lock(&test.fake.hold) = Some(hold);
    std::thread::scope(|scope| {
        let begins = scope.spawn(|| test.client.sign_in(guest()));
        test.wait("the beginning", || !lock(&test.fake.seen).is_empty());
        let ends = scope.spawn(|| test.client.close());
        std::thread::sleep(Duration::from_millis(50));
        assert!(!ends.is_finished(), "it missed a thread");
        go.send(()).unwrap();
        assert_eq!(begins.join().unwrap(), Ok(()));
        ends.join().unwrap();
    });
    assert!(test.client.threads.wait(Duration::ZERO));
    // The channels serve the next client; this one does nothing any more.
    test.channels.unshut();
    assert_eq!(test.client.sign_in(guest()), Err(CallError::State));
    assert_eq!(test.client.open_channel(Channel::Game), Err(CallError::State));
}

#[test]
fn the_threads_beside_count_and_a_second_wait_goes_on() {
    let test = Test::new(&[]);
    *lock(&test.fake.beside) = Some(Duration::from_millis(300));
    test.open(Channel::Game);
    test.channels.close(Channel::Game);
    assert!(!test.client.threads.wait(Duration::from_millis(1)));
    assert_ne!(test.client.threads.count_handles(), 0);
    assert!(test.client.threads.wait(LONG));
    assert!(test.fake.beside_gone.load(Ordering::SeqCst));
    assert_eq!(test.client.threads.count_handles(), 0);
}

#[test]
fn a_late_opening_takes_nothing_from_the_next_one() {
    let slot = Mutex::new(None);
    for (number, new) in [(2, 'b'), (1, 'a')] {
        keep(&slot, number, new);
    }
    assert_eq!(*lock(&slot), Some((2, 'b')));
    keep(&slot, 3, 'c');
    assert_eq!(*lock(&slot), Some((3, 'c')));
}

#[test]
fn tables_come_before_a_game() {
    let test = Test::new(&[]);
    assert_eq!(test.client.set_table(TableKind::Skills, vec![1, 2, 3]), Err(CallError::Argument));
    assert_eq!(test.client.set_table(TableKind::Skills, vec![1, 2]), Ok(()));
    test.open(Channel::Game);
    assert_eq!(test.client.set_table(TableKind::Skills, vec![3, 4]), Err(CallError::State));
    test.channels.close(Channel::Game);
    assert_eq!(test.client.set_table(TableKind::Skills, vec![3, 4]), Ok(()));
    assert_eq!(lock(&test.client.tables).rows(TableKind::Skills).unwrap().next(), Some(&[3, 4][..]));
    test.close();
}

#[test]
fn a_game_goes_through_the_translator() {
    let test = Test::new(&[]);
    *lock(&test.fake.beat) = Some(Duration::from_secs(1));
    // Both are there before the first beat.
    for frame in [[0x02], [0x04]] {
        test.fake.say(Channel::Game, &frame);
    }
    test.open(Channel::Game);
    assert_eq!(test.read(Channel::Game), Ok(vec![0x04]));
    assert_eq!(test.read(Channel::Game), Ok(vec![0x02]), "held back until nothing came");
    test.fake.say(Channel::Game, &[0x01]);
    assert_eq!(test.read(Channel::Game), Ok(vec![0x01]));
    test.channels.send(Channel::Game, &[0x03]).unwrap();
    assert_eq!(test.read(Channel::Game), Ok(vec![0xA3]));
    test.wait("sent", || test.fake.sent(Channel::Game) == [[0xA1], [0x03]]);
    test.fake.say(Channel::Game, &[0x67]);
    test.wait("the end", || test.state(Channel::Game) == State::Ended);
    assert_eq!(test.channels.info(Channel::Game).reason, Reason::NotTranslatable);
    assert!(test.client.threads.wait(LONG));
    assert!(test.lines().iter().any(|line| line == "left out 3 of the server's 0x5f: no such thing"));
    test.close();
}

/// Leaves out this many different things.
struct LeavesOut(usize);

impl Translator for LeavesOut {
    fn server_message(&mut self, _: ServerMessage<'_>, _: &mut Output) -> Result<(), Fault> {
        Ok(())
    }

    fn engine_message(&mut self, _: &[u8], _: &mut Output) -> Result<(), Fault> {
        Ok(())
    }

    fn idle(&mut self, _: u64, _: &mut Output) -> Result<(), Fault> {
        Ok(())
    }

    fn skipped(&self) -> Vec<Skipped> {
        (0..self.0).map(|n| Skipped { from_server: true, id: n as u8, why: "no such thing", count: n as u64 + 1 }).collect()
    }
}

#[test]
fn a_game_s_end_accounts_for_all_it_left_out() {
    let lines = |count| {
        let test = Test::new(&[]);
        test.log.line("before");
        let node = || Box::new(Node(Arc::clone(&test.fake), Vec::new()));
        drop(play::line(node(), node(), Box::new(LeavesOut(count)), Features::default(), false, Arc::clone(&test.log)));
        let lines = test.lines();
        test.close();
        lines
    };
    for count in [0, 25, 128] {
        let lines = lines(count);
        assert_eq!(lines.len(), count + 1);
        assert_eq!(lines[0], "before", "the log has room for all");
        for (n, line) in lines[1..].iter().enumerate() {
            assert_eq!(*line, format!("left out {} of the server's {n:#04x}: no such thing", n + 1));
        }
    }
    let lines = lines(200);
    assert_eq!(lines.len(), 1 + 128 + 1);
    assert_eq!(lines[0], "before");
    assert_eq!(lines[129], "and 72 more skipped entries");
}

#[test]
fn the_translator_s_answer_waits_for_no_beat() {
    let test = Test::new(&[]);
    *lock(&test.fake.beat) = Some(2 * LONG);
    test.open(Channel::Game);
    test.fake.say(Channel::Game, &[0x01]);
    test.wait("the answer", || test.fake.sent(Channel::Game) == [[0xA1]]);
    test.close();
}

#[test]
fn what_was_held_back_comes_although_the_engine_sends_all_the_time() {
    let test = Test::new(&[]);
    *lock(&test.fake.beat) = Some(2 * LONG);
    test.open(Channel::Game);
    for frame in [[0x02], [0x04]] {
        test.fake.say(Channel::Game, &frame);
    }
    assert_eq!(test.read(Channel::Game), Ok(vec![0x04]));
    test.channels.send(Channel::Game, &[0x10]).unwrap();
    assert_eq!(test.read(Channel::Game), Ok(vec![0x02]));
    test.close();
}

#[test]
fn a_server_that_takes_no_answers_ends_the_game() {
    let test = Test::new(&[(Channel::Game, Phase::Send, Act::Hang)]);
    test.open(Channel::Game);
    // 8 KiB of answers each.
    (0..40).for_each(|_| test.fake.say(Channel::Game, &[0x05]));
    test.wait("the end", || test.state(Channel::Game) == State::Ended);
    assert_eq!(test.channels.info(Channel::Game).reason, Reason::Lost);
    test.close();
}

#[test]
fn answers_that_are_taken_count_no_more() {
    let test = Test::new(&[]);
    test.open(Channel::Game);
    for turn in 1..=40 {
        test.fake.say(Channel::Game, &[0x05]);
        test.wait("the answers", || test.fake.sent(Channel::Game).len() == turn * 32);
    }
    assert_eq!(test.state(Channel::Game), State::Open);
    test.close();
}

#[test]
fn the_translator_s_last_answer_goes_out_before_the_end() {
    let (test, stop) = (Test::new(&[]), Stop::new());
    let dial = FakeRealm(Arc::clone(&test.fake), Arc::clone(&test.log)).game(Arc::default());
    let (_, Line { mut reader, mut sender, .. }) = dial(&stop, Instant::now()).unwrap();
    let turn = test.client.threads.turn(test.channels.open(Channel::Game).unwrap(), &stop, LONG);
    test.fake.say(Channel::Game, &[0x01]);
    reader.read(&turn).unwrap();
    assert!(test.fake.sent(Channel::Game).is_empty());
    sender.finish(&turn).unwrap();
    assert_eq!(test.fake.sent(Channel::Game), [[0xA1]]);
}

#[test]
fn a_panic_in_the_translator_is_caught() {
    let test = Test::new(&[]);
    test.open(Channel::Game);
    test.fake.say(Channel::Game, &[0x66]);
    test.wait("the end", || test.state(Channel::Game) == State::Ended);
    assert_eq!(test.channels.info(Channel::Game).reason, Reason::Internal);
    test.close();
}

/// Welcome of the server's player-pages with this verdict.
fn welcome(verdict: u8) -> Vec<u8> {
    [&[0xEC, 101, 0, 1, 0, verdict, 1][..], &[0; 16]].concat()
}

#[test]
fn the_charm_page_begins_in_the_world() {
    let test = Test::new(&[]);
    *lock(&test.fake.beat) = Some(2 * LONG);
    assert!(!test.client.has_pages());
    test.open(Channel::Game);
    assert!(test.client.has_pages());
    test.channels.send(Channel::Game, &[0x68]).unwrap();
    test.channels.send(Channel::Game, &[0x6B]).unwrap();
    test.wait("Hello", || test.fake.sent(Channel::Game).len() == 3);
    let sent = test.fake.sent(Channel::Game);
    assert_eq!((&sent[0][..], &sent[1][..], &sent[2][..3]), (&[0x68][..], &[0x6B][..], &[0xEC, 1, 0][..]));
    // What the translator holds comes first.
    test.fake.say(Channel::Game, &[0x02]);
    test.fake.say(Channel::Game, &welcome(0));
    assert_eq!(test.read(Channel::Game), Ok(vec![0x02]));
    let frame = test.read(Channel::Game).unwrap();
    assert_eq!((&frame[..5], &frame[5..]), (&[0xEC, 6, 0, 22, 0][..], &welcome(0)[1..]));
    let asked = [0xEC, 6, 0, 13, 0, 2, 0, 1, 0, 0, 0, 9, 0, 0, 0, 3, 0, 0];
    test.channels.send(Channel::Game, &asked).unwrap();
    test.wait("the move", || test.fake.sent(Channel::Game).len() == 4);
    // The same number again would never get an answer.
    test.channels.send(Channel::Game, &asked).unwrap();
    test.wait("the end", || test.state(Channel::Game) == State::Ended);
    assert_eq!(test.channels.info(Channel::Game).reason, Reason::Internal);
    assert!(!test.client.has_pages());
    test.close();
}

#[test]
fn a_refused_charm_page_is_gone_and_the_game_goes_on() {
    let test = Test::new(&[]);
    test.open(Channel::Game);
    test.channels.send(Channel::Game, &[0x6B]).unwrap();
    test.wait("Hello", || test.fake.sent(Channel::Game).len() == 2);
    test.fake.say(Channel::Game, &welcome(1));
    test.wait("the refusal", || !test.client.has_pages());
    test.fake.say(Channel::Game, &[0x04]);
    assert_eq!(test.read(Channel::Game), Ok(vec![0x04]));
    test.close();
}

#[test]
fn the_app_tells_about_its_network() {
    let test = Test::new(&[]);
    test.client.network_changed();
    assert_eq!(*lock(&test.fake.networks), 1);
}

const ALL_MODS: Mods = Mods { dev_menu: true, vendor_refresh: true, belt_refill: true, stash_send: false };
const OPTIONAL: [ModChannel; 3] = [ModChannel::DevMenu, ModChannel::VendorRefresh, ModChannel::BeltRefill];

/// A frame for the node: a payload of an optional mod.
fn from_server(channel: ModChannel, payload: &[u8]) -> Vec<u8> {
    [&[0xED, channel.local().unwrap() as u8][..], payload].concat()
}

/// The frame as the engine gets and sends it.
fn framed(channel: ModChannel, payload: &[u8]) -> Vec<u8> {
    let local = channel.local().unwrap().to_le_bytes();
    [&[0xEC, local[0], local[1], payload.len() as u8, 0][..], payload].concat()
}

/// A good reply of each optional mod.
fn replies() -> [(ModChannel, Vec<u8>); 3] {
    [
        (ModChannel::DevMenu, vec![0x80, 2, 0, 2, b'o', b'k']),
        (ModChannel::VendorRefresh, vec![2, 0, 9, 0, 0, 0, 12, 0, 1, 0, 0, 0, 0]),
        (ModChannel::BeltRefill, vec![0x81, 1]),
    ]
}

#[test]
fn what_is_held_back_comes_before_a_mod_s_reply() {
    let test = Test::new(&[]);
    *lock(&test.fake.mods) = ALL_MODS;
    *lock(&test.fake.beat) = Some(2 * LONG);
    for (channel, reply) in replies() {
        test.fake.say(Channel::Game, &[0x02]);
        test.fake.say(Channel::Game, &from_server(channel, &reply));
    }
    test.open(Channel::Game);
    for (channel, reply) in replies() {
        assert_eq!(test.read(Channel::Game), Ok(vec![0x02]), "{channel:?}");
        assert_eq!(test.read(Channel::Game), Ok(framed(channel, &reply)));
    }
    test.close();
}

#[test]
fn a_broken_or_ungranted_reply_is_left_out_and_the_game_goes_on() {
    for mods in [ALL_MODS, Mods::default()] {
        let test = Test::new(&[]);
        *lock(&test.fake.mods) = mods;
        test.open(Channel::Game);
        for channel in OPTIONAL {
            test.fake.say(Channel::Game, &from_server(channel, &[0x55]));
        }
        if mods == Mods::default() {
            replies().iter().for_each(|(channel, reply)| test.fake.say(Channel::Game, &from_server(*channel, reply)));
        }
        test.fake.say(Channel::Game, &[0x04]);
        assert_eq!(test.read(Channel::Game), Ok(vec![0x04]));
        assert_eq!(test.state(Channel::Game), State::Open);
        test.channels.close(Channel::Game);
        assert!(test.client.threads.wait(LONG));
        let count = if mods == ALL_MODS { 3 } else { 6 };
        let line = format!("left out {count} broken messages of the server's mods");
        assert!(test.lines().contains(&line));
        test.close();
    }
}

#[test]
fn the_engine_s_requests_go_to_their_mods() {
    let test = Test::new(&[]);
    *lock(&test.fake.mods) = ALL_MODS;
    test.open(Channel::Game);
    for channel in OPTIONAL {
        test.channels.send(Channel::Game, &framed(channel, &[1, 2])).unwrap();
    }
    test.wait("sent", || test.fake.sent(Channel::Game).len() == 3);
    let want: Vec<_> = OPTIONAL.iter().map(|&channel| from_server(channel, &[1, 2])).collect();
    assert_eq!(test.fake.sent(Channel::Game), want);
    test.close();
}

#[test]
fn a_request_of_an_ungranted_mod_is_dropped() {
    let test = Test::new(&[]);
    test.open(Channel::Game);
    for channel in OPTIONAL {
        test.channels.send(Channel::Game, &framed(channel, &[1])).unwrap();
    }
    test.channels.send(Channel::Game, &[0x10]).unwrap();
    test.wait("sent", || test.fake.sent(Channel::Game) == [[0x10]]);
    assert_eq!(test.state(Channel::Game), State::Open);
    test.channels.close(Channel::Game);
    assert!(test.client.threads.wait(LONG));
    assert!(test.lines().iter().any(|line| line == "left out 3 messages of mods that this game doesn't have"));
    test.close();
}

#[test]
fn the_mods_are_of_the_open_game_only() {
    let test = Test::new(&[]);
    let has = |test: &Test| OPTIONAL.map(|channel| test.client.has(channel));
    *lock(&test.fake.mods) = Mods { vendor_refresh: true, ..Mods::default() };
    assert_eq!(has(&test), [false; 3]);
    test.open(Channel::Game);
    assert_eq!(has(&test), [false, true, false]);
    assert!(!test.client.has(ModChannel::PlayerPages) && !test.client.has(ModChannel::WideStates));
    test.channels.close(Channel::Game);
    assert_eq!(has(&test), [false; 3]);
    *lock(&test.fake.mods) = Mods { dev_menu: true, ..Mods::default() };
    test.client.open_channel(Channel::Game).unwrap();
    test.wait("open", || test.state(Channel::Game) == State::Open);
    assert_eq!(has(&test), [true, false, false]);
    test.close();
}
