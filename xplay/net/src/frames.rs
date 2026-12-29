//! Whole frames over one QUIC stream.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::io::{self, ErrorKind, Read, Write};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use d2_transport::quic::{LISTENER_BUSY_ERROR_CODE, QuicConn, QuicStream};
use xplay_core::abi::{MAX_BNET_FRAME, Reason};

use crate::{Ended, OnStop, Stop, lock};

/// The transport takes no wait of zero, and what has already come should still be read at the deadline.
const LEAST_WAIT: Duration = Duration::from_millis(1);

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

/// The gateway's first stream. Its connection ends with it.
pub(crate) struct Line {
    conn: QuicConn,
    stream: QuicStream,
}

impl Line {
    fn twin(&self) -> Result<Self, Ended> {
        let stream = self.stream.try_clone().map_err(|_| Ended::new(Reason::Internal, "sharing a stream"))?;
        Ok(Self { conn: self.conn.clone(), stream })
    }

    fn end_on(&self, stop: &Stop) -> Result<OnStop, Ended> {
        let conn = self.conn.clone();
        // A stop between two calls found nothing to end.
        stop.on_stop(move || conn.close(0, b"")).inspect_err(|_| self.conn.close(0, b""))
    }

    /// Why nothing more comes or goes. `None` for a stream that the other side has finished.
    fn over(&self, stop: &Stop, error: Option<&io::Error>) -> Ended {
        if stop.is_stopped() {
            return Ended::stopped();
        }
        match self.conn.close_code() {
            Some(LISTENER_BUSY_ERROR_CODE) => Ended::new(Reason::Unavailable, "the server is full"),
            Some(code) => Ended::new(Reason::Closed, "the server closed the connection").with_detail(code),
            None if error.is_none() || self.stream.peer_error_code().is_some() => {
                Ended::new(Reason::Closed, "the server closed the stream")
            }
            None => Ended::new(Reason::Lost, "the connection is lost"),
        }
    }
}

const HEADER: usize = 4;

/// The length of a frame, header included.
fn measure(header: &[u8]) -> Result<usize, Ended> {
    let &[0xff, _, low, high, ..] = header else {
        return Err(Ended::new(Reason::Protocol, "a frame without its first byte"));
    };
    let size = usize::from(u16::from_le_bytes([low, high]));
    if !(HEADER..=MAX_BNET_FRAME).contains(&size) {
        return Err(Ended::new(Reason::Protocol, "a frame of a wrong length"));
    }
    Ok(size)
}

pub(crate) struct Reader {
    line: Line,
    part: Vec<u8>,
    have: usize,
}

impl Reader {
    /// Puts the next frame into `frame` and is true, or false at the deadline; what came of a frame by then waits for the next call.
    pub fn next(&mut self, frame: &mut Vec<u8>, call: Call<'_>) -> Result<bool, Ended> {
        let _wake = self.line.end_on(call.stop)?;
        let mut waited = false;
        loop {
            let need = if self.have < HEADER { HEADER } else { measure(&self.part)? };
            if self.have >= HEADER && self.have == need {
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
                Ok(0) => return Err(self.line.over(call.stop, None)),
                Ok(count) => self.have += count,
                Err(error) => match error.kind() {
                    ErrorKind::TimedOut | ErrorKind::WouldBlock => return Ok(false),
                    ErrorKind::Interrupted => {}
                    _ => return Err(self.line.over(call.stop, Some(&error))),
                },
            }
        }
    }
}

/// Clones write to the same stream, one whole frame after the other.
#[derive(Clone)]
pub(crate) struct Writer(Arc<Mutex<Line>>);

impl Writer {
    /// A frame that can't go out until the deadline ends the line, because half of it may be gone.
    pub fn send(&self, mut frame: &[u8], call: Call<'_>) -> Result<(), Ended> {
        let mut line = lock(&self.0);
        let _wake = line.end_on(call.stop)?;
        while !frame.is_empty() {
            let wrote = line.stream.set_write_timeout(Some(call.left().max(LEAST_WAIT))).and_then(|()| line.stream.write(frame));
            match wrote {
                Ok(count) => frame = frame.get(count..).unwrap_or_default(),
                Err(error) if error.kind() == ErrorKind::Interrupted => {}
                Err(error) => {
                    let ended = line.over(call.stop, Some(&error));
                    line.conn.close(0, b"");
                    return Err(ended);
                }
            }
        }
        Ok(())
    }
}

/// The two halves of a stream, for two threads.
pub(crate) fn halves(conn: QuicConn, stream: QuicStream) -> Result<(Reader, Writer), Ended> {
    let line = Line { conn, stream };
    let twin = line.twin()?;
    Ok((Reader { line, part: Vec::new(), have: 0 }, Writer(Arc::new(Mutex::new(twin)))))
}
