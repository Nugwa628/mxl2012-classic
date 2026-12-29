//! Whole frames over one QUIC stream.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::io::{self, ErrorKind, Read, Write};
use std::net::Shutdown;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, TryLockError};
use std::time::{Duration, Instant};

use d2_transport::quic::{LISTENER_BUSY_ERROR_CODE, MCP_BUSY_ERROR_CODE, QuicConn, QuicStream};
use xplay_core::abi::{MAX_BNET_FRAME, MAX_REALM_FRAME, Reason};
use xplay_core::login::Secret;

use crate::{Dialer, Ended, OnStop, Stop, lock};

/// The transport takes no wait of zero, and what has already come should still be read at the deadline.
pub(crate) const LEAST_WAIT: Duration = Duration::from_millis(1);

/// How often a wait for a stream looks for a stop.
const STOP_LOOK: Duration = Duration::from_millis(50);

/// How long a call may take: until `until`, or until `stop`.
#[derive(Clone, Copy)]
pub(crate) struct Call<'a> {
    pub stop: &'a Stop,
    pub until: Instant,
}

impl Call<'_> {
    pub fn left(&self) -> Duration {
        self.until.saturating_duration_since(Instant::now())
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub(crate) enum Kind {
    /// The gateway's first stream, `FF id size body`. Its connection ends with it.
    Chat,
    /// A later stream, `size id body`. It ends alone.
    Realm,
}

pub(crate) struct Line {
    kind: Kind,
    conn: QuicConn,
    stream: QuicStream,
    /// The connection ends with the last of these.
    dialer: Dialer,
    /// This side ended the stream; its reader then sees the same as at the other side's good end.
    given_up: Arc<AtomicBool>,
}

/// Why a connection that has ended did so.
pub(crate) fn gone(conn: &QuicConn) -> Ended {
    match conn.close_code() {
        Some(LISTENER_BUSY_ERROR_CODE) => Ended::new(Reason::Unavailable, "the server is full"),
        Some(code) => Ended::new(Reason::Closed, "the server closed the connection").with_detail(code),
        None => Ended::new(Reason::Lost, "the connection is lost"),
    }
}

pub(crate) fn busy() -> Ended {
    Ended::new(Reason::Unavailable, "the gateway still holds the last realm stream").with_detail(MCP_BUSY_ERROR_CODE)
}

pub(crate) fn is_busy(ended: &Ended) -> bool {
    ended.reason == Reason::Unavailable && ended.detail == MCP_BUSY_ERROR_CODE
}

/// Opens a stream when the server lets it.
pub(crate) fn open_stream(conn: &QuicConn, call: Call<'_>) -> Result<QuicStream, Ended> {
    // Not on a thread of its own: a stream that opens when nobody waits any more would take the place and say nothing.
    loop {
        call.stop.check()?;
        match conn.open_bi_timeout(call.left().clamp(LEAST_WAIT, STOP_LOOK)) {
            Ok(stream) => return Ok(stream),
            Err(_) if conn.is_closed() => return Err(gone(conn)),
            Err(_) if call.left().is_zero() => return Err(Ended::new(Reason::NoAnswer, "the gateway takes no stream")),
            Err(_) => {}
        }
    }
}

/// Empties a buffer that held a secret, also behind its end.
pub(crate) fn wipe(buffer: &mut Vec<u8>) {
    let mut bytes = std::mem::take(buffer);
    bytes.resize(bytes.capacity(), 0);
    drop(Secret::new(bytes));
}

/// Writes until the deadline, but tries once in any case. Gives what did not go out.
fn write_until(
    mut bytes: &[u8],
    until: Instant,
    mut write: impl FnMut(&[u8], Duration) -> io::Result<usize>,
) -> io::Result<&[u8]> {
    let mut left = until.saturating_duration_since(Instant::now()).max(LEAST_WAIT);
    while !bytes.is_empty() && !left.is_zero() {
        match write(bytes, left) {
            Ok(count) => bytes = bytes.get(count..).unwrap_or_default(),
            Err(error) => match error.kind() {
                ErrorKind::Interrupted => {}
                ErrorKind::TimedOut | ErrorKind::WouldBlock => break,
                _ => return Err(error),
            },
        }
        left = until.saturating_duration_since(Instant::now());
    }
    Ok(bytes)
}

impl Line {
    fn twin(&self) -> Result<Self, Ended> {
        let stream = self.stream.try_clone().map_err(|_| Ended::new(Reason::Internal, "sharing a stream"))?;
        let (conn, dialer, given_up) = (self.conn.clone(), self.dialer.clone(), Arc::clone(&self.given_up));
        Ok(Self { kind: self.kind, conn, stream, dialer, given_up })
    }

    /// Never waits.
    fn end(&self) {
        match self.kind {
            Kind::Chat => self.conn.close(0, b""),
            // Fails only for a stream that has ended.
            Kind::Realm => drop(self.stream.shutdown(Shutdown::Both)),
        }
    }

    fn end_on(&self, stop: &Stop) -> Result<OnStop, Ended> {
        // Without the dialer: its end takes a moment, and the thread that stops may not wait.
        let wake = match self.kind {
            Kind::Chat => {
                let conn = self.conn.clone();
                stop.on_stop(move || conn.close(0, b""))
            }
            Kind::Realm => {
                let stream = self.stream.try_clone().map_err(|_| Ended::new(Reason::Internal, "sharing a stream"))?;
                stop.on_stop(move || drop(stream.shutdown(Shutdown::Both)))
            }
        };
        // A stop between two calls found nothing to end.
        wake.inspect_err(|_| self.end())
    }

    /// Why nothing more comes or goes. `finished`: the other side has said all it had to say.
    fn over(&self, stop: &Stop, finished: bool) -> Ended {
        if stop.is_stopped() {
            return Ended::stopped();
        }
        if self.conn.close_code().is_some() {
            return gone(&self.conn);
        }
        let code = self.stream.peer_error_code();
        if code == Some(MCP_BUSY_ERROR_CODE.into()) {
            return busy();
        }
        if code.is_some() || (finished && !self.given_up.load(Ordering::SeqCst)) {
            let code = code.map_or(0, |code| u32::try_from(code).unwrap_or(u32::MAX));
            return Ended::new(Reason::Closed, "the server closed the stream").with_detail(code);
        }
        gone(&self.conn)
    }

    fn write<'a>(&mut self, bytes: &'a [u8], call: Call<'_>) -> Result<&'a [u8], Ended> {
        let stream = &mut self.stream;
        let left = write_until(bytes, call.until, |bytes, wait| {
            stream.set_write_timeout(Some(wait))?;
            stream.write(bytes)
        });
        left.map_err(|_| self.give_up(call.stop))
    }

    fn give_up(&self, stop: &Stop) -> Ended {
        let ended = self.over(stop, false);
        self.given_up.store(true, Ordering::SeqCst);
        self.end();
        ended
    }
}

/// From here on the messages are the gateway's own, and longer than the engine's.
pub(crate) const OWN_MESSAGES: u8 = 0xe0;

impl Kind {
    fn header(self) -> usize {
        match self {
            Self::Chat => 4,
            Self::Realm => 3,
        }
    }

    /// The length of a frame, header included.
    fn measure(self, header: &[u8]) -> Result<usize, Ended> {
        let (low, high, most) = match (self, header) {
            (Self::Chat, &[0xff, _, low, high, ..]) => (low, high, MAX_BNET_FRAME),
            (Self::Realm, &[low, high, id, ..]) if id < OWN_MESSAGES => (low, high, 2 + MAX_REALM_FRAME),
            (Self::Realm, &[low, high, ..]) => (low, high, usize::from(u16::MAX)),
            _ => return Err(Ended::new(Reason::Protocol, "a frame without its first byte")),
        };
        let size = usize::from(u16::from_le_bytes([low, high]));
        if !(self.header()..=most).contains(&size) {
            return Err(Ended::new(Reason::Protocol, "a frame of a wrong length"));
        }
        Ok(size)
    }
}

pub(crate) struct Reader {
    line: Line,
    part: Vec<u8>,
    have: usize,
}

/// It may hold a part of a ticket.
impl Drop for Reader {
    fn drop(&mut self) {
        wipe(&mut self.part);
    }
}

impl Reader {
    /// An end in the middle of a frame is no good one.
    fn over(&self, stop: &Stop, finished: bool) -> Ended {
        let ended = self.line.over(stop, finished);
        if ended.reason == Reason::Closed && self.have > 0 { Ended { reason: Reason::Lost, ..ended } } else { ended }
    }

    /// Puts the next frame into `frame` and is true, or false at the deadline; what came of a frame by then waits for the next call.
    pub fn next(&mut self, frame: &mut Vec<u8>, call: Call<'_>) -> Result<bool, Ended> {
        let _wake = self.line.end_on(call.stop)?;
        let (kind, header) = (self.line.kind, self.line.kind.header());
        let mut waited = false;
        loop {
            let need = if self.have < header { header } else { kind.measure(&self.part)? };
            if self.have >= header && self.have == need {
                self.have = 0;
                std::mem::swap(frame, &mut self.part);
                self.part.clear();
                return Ok(true);
            }
            if waited && call.left().is_zero() {
                return Ok(false);
            }
            waited = true;
            self.part.resize(need, 0);
            let room = self.part.get_mut(self.have..).unwrap_or_default();
            let read =
                self.line.stream.set_read_timeout(Some(call.left().max(LEAST_WAIT))).and_then(|()| self.line.stream.read(room));
            match read {
                Ok(0) => return Err(self.over(call.stop, true)),
                Ok(count) => self.have += count,
                Err(error) => match error.kind() {
                    ErrorKind::TimedOut | ErrorKind::WouldBlock => return Ok(false),
                    ErrorKind::Interrupted => {}
                    _ => return Err(self.over(call.stop, false)),
                },
            }
        }
    }
}

/// Clones write to the same stream, one whole frame after the other.
#[derive(Clone)]
pub(crate) struct Writer(Arc<Mutex<Out>>);

pub(crate) struct Out {
    line: Line,
    /// The end of a frame that [`Writer::offer`] could not write. It goes out before anything else.
    tail: Vec<u8>,
}

impl Out {
    /// True when no old tail is left.
    fn write_tail(&mut self, call: Call<'_>) -> Result<bool, Ended> {
        let left = self.line.write(&self.tail, call)?.len();
        self.tail.drain(..self.tail.len() - left);
        Ok(self.tail.is_empty())
    }
}

impl Writer {
    /// A frame that can't go out until the deadline ends the line, because half of it may be gone.
    pub fn send(&self, frame: &[u8], call: Call<'_>) -> Result<(), Ended> {
        let mut out = lock(&self.0);
        let _wake = out.line.end_on(call.stop)?;
        if out.write_tail(call)? && out.line.write(frame, call)?.is_empty() {
            return Ok(());
        }
        Err(out.line.give_up(call.stop))
    }

    #[cfg(test)]
    pub fn is_taken(&self) -> bool {
        self.0.try_lock().is_err()
    }

    /// Sends the frame if that needs no wait, neither for the server nor for another thread, and empties it then.
    /// True when nothing is left to send.
    pub fn offer(&self, frame: &mut Vec<u8>, stop: &Stop) -> Result<bool, Ended> {
        let mut out = match self.0.try_lock() {
            Ok(out) => out,
            Err(TryLockError::Poisoned(out)) => out.into_inner(),
            Err(TryLockError::WouldBlock) => return Ok(false),
        };
        if frame.is_empty() && out.tail.is_empty() {
            return Ok(true);
        }
        let _wake = out.line.end_on(stop)?;
        let call = Call { stop, until: Instant::now() };
        if !out.write_tail(call)? {
            return Ok(false);
        }
        let left = out.line.write(frame, call)?.to_vec();
        if left.len() < frame.len() {
            frame.clear();
            out.tail = left;
        }
        Ok(frame.is_empty() && out.tail.is_empty())
    }
}

/// The two halves of a stream, for two threads.
pub(crate) fn halves(kind: Kind, conn: QuicConn, stream: QuicStream, dialer: Dialer) -> Result<(Reader, Writer), Ended> {
    let line = Line { kind, conn, stream, dialer, given_up: Arc::default() };
    let out = Out { line: line.twin()?, tail: Vec::new() };
    Ok((Reader { line, part: Vec::new(), have: 0 }, Writer(Arc::new(Mutex::new(out)))))
}

#[cfg(test)]
mod tests {
    use std::thread;

    use d2_transport::ServerTrust;
    use d2_transport::quic::ALPN_GATEWAY;

    use super::*;
    use crate::testing::{Server, limit, soon};

    #[test]
    fn a_thread_that_stops_does_not_end_the_socket() {
        let server = Server::start();
        let trust = ServerTrust::Pinned { fingerprint: server.fingerprint() };
        for kind in [Kind::Chat, Kind::Realm] {
            let (dialer, stop) = (Dialer::new().unwrap(), Stop::new());
            let conn = dialer.dial(&[server.addr()], ALPN_GATEWAY, &trust, &stop, limit()).unwrap();
            let stream = open_stream(&conn, Call { stop: &stop, until: limit() }).unwrap();
            let socket = Arc::downgrade(dialer.endpoint());
            let both = halves(kind, conn, stream, dialer).unwrap();
            let _wake = both.0.line.end_on(&stop).unwrap();
            drop(both);
            assert!(soon(|| socket.strong_count() == 0), "the stop's own call holds the socket");
        }
    }

    #[test]
    fn a_slow_taker_does_not_stretch_a_write() {
        let started = Instant::now();
        let left = write_until(&[0; 1000], started + Duration::from_millis(50), |_, _| {
            thread::sleep(Duration::from_millis(10));
            Ok(1)
        });
        assert!((900..1000).contains(&left.unwrap().len()));
        let mut tries = 0;
        let mut take = |_: &[u8], wait: Duration| {
            tries += 1;
            assert!(!wait.is_zero());
            Ok(1)
        };
        assert_eq!(write_until(&[0; 3], started, &mut take).unwrap().len(), 2, "once also after the deadline");
        assert_eq!(tries, 1);
    }
}
