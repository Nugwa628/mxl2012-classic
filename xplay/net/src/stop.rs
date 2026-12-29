//! The token that ends running calls from another thread.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::sync::{Arc, Condvar, Mutex, PoisonError};
use std::time::Duration;

use crate::{Ended, lock};

type Wake = Box<dyn FnOnce() + Send>;

/// `stop()` makes every running call that has a clone of this token return at once, and each later one too.
#[derive(Clone, Default)]
pub struct Stop(Arc<Shared>);

#[derive(Default)]
struct Shared {
    state: Mutex<State>,
    stopped: Condvar,
    alone: Condvar,
}

#[derive(Default)]
struct State {
    stopped: bool,
    next: u64,
    wakes: Vec<(u64, Wake)>,
    /// Threads that go on for a while after the call that needed them.
    beside: usize,
}

/// Holds a wake-up in place; without it the wake-up is forgotten.
#[must_use]
pub struct OnStop {
    shared: Arc<Shared>,
    id: u64,
}

impl Drop for OnStop {
    fn drop(&mut self) {
        lock(&self.shared.state).wakes.retain(|(id, _)| *id != self.id);
    }
}

/// Belongs to a thread that runs beside a call, see [`Stop::beside`].
pub struct Beside(Arc<Shared>);

impl Drop for Beside {
    fn drop(&mut self) {
        lock(&self.0.state).beside -= 1;
        self.0.alone.notify_all();
    }
}

impl Stop {
    /// For a thread that nothing can end early: it holds this until it is done.
    pub fn beside(&self) -> Beside {
        lock(&self.0.state).beside += 1;
        Beside(Arc::clone(&self.0))
    }

    /// Waits until every thread is gone that a call with this token has started.
    pub fn wait_alone(&self) {
        let waited = self.0.alone.wait_while(lock(&self.0.state), |state| state.beside > 0);
        drop(waited.unwrap_or_else(PoisonError::into_inner));
    }

    pub fn new() -> Self {
        Self::default()
    }

    pub fn stop(&self) {
        let wakes = {
            let mut state = lock(&self.0.state);
            state.stopped = true;
            std::mem::take(&mut state.wakes)
        };
        self.0.stopped.notify_all();
        // Outside the lock: a wake-up may drop what holds an `OnStop`.
        for (_, wake) in wakes {
            wake();
        }
    }

    pub fn is_stopped(&self) -> bool {
        lock(&self.0.state).stopped
    }

    pub fn check(&self) -> Result<(), Ended> {
        if self.is_stopped() { Err(Ended::stopped()) } else { Ok(()) }
    }

    /// Runs `wake` on the stopping thread, unless the result is dropped before. It must not wait.
    pub fn on_stop(&self, wake: impl FnOnce() + Send + 'static) -> Result<OnStop, Ended> {
        let mut state = lock(&self.0.state);
        if state.stopped {
            return Err(Ended::stopped());
        }
        let id = state.next;
        state.next += 1;
        state.wakes.push((id, Box::new(wake)));
        Ok(OnStop { shared: Arc::clone(&self.0), id })
    }

    /// Waits for `time`, or fails as soon as it is stopped.
    pub fn pause(&self, time: Duration) -> Result<(), Ended> {
        let state = lock(&self.0.state);
        let waited = self.0.stopped.wait_timeout_while(state, time, |state| !state.stopped);
        let stopped = waited.unwrap_or_else(PoisonError::into_inner).0.stopped;
        if stopped { Err(Ended::stopped()) } else { Ok(()) }
    }
}

#[cfg(test)]
mod tests {
    use std::sync::mpsc;
    use std::thread;
    use std::time::Instant;

    use super::*;

    #[test]
    fn a_wake_runs_once_and_not_after_its_guard_is_gone() {
        let (send, woken) = mpsc::channel();
        let stop = Stop::new();
        let kept = stop
            .on_stop({
                let send = send.clone();
                move || send.send("kept").unwrap()
            })
            .unwrap();
        drop(stop.on_stop(move || send.send("dropped").unwrap()).unwrap());
        stop.clone().stop();
        stop.stop();
        assert_eq!(woken.try_iter().collect::<Vec<_>>(), ["kept"]);
        drop(kept);
        assert!(stop.on_stop(|| ()).is_err_and(|ended| ended.is_stopped()));
    }

    #[test]
    fn a_wake_may_drop_its_own_guard() {
        let stop = Stop::new();
        let slot = Arc::new(Mutex::new(None));
        let guard = stop
            .on_stop({
                let slot = Arc::clone(&slot);
                move || drop(lock(&slot).take())
            })
            .unwrap();
        *lock(&slot) = Some(guard);
        stop.stop();
        assert!(lock(&slot).is_none());
    }

    #[test]
    fn it_waits_for_the_threads_beside() {
        let stop = Stop::new();
        stop.wait_alone();
        let (go, wait) = mpsc::channel::<()>();
        let (first, second) = (stop.beside(), stop.clone().beside());
        let threads = [first, second].map(|beside| {
            let stop = stop.clone();
            move || {
                assert!(stop.pause(Duration::from_secs(60)).is_err());
                drop(beside);
            }
        });
        let running = threads.map(thread::spawn);
        let waiter = thread::spawn({
            let stop = stop.clone();
            move || {
                stop.wait_alone();
                drop(go);
            }
        });
        assert_eq!(wait.recv_timeout(Duration::from_millis(50)), Err(mpsc::RecvTimeoutError::Timeout));
        stop.stop();
        assert_eq!(wait.recv_timeout(Duration::from_secs(20)), Err(mpsc::RecvTimeoutError::Disconnected));
        waiter.join().unwrap();
        running.into_iter().for_each(|thread| thread.join().unwrap());
    }

    #[test]
    fn a_pause_ends_with_the_stop() {
        let stop = Stop::new();
        let (send, started) = mpsc::channel();
        let waiter = thread::spawn({
            let stop = stop.clone();
            move || {
                send.send(()).unwrap();
                stop.pause(Duration::from_secs(60))
            }
        });
        started.recv().unwrap();
        // Time to begin waiting; a waiter that is later than this passes too.
        assert_eq!(Stop::new().pause(Duration::from_millis(50)), Ok(()));
        let stopping = Instant::now();
        stop.stop();
        assert!(waiter.join().unwrap().is_err());
        assert!(stopping.elapsed() < Duration::from_secs(20));
    }
}
