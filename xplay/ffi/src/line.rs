//! What a channel is connected to, and the two threads that serve it.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::panic::{AssertUnwindSafe, catch_unwind};
use std::sync::{Arc, Condvar, Mutex, MutexGuard, PoisonError, mpsc};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use xplay_core::abi::{Channel, Reason};
use xplay_net::{Ended, Stop};

use crate::channels::{Channels, Opening, Work};
use crate::log::Log;

/// A reading call returns at least this often, so that the reader notices a closed channel.
const WATCH: Duration = Duration::from_millis(250);
/// A connection that takes nothing for so long is gone.
const SENDING: Duration = Duration::from_secs(15);
/// For the last frames after the engine closed the channel; `xp_close` has 3 seconds for everything.
const PARTING: Duration = Duration::from_secs(1);

/// One call into a connection: how long it may take and where its frames go.
pub struct Turn<'a> {
    pub stop: &'a Stop,
    pub until: Instant,
    channels: &'a Channels,
    opening: Opening,
}

impl Turn<'_> {
    /// A checked frame for the engine. It goes nowhere once the channel is over.
    pub fn give(&self, frame: &[u8]) {
        self.channels.give(self.opening, frame);
    }

    /// Makes the sending thread call [`Sending::idle`].
    pub fn wake_sender(&self) {
        self.channels.wake_sender(self.opening);
    }
}

pub trait Reading: Send {
    /// Waits for the other side, at most until the turn is over, and gives what came.
    fn read(&mut self, turn: &Turn<'_>) -> Result<(), Ended>;
}

pub trait Sending: Send {
    /// A checked frame of the engine.
    fn send(&mut self, frame: &[u8], turn: &Turn<'_>) -> Result<(), Ended>;
    /// Nothing to send for the time of [`Line::beat`], or the reader woke this side.
    fn idle(&mut self, _: &Turn<'_>) -> Result<(), Ended> {
        Ok(())
    }
    /// The engine closed the channel and everything was sent: waits until the other side has it.
    fn finish(&mut self, _: &Turn<'_>) -> Result<(), Ended> {
        Ok(())
    }
}

/// A connection that stands.
pub struct Line {
    pub reader: Box<dyn Reading>,
    pub sender: Box<dyn Sending>,
    pub beat: Duration,
}

/// Makes a connection on the thread that calls it.
pub type Dial<T> = Box<dyn FnOnce(&Stop, Instant) -> Result<T, Ended> + Send>;

#[derive(Default)]
struct Crew {
    running: Mutex<(usize, Vec<JoinHandle<()>>)>,
    left: Condvar,
}

impl Crew {
    fn lock(&self) -> MutexGuard<'_, (usize, Vec<JoinHandle<()>>)> {
        self.running.lock().unwrap_or_else(PoisonError::into_inner)
    }
}

/// Counts a thread out, also when it panics.
struct Leaves(Arc<Crew>);

impl Drop for Leaves {
    fn drop(&mut self) {
        self.0.lock().0 -= 1;
        self.0.left.notify_all();
    }
}

/// Dropped when a sending thread is done.
struct Last {
    _sending: mpsc::Sender<()>,
    stop: Stop,
}

impl Drop for Last {
    fn drop(&mut self) {
        self.stop.stop();
    }
}

struct Alone(Stop);

impl Drop for Alone {
    fn drop(&mut self) {
        self.0.stop();
        self.0.wait_alone();
    }
}

/// All threads of one client.
#[derive(Clone)]
pub struct Threads {
    channels: Arc<Channels>,
    log: Arc<Log>,
    crew: Arc<Crew>,
}

fn name(channel: Channel) -> &'static str {
    match channel {
        Channel::Bnet => "bnet",
        Channel::Realm => "realm",
        Channel::Game => "game",
    }
}

const fn patience(channel: Channel) -> Duration {
    Duration::from_secs(match channel {
        Channel::Bnet | Channel::Game => 30,
        Channel::Realm => 15,
    })
}

impl Threads {
    pub fn new(channels: Arc<Channels>, log: Arc<Log>) -> Self {
        Self { channels, log, crew: Arc::default() }
    }

    /// Connects and serves the channel until it is over. Returns at once.
    pub fn serve(&self, opening: Opening, dial: Dial<Line>) {
        let stop = Stop::new();
        let stopper = stop.clone();
        self.channels.on_over(opening, move || stopper.stop());
        let this = self.clone();
        self.spawn(opening, move || {
            // Goes last: this thread counts for those that net started beside it.
            let _alone = Alone(stop.clone());
            match dial(&stop, Instant::now() + patience(opening.channel)) {
                Ok(line) => this.run(opening, line, &stop),
                Err(ended) => this.end(opening, &ended),
            }
        });
    }

    fn end(&self, opening: Opening, ended: &Ended) {
        // Its own end is no news, and one that nobody asked for would leave the channel open.
        if self.channels.is_live(opening) {
            let reason = if ended.is_stopped() { Reason::Internal } else { ended.reason };
            self.log.line(&format!("{} ended: {ended}", name(opening.channel)));
            self.channels.end(opening, reason, ended.detail);
        }
    }

    fn spawn(&self, opening: Opening, work: impl FnOnce() + Send + 'static) {
        {
            let mut running = self.crew.lock();
            running.1.retain(|handle| !handle.is_finished());
            running.0 += 1;
        }
        let leaves = Leaves(Arc::clone(&self.crew));
        let this = self.clone();
        // Without the lock: a thread that can't start counts itself out right here.
        let spawned = thread::Builder::new().name(format!("xplay-{}", name(opening.channel))).spawn(move || {
            let _leaves = leaves;
            if catch_unwind(AssertUnwindSafe(work)).is_err() {
                this.log.line("a fault inside the library ended all channels");
                this.channels.end_all(Reason::Internal);
            }
        });
        match spawned {
            Ok(handle) => self.crew.lock().1.push(handle),
            Err(_) => self.end(opening, &Ended::new(Reason::Internal, "the system gives no thread")),
        }
    }

    fn run(&self, opening: Opening, line: Line, stop: &Stop) {
        let Line { mut reader, sender, beat } = line;
        if !self.channels.opened(opening) {
            return;
        }
        self.log.line(&format!("{} open", name(opening.channel)));
        let (sending, sent) = mpsc::channel::<()>();
        let (this, stopper) = (self.clone(), stop.clone());
        self.spawn(opening, move || {
            // Also in a panic. The connection is good for nothing without this side, so the reader need not wait for its turn's end.
            let _last = Last { _sending: sending, stop: stopper.clone() };
            this.send(opening, sender, beat, &stopper);
        });
        while self.channels.is_live(opening) {
            if let Err(ended) = reader.read(&self.turn(opening, stop, WATCH)) {
                self.end(opening, &ended);
            }
        }
        // The sender goes by itself; it is stopped if it hangs in a frame that nobody takes.
        let _ = sent.recv_timeout(PARTING);
        stop.stop();
    }

    fn send(&self, opening: Opening, mut sender: Box<dyn Sending>, beat: Duration, stop: &Stop) {
        loop {
            let turn = |time| self.turn(opening, stop, time);
            let done = match self.channels.work(opening, beat) {
                Work::Send(frame) => sender.send(&frame, &turn(SENDING)),
                Work::Idle => sender.idle(&turn(SENDING)),
                Work::Over(None) => return,
                Work::Over(Some(frames)) => {
                    let last = turn(PARTING);
                    let sent = frames.iter().try_for_each(|frame| sender.send(frame, &last)).and_then(|()| sender.finish(&last));
                    if let Err(ended) = sent {
                        self.log.line(&format!("{} closed, and not everything was sent: {ended}", name(opening.channel)));
                    }
                    return;
                }
            };
            if let Err(ended) = done {
                return self.end(opening, &ended);
            }
        }
    }

    pub fn turn<'a>(&'a self, opening: Opening, stop: &'a Stop, time: Duration) -> Turn<'a> {
        Turn { stop, until: Instant::now() + time, channels: &self.channels, opening }
    }

    #[cfg(test)]
    pub fn count_handles(&self) -> usize {
        self.crew.lock().1.len()
    }

    /// Waits until every thread is gone. False: one still runs after `time`, and the next call can wait for it.
    pub fn wait(&self, time: Duration) -> bool {
        let waited = self.crew.left.wait_timeout_while(self.crew.lock(), time, |(count, _)| *count > 0);
        let mut running = waited.unwrap_or_else(PoisonError::into_inner).0;
        if running.0 > 0 {
            return false;
        }
        let handles = std::mem::take(&mut running.1);
        drop(running);
        // Each has left its work, so this only waits for the system to take it down.
        for handle in handles {
            let _ = handle.join();
        }
        true
    }
}
