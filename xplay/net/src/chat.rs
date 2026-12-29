//! The frames of the chat server after the sign-in, in two halves for two threads.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::time::{Duration, Instant};

use d2_bnet::hash::realm_password_proof;
use xplay_core::abi::{Channel, Reason};

use crate::check::{Pass, bnet_frame, engine_frame};
use crate::frames::{Call, Reader, Writer};
use crate::{Ended, Stop};

const NULL: u8 = 0x00;
const PING: u8 = 0x25;
const REALM_LOGON: u8 = 0x3e;

/// A ping with the last cookie so soon is our own answer coming back: the gateway answers every ping too.
const ECHO: Duration = Duration::from_secs(5);
/// How soon an answer that could not go out is tried again.
const PONG_PAUSE: Duration = Duration::from_millis(50);

/// The numbers of 0x50 and 0x51 that later proofs are made from.
#[derive(Clone, Copy)]
pub(crate) struct Tokens {
    pub client: u32,
    pub server: u32,
}

/// Reads the chat server's frames and answers its pings.
pub struct ChatReader {
    frames: Reader,
    writer: Writer,
    last_ping: Option<([u8; 4], Instant)>,
    /// The answer to a ping, until it is sent.
    pong: Vec<u8>,
}

impl ChatReader {
    pub(crate) fn new(frames: Reader, writer: Writer) -> Self {
        Self { frames, writer, last_ping: None, pong: Vec::new() }
    }

    /// The next frame for the engine, `FF id size body`; false at the deadline.
    pub fn read(&mut self, frame: &mut Vec<u8>, stop: &Stop, until: Instant) -> Result<bool, Ended> {
        let call = Call { stop, until };
        while self.next(frame, call)? {
            match bnet_frame(frame) {
                Ok(Pass::Hand) => return Ok(true),
                Ok(Pass::Drop) if call.left().is_zero() => break,
                Ok(Pass::Drop) => {}
                Err(fault) => return Err(Ended::new(fault.reason, fault.what)),
            }
        }
        Ok(false)
    }

    /// As [`Reader::next`], without the frames that only keep the connection open.
    pub(crate) fn next(&mut self, frame: &mut Vec<u8>, call: Call<'_>) -> Result<bool, Ended> {
        loop {
            let owes = !self.writer.offer(&mut self.pong, call.stop)?;
            let until = if owes { call.until.min(Instant::now() + PONG_PAUSE) } else { call.until };
            if self.frames.next(frame, Call { until, ..call })? {
                match frame.as_slice() {
                    [_, NULL, ..] => {}
                    &[_, PING, _, _, a, b, c, d] => self.answer([a, b, c, d], frame),
                    _ => return Ok(true),
                }
            } else if !owes {
                return Ok(false);
            }
            if call.left().is_zero() {
                return Ok(false);
            }
        }
    }

    /// Leaves the answer to the next turn: a send that hangs must not hold up the reader.
    fn answer(&mut self, cookie: [u8; 4], ping: &[u8]) {
        let now = Instant::now();
        if self.last_ping.is_none_or(|(last, at)| last != cookie || now.duration_since(at) >= ECHO) {
            self.last_ping = Some((cookie, now));
            self.pong = ping.to_vec();
        }
    }
}

/// Sends the engine's frames.
pub struct ChatWriter {
    writer: Writer,
    tokens: Tokens,
}

impl ChatWriter {
    pub(crate) fn new(writer: Writer, tokens: Tokens) -> Self {
        Self { writer, tokens }
    }

    /// One whole frame, which `engine_frame` must have let through. A deadline that passes ends the connection.
    pub fn send(&self, frame: &[u8], stop: &Stop, until: Instant) -> Result<(), Ended> {
        engine_frame(Channel::Bnet, frame).map_err(|_| Ended::new(Reason::Internal, "a chat message that may not go out"))?;
        let call = Call { stop, until };
        if frame.get(1) != Some(&REALM_LOGON) {
            return self.writer.send(frame, call);
        }
        // The engine never saw 0x50 and 0x51, so its token and proof are for nothing.
        let mut frame = frame.to_vec();
        let proof = frame.get_mut(4..).and_then(<[u8]>::split_first_chunk_mut::<24>);
        let (place, _) = proof.ok_or_else(|| Ended::new(Reason::Internal, "a realm logon that is too short"))?;
        let Tokens { client, server } = self.tokens;
        let (token, proof) = place.split_at_mut(4);
        token.copy_from_slice(&client.to_le_bytes());
        proof.copy_from_slice(&realm_password_proof(client, server));
        self.writer.send(&frame, call)
    }
}

#[cfg(test)]
mod tests;
