//! The three channels: states, queues, and who waits for them. No sockets here.
//!
//! One lock for all of it, never held while a call waits. The connection's threads hold an [`Opening`]; once the channel was
//! ended, closed or opened anew it is over and nothing they do reaches the channel any more.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::VecDeque;
use std::sync::{Condvar, Mutex, MutexGuard, PoisonError};
use std::time::Duration;

use xplay_core::abi::{CallError, Channel, Reason, State};

pub const SEND_ROOM: usize = 256 * 1024;
const RECEIVE_ROOM: usize = 4 * 1024 * 1024;
const LONGEST_WAIT: Duration = Duration::from_secs(1);

/// One opening of a channel.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Opening {
    pub channel: Channel,
    /// As `opened` of [`Info`].
    pub number: u32,
}

/// Runs once when an opening is over before it was open, on the thread that ends it, without the lock. It must not wait.
type OnOver = Box<dyn FnOnce() + Send>;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Info {
    pub state: State,
    pub reason: Reason,
    pub detail: u32,
    pub opened: u32,
    pub waiting: usize,
}

/// What a sending thread does next.
#[derive(Debug, PartialEq, Eq)]
pub enum Work {
    Send(Vec<u8>),
    /// Nothing came in the given time, or somebody called [`Channels::wake_sender`].
    Idle,
    /// The last of it. Closed by the engine: these frames still go out. None when it ended otherwise.
    Over(Option<VecDeque<Vec<u8>>>),
}

/// What [`Channels::recv`] gives besides the size: a frame that does not fit stays.
pub type Received = (usize, Result<(), CallError>);

#[derive(Default)]
struct Queue {
    frames: VecDeque<Vec<u8>>,
    bytes: usize,
}

impl Queue {
    fn push(&mut self, frame: &[u8], room: usize) -> bool {
        let fits = self.bytes + frame.len() <= room;
        if fits {
            self.bytes += frame.len();
            self.frames.push_back(frame.to_vec());
        }
        fits
    }

    fn pop(&mut self) -> Option<Vec<u8>> {
        let frame = self.frames.pop_front()?;
        self.bytes -= frame.len();
        Some(frame)
    }
}

struct Slot {
    state: State,
    reason: Reason,
    detail: u32,
    opened: u32,
    received: Queue,
    sent: Queue,
    /// Of the last opening that the engine closed, until its sender takes them.
    parting: Option<(u32, VecDeque<Vec<u8>>)>,
    has_reader: bool,
    wake_sender: bool,
    on_over: Option<OnOver>,
}

impl Default for Slot {
    fn default() -> Self {
        Self {
            state: State::Closed,
            reason: Reason::None,
            detail: 0,
            opened: 0,
            received: Queue::default(),
            sent: Queue::default(),
            parting: None,
            has_reader: false,
            wake_sender: false,
            on_over: None,
        }
    }
}

impl Slot {
    fn is_live(&self) -> bool {
        matches!(self.state, State::Opening | State::Open)
    }
}

#[derive(Default)]
struct Slots {
    bnet: Slot,
    realm: Slot,
    game: Slot,
    /// xp_close has begun: nothing opens any more.
    shut: bool,
}

impl Slots {
    fn get(&mut self, channel: Channel) -> &mut Slot {
        match channel {
            Channel::Bnet => &mut self.bnet,
            Channel::Realm => &mut self.realm,
            Channel::Game => &mut self.game,
        }
    }

    /// The slot, if this opening is not over.
    fn live(&mut self, opening: Opening) -> Option<&mut Slot> {
        let slot = self.get(opening.channel);
        (slot.is_live() && slot.opened == opening.number).then_some(slot)
    }

    fn end(&mut self, channel: Channel, reason: Reason, detail: u32, over: &mut Vec<OnOver>) {
        let slot = self.get(channel);
        if !slot.is_live() {
            return;
        }
        slot.state = State::Ended;
        slot.reason = reason;
        slot.detail = detail;
        slot.sent = Queue::default();
        over.extend(slot.on_over.take());
        // Without the chat server there is no realm; a game goes on.
        if channel == Channel::Bnet {
            self.end(Channel::Realm, reason, detail, over);
        }
    }

    fn close(&mut self, channel: Channel, over: &mut Vec<OnOver>) {
        let slot = self.get(channel);
        let sent = std::mem::take(&mut slot.sent).frames;
        if slot.state == State::Open {
            slot.parting = Some((slot.opened, sent));
        }
        slot.state = State::Closed;
        slot.reason = Reason::None;
        slot.detail = 0;
        slot.received = Queue::default();
        over.extend(slot.on_over.take());
        if channel == Channel::Bnet {
            self.close(Channel::Realm, over);
        }
    }
}

#[derive(Default)]
pub struct Channels {
    slots: Mutex<Slots>,
    /// For readers: a frame, or another state.
    news: Condvar,
    /// For senders.
    work: Condvar,
}

impl Channels {
    fn lock(&self) -> MutexGuard<'_, Slots> {
        self.slots.lock().unwrap_or_else(PoisonError::into_inner)
    }

    /// Changes the slots, wakes everybody and then runs what waited for an end.
    fn change<T>(&self, change: impl FnOnce(&mut Slots, &mut Vec<OnOver>) -> T) -> T {
        let mut over = Vec::new();
        let result = change(&mut self.lock(), &mut over);
        self.news.notify_all();
        self.work.notify_all();
        for run in over {
            run();
        }
        result
    }

    /// `State` while the channel is live, for the realm without an open chat server, and once everything is shut.
    pub fn open(&self, channel: Channel) -> Result<Opening, CallError> {
        self.change(|slots, _| {
            let allowed = !slots.shut && (channel != Channel::Realm || slots.bnet.state == State::Open);
            let slot = slots.get(channel);
            if !allowed || slot.is_live() {
                return Err(CallError::State);
            }
            slot.state = State::Opening;
            slot.reason = Reason::None;
            slot.detail = 0;
            slot.opened = slot.opened.wrapping_add(1);
            slot.received = Queue::default();
            slot.sent = Queue::default();
            slot.on_over = None;
            Ok(Opening { channel, number: slot.opened })
        })
    }

    /// Runs `run` when this opening is over before it was open, at once if it is.
    pub fn on_over(&self, opening: Opening, run: impl FnOnce() + Send + 'static) {
        self.change(|slots, over| match slots.live(opening) {
            Some(slot) => slot.on_over = Some(Box::new(run)),
            None => over.push(Box::new(run)),
        });
    }

    /// The connection stands. False: the opening is over.
    pub fn opened(&self, opening: Opening) -> bool {
        let forgotten = self.change(|slots, _| {
            slots.live(opening).map(|slot| {
                slot.state = State::Open;
                slot.on_over.take()
            })
        });
        forgotten.is_some()
    }

    pub fn is_live(&self, opening: Opening) -> bool {
        self.lock().live(opening).is_some()
    }

    /// The other side, the network or a fault ends it. What it received before can still be read.
    pub fn end(&self, opening: Opening, reason: Reason, detail: u32) {
        self.change(|slots, over| {
            if slots.live(opening).is_some() {
                slots.end(opening.channel, reason, detail, over);
            }
        });
    }

    pub fn end_all(&self, reason: Reason) {
        self.change(|slots, over| Channel::ALL.iter().for_each(|&channel| slots.end(channel, reason, 0, over)));
    }

    /// The engine closes it. What it sent before still goes out, see [`Work::Over`].
    pub fn close(&self, channel: Channel) {
        self.change(|slots, over| slots.close(channel, over));
    }

    /// Closes everything; nothing opens until [`Channels::unshut`].
    pub fn shut(&self) {
        self.change(|slots, over| {
            slots.shut = true;
            Channel::ALL.iter().for_each(|&channel| slots.close(channel, over));
        });
    }

    pub fn unshut(&self) {
        self.lock().shut = false;
    }

    /// Makes [`Channels::work`] return at once.
    pub fn wake_sender(&self, opening: Opening) {
        if let Some(slot) = self.lock().live(opening) {
            slot.wake_sender = true;
        }
        self.work.notify_all();
    }

    /// A checked frame for the engine. False: the opening is over, also because the engine did not read for too long.
    pub fn give(&self, opening: Opening, frame: &[u8]) -> bool {
        let given = {
            let mut slots = self.lock();
            let Some(slot) = slots.live(opening) else { return false };
            slot.received.push(frame, RECEIVE_ROOM)
        };
        if given {
            self.news.notify_all()
        } else {
            self.end(opening, Reason::TooSlow, 0)
        }
        given
    }

    /// A checked frame of the engine.
    pub fn send(&self, channel: Channel, frame: &[u8]) -> Result<(), CallError> {
        {
            let mut slots = self.lock();
            let slot = slots.get(channel);
            match slot.state {
                State::Open => {}
                State::Ended => return Err(CallError::Ended),
                State::Closed | State::Opening => return Err(CallError::State),
            }
            if !slot.sent.push(frame, SEND_ROOM) {
                return Err(CallError::Full);
            }
        }
        self.work.notify_all();
        Ok(())
    }

    /// The next frame to send, waiting at most `wait` for one.
    pub fn work(&self, opening: Opening, wait: Duration) -> Work {
        let idle = |slots: &mut Slots| slots.live(opening).is_some_and(|slot| slot.sent.frames.is_empty() && !slot.wake_sender);
        let mut slots = self.work.wait_timeout_while(self.lock(), wait, idle).unwrap_or_else(PoisonError::into_inner).0;
        if let Some(slot) = slots.live(opening) {
            slot.wake_sender = false;
            return slot.sent.pop().map_or(Work::Idle, Work::Send);
        }
        let parting = slots.get(opening.channel).parting.take_if(|(number, _)| *number == opening.number);
        Work::Over(parting.map(|(_, frames)| frames))
    }

    /// `xp_recv`: the next frame into `buffer`, waiting at most `wait` and never more than a second.
    pub fn recv(&self, channel: Channel, buffer: &mut [u8], wait: Duration) -> Received {
        let mut slots = self.lock();
        let slot = slots.get(channel);
        if slot.has_reader {
            return (0, Err(CallError::Busy));
        }
        let opened = slot.opened;
        if slot.state == State::Open && slot.received.frames.is_empty() && !wait.is_zero() {
            slot.has_reader = true;
            let nothing = |slots: &mut Slots| {
                let slot = slots.get(channel);
                slot.opened == opened && slot.state == State::Open && slot.received.frames.is_empty()
            };
            let waited = self.news.wait_timeout_while(slots, wait.min(LONGEST_WAIT), nothing);
            slots = waited.unwrap_or_else(PoisonError::into_inner).0;
            slots.get(channel).has_reader = false;
        }
        let slot = slots.get(channel);
        if slot.opened != opened || matches!(slot.state, State::Closed | State::Opening) {
            return (0, Err(CallError::State));
        }
        let Some(size) = slot.received.frames.front().map(Vec::len) else {
            return (0, Err(if slot.state == State::Ended { CallError::Ended } else { CallError::Empty }));
        };
        let Some(room) = buffer.get_mut(..size) else { return (size, Err(CallError::Space)) };
        if let Some(frame) = slot.received.pop() {
            room.copy_from_slice(&frame);
        }
        (size, Ok(()))
    }

    pub fn info(&self, channel: Channel) -> Info {
        let mut slots = self.lock();
        let slot = slots.get(channel);
        Info {
            state: slot.state,
            reason: slot.reason,
            detail: slot.detail,
            opened: slot.opened,
            waiting: slot.received.frames.len(),
        }
    }
}

#[cfg(test)]
mod tests {
    use std::sync::atomic::{AtomicU32, Ordering};
    use std::sync::{Arc, mpsc};
    use std::thread;
    use std::time::Instant;

    use super::*;

    const NOW: Duration = Duration::ZERO;
    const LONG: Duration = Duration::from_secs(20);

    fn open(channels: &Channels, channel: Channel) -> Opening {
        let opening = channels.open(channel).unwrap();
        assert_eq!(channels.info(channel).state, State::Opening);
        assert!(channels.opened(opening));
        opening
    }

    fn all_open() -> (Channels, [Opening; 3]) {
        let channels = Channels::default();
        let openings = [Channel::Bnet, Channel::Realm, Channel::Game].map(|channel| open(&channels, channel));
        (channels, openings)
    }

    fn read(channels: &Channels, channel: Channel) -> Result<Vec<u8>, CallError> {
        let mut buffer = [0; 8192];
        let (size, result) = channels.recv(channel, &mut buffer, NOW);
        result.map(|()| buffer[..size].to_vec())
    }

    #[test]
    fn frames_keep_their_order_and_a_small_buffer_loses_none() {
        let (channels, [bnet, ..]) = all_open();
        assert_eq!(read(&channels, Channel::Bnet), Err(CallError::Empty));
        assert!(channels.give(bnet, &[1, 2, 3]) && channels.give(bnet, &[4]));
        assert_eq!(channels.recv(Channel::Bnet, &mut [0; 2], NOW), (3, Err(CallError::Space)));
        assert_eq!(channels.info(Channel::Bnet).waiting, 2);
        assert_eq!(read(&channels, Channel::Bnet), Ok(vec![1, 2, 3]));
        assert_eq!(read(&channels, Channel::Bnet), Ok(vec![4]));
        for n in 0..3 {
            channels.send(Channel::Bnet, &[n]).unwrap();
        }
        for n in 0..3 {
            assert_eq!(channels.work(bnet, NOW), Work::Send(vec![n]));
        }
        assert_eq!(channels.work(bnet, NOW), Work::Idle);
        channels.wake_sender(bnet);
        let start = Instant::now();
        assert_eq!(channels.work(bnet, LONG), Work::Idle);
        assert!(start.elapsed() < LONG);
    }

    #[test]
    fn an_ended_channel_still_hands_out_what_came_before() {
        let (channels, [_, realm, _]) = all_open();
        channels.give(realm, &[7]);
        channels.send(Channel::Realm, &[8]).unwrap();
        channels.end(realm, Reason::Lost, 5);
        channels.end(realm, Reason::Protocol, 6);
        let info = channels.info(Channel::Realm);
        assert_eq!((info.state, info.reason, info.detail, info.waiting), (State::Ended, Reason::Lost, 5, 1));
        assert_eq!(channels.send(Channel::Realm, &[8]), Err(CallError::Ended));
        assert_eq!(channels.work(realm, LONG), Work::Over(None));
        assert_eq!(read(&channels, Channel::Realm), Ok(vec![7]));
        assert_eq!(read(&channels, Channel::Realm), Err(CallError::Ended));
    }

    #[test]
    fn a_closed_channel_drops_what_waits_and_sends_what_was_taken() {
        let (channels, [.., game]) = all_open();
        channels.give(game, &[7]);
        channels.send(Channel::Game, &[0x69]).unwrap();
        channels.close(Channel::Game);
        let info = channels.info(Channel::Game);
        assert_eq!((info.state, info.reason, info.waiting), (State::Closed, Reason::None, 0));
        assert_eq!(read(&channels, Channel::Game), Err(CallError::State));
        assert_eq!(channels.send(Channel::Game, &[1]), Err(CallError::State));
        assert_eq!(channels.work(game, LONG), Work::Over(Some([vec![0x69]].into())));
        assert_eq!(channels.work(game, LONG), Work::Over(None));
    }

    #[test]
    fn an_old_opening_can_do_nothing_to_a_new_one() {
        let (channels, [.., old]) = all_open();
        channels.send(Channel::Game, &[1]).unwrap();
        channels.close(Channel::Game);
        let new = open(&channels, Channel::Game);
        channels.send(Channel::Game, &[2]).unwrap();
        assert!(!channels.give(old, &[9]) && !channels.opened(old) && !channels.is_live(old));
        channels.end(old, Reason::Lost, 0);
        assert_eq!(channels.work(old, LONG), Work::Over(Some([vec![1]].into())));
        assert_eq!(channels.info(Channel::Game).state, State::Open);
        assert_eq!(channels.info(Channel::Game).opened, 2);
        assert_eq!(read(&channels, Channel::Game), Err(CallError::Empty));
        assert_eq!(channels.work(new, NOW), Work::Send(vec![2]));
    }

    #[test]
    fn the_chat_server_takes_the_realm_with_it_and_leaves_the_game() {
        let states = |channels: &Channels| [Channel::Bnet, Channel::Realm, Channel::Game].map(|c| channels.info(c).state);
        let (channels, [bnet, ..]) = all_open();
        channels.end(bnet, Reason::Lost, 0);
        assert_eq!(states(&channels), [State::Ended, State::Ended, State::Open]);
        assert_eq!(channels.info(Channel::Realm).reason, Reason::Lost);
        let (channels, _) = all_open();
        channels.close(Channel::Bnet);
        assert_eq!(states(&channels), [State::Closed, State::Closed, State::Open]);
        assert_eq!(channels.open(Channel::Realm), Err(CallError::State));
        channels.end_all(Reason::Internal);
        assert_eq!(states(&channels), [State::Closed, State::Closed, State::Ended]);
    }

    #[test]
    fn only_one_opening_at_a_time_and_none_after_the_end() {
        let channels = Channels::default();
        assert_eq!(channels.open(Channel::Realm), Err(CallError::State));
        let bnet = channels.open(Channel::Bnet).unwrap();
        assert_eq!(channels.open(Channel::Bnet), Err(CallError::State));
        assert_eq!(channels.open(Channel::Realm), Err(CallError::State), "not signed in yet");
        assert_eq!(channels.send(Channel::Bnet, &[1]), Err(CallError::State));
        assert_eq!(read(&channels, Channel::Bnet), Err(CallError::State));
        channels.shut();
        assert!(!channels.opened(bnet));
        assert_eq!(channels.open(Channel::Bnet), Err(CallError::State));
    }

    #[test]
    fn both_queues_have_an_end() {
        let (channels, [bnet, realm, _]) = all_open();
        let frame = [0; 8192];
        for _ in 0..SEND_ROOM / frame.len() {
            channels.send(Channel::Bnet, &frame).unwrap();
        }
        assert_eq!(channels.send(Channel::Bnet, &[1]), Err(CallError::Full));
        assert_eq!(channels.work(bnet, NOW), Work::Send(frame.to_vec()));
        channels.send(Channel::Bnet, &[1]).unwrap();
        for _ in 0..RECEIVE_ROOM / frame.len() {
            assert!(channels.give(realm, &frame));
        }
        assert!(!channels.give(realm, &[1]));
        assert_eq!(channels.info(Channel::Realm).reason, Reason::TooSlow);
        assert_eq!(channels.info(Channel::Realm).waiting, RECEIVE_ROOM / frame.len());
    }

    #[test]
    fn the_end_is_told_once_and_without_the_lock() {
        let told = Arc::new(AtomicU32::new(0));
        let channels = Arc::new(Channels::default());
        let tell = |by: u32| {
            let (told, channels) = (Arc::clone(&told), Arc::clone(&channels));
            move || {
                // Would hang with the lock held.
                channels.info(Channel::Game);
                told.fetch_add(by, Ordering::SeqCst);
            }
        };
        let game = channels.open(Channel::Game).unwrap();
        channels.on_over(game, tell(1));
        assert_eq!(told.load(Ordering::SeqCst), 0);
        channels.end(game, Reason::GameOver, 0);
        channels.close(Channel::Game);
        assert_eq!(told.load(Ordering::SeqCst), 1);
        channels.on_over(game, tell(10));
        assert_eq!(told.load(Ordering::SeqCst), 11);
        // Once open, its threads see the end themselves and have time to send the rest.
        let game = channels.open(Channel::Game).unwrap();
        channels.on_over(game, tell(100));
        assert!(channels.opened(game));
        channels.close(Channel::Game);
        assert_eq!(told.load(Ordering::SeqCst), 11);
    }

    /// Starts a reader and returns once it waits, then what `act` makes it return.
    fn woken_by(channel: Channel, act: impl FnOnce(&Channels, [Opening; 3])) -> Received {
        let (channels, openings) = all_open();
        let start = Instant::now();
        let received = thread::scope(|scope| {
            let (done, result) = mpsc::channel();
            let channels = &channels;
            let reader = scope.spawn(move || {
                let received = loop {
                    let received = channels.recv(channel, &mut [0; 64], LONG);
                    if received.1 != Err(CallError::Empty) {
                        break received;
                    }
                };
                done.send(received).unwrap();
            });
            while !channels.lock().get(channel).has_reader {
                thread::yield_now();
            }
            assert_eq!(channels.recv(channel, &mut [], NOW), (0, Err(CallError::Busy)));
            act(channels, openings);
            let received = result.recv_timeout(LONG).unwrap();
            reader.join().unwrap();
            received
        });
        assert!(start.elapsed() < LONG);
        received
    }

    #[test]
    fn a_waiting_reader_wakes_for_a_frame_an_end_and_a_close() {
        assert_eq!(woken_by(Channel::Game, |channels, [.., game]| assert!(channels.give(game, &[1, 2]))), (2, Ok(())));
        assert_eq!(
            woken_by(Channel::Realm, |channels, [bnet, ..]| channels.end(bnet, Reason::Lost, 0)),
            (0, Err(CallError::Ended))
        );
        assert_eq!(woken_by(Channel::Bnet, |channels, _| channels.shut()), (0, Err(CallError::State)));
        // Opened anew before the old reader looks: it must not take the new one's frames.
        let reopened = woken_by(Channel::Game, |channels, _| {
            let mut slots = channels.lock();
            slots.close(Channel::Game, &mut Vec::new());
            let slot = slots.get(Channel::Game);
            slot.state = State::Open;
            slot.opened += 1;
            assert!(slot.received.push(&[3], RECEIVE_ROOM));
            drop(slots);
            channels.news.notify_all();
        });
        assert_eq!(reopened, (0, Err(CallError::State)));
    }

    #[test]
    fn a_waiting_sender_wakes() {
        let (channels, [.., game]) = all_open();
        thread::scope(|scope| {
            let sender = scope.spawn(|| [channels.work(game, LONG), channels.work(game, LONG)]);
            channels.send(Channel::Game, &[1]).unwrap();
            channels.close(Channel::Game);
            // Closed before or after the sender looked, the frame comes once, and then the end does.
            match sender.join().unwrap() {
                [Work::Send(frame), Work::Over(Some(rest))] => assert!(frame == [1] && rest.is_empty()),
                [first, second] => assert_eq!((first, second), (Work::Over(Some([vec![1]].into())), Work::Over(None))),
            }
        });
    }

    #[test]
    fn nobody_waits_longer_than_a_second() {
        let (channels, _) = all_open();
        let start = Instant::now();
        assert_eq!(channels.recv(Channel::Game, &mut [0; 8], LONG), (0, Err(CallError::Empty)));
        assert!(start.elapsed() >= LONGEST_WAIT && start.elapsed() < LONG);
    }
}
