//! The connection to a game server, from the join's endpoint to the last message.
// SPDX-License-Identifier: AGPL-3.0-or-later

mod open;

use std::io::{self, ErrorKind, Read, Write};
use std::net::{Shutdown, TcpStream};
use std::ops::Range;
use std::sync::{Arc, OnceLock};
use std::time::{Duration, Instant};

use d2_gs::d2gs_compression::Inbound;
use d2_gs::d2gs_messages::{FrameLen, s2c_frame_len_for_profile};
use d2_gs::d2r::{MAX_MOD_MESSAGE_PAYLOAD, MOD_MESSAGE, encode_mod_message, frame_len as event_len};
use d2_gs::stash::{Action, CHUNK as STASH_CHUNK, CONTROL as STASH_CONTROL, Request, frame_len as stash_len};
use d2_tables::DataProfile;
use d2_transport::quic::{LISTENER_BUSY_ERROR_CODE, QuicConn, QuicStream};
use xplay_core::abi::Reason;
use xplay_core::translate::{ModChannel, Mods, ServerMessage};

use crate::frames::{Call, LEAST_WAIT};
use crate::{Dialer, Ended, OnStop, Stop};

/// Channel and size of a mod's message.
const MOD_HEADER: usize = 5;
const COMPRESSION: u8 = 0xaf;
/// The server's refusal of a login, with a number.
const REFUSAL: u8 = 0xb4;
const SKILLS: u8 = 0x94;
const WARDEN: u8 = 0xae;
const LONGEST_WARDEN: u16 = 0x1fd;
/// The realm's own messages. From here on another sizer knows them.
const EVENTS: u8 = 0xe0;
/// The length of every message is known long before this many bytes.
const LONGEST_HEADER: usize = 1024;
const CHUNK: usize = 4096;
/// How long the last message may take to arrive: 0x69 saves the hero.
const PARTING: Duration = Duration::from_secs(1);

/// What the engine's login message, 0x68, has to say to this server.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Login {
    pub token: u32,
    pub game_id: u16,
    pub class: u8,
    /// Filled up with zeros.
    pub name: [u8; 16],
}

/// An open game: everything up to the server's first message, 0xAF, has passed. It closes when both halves are dropped.
pub struct Game {
    pub reader: GameReader,
    pub writer: GameWriter,
    pub login: Login,
    /// The server has the charm page.
    pub has_pages: bool,
    pub mods: Mods,
}

impl Game {
    /// The server's profile has the shared stash: its frames arrive, and requests for it may go out.
    pub fn has_shared_stash(&self) -> bool {
        self.writer.shared_stash
    }
}

/// The mods' numbers, new in each game.
#[derive(Clone, Copy, Debug, Default)]
struct Channels {
    wide_states: Option<u16>,
    pages: Option<u16>,
    dev_menu: Option<u16>,
    vendor_refresh: Option<u16>,
    belt_refill: Option<u16>,
    stash_send: Option<u16>,
}

impl Channels {
    pub fn number(&self, channel: ModChannel) -> Option<u16> {
        match channel {
            ModChannel::WideStates => self.wide_states,
            ModChannel::PlayerPages => self.pages,
            ModChannel::DevMenu => self.dev_menu,
            ModChannel::VendorRefresh => self.vendor_refresh,
            ModChannel::BeltRefill => self.belt_refill,
            ModChannel::StashSend => self.stash_send,
        }
    }

    fn of(&self, number: u16) -> Option<ModChannel> {
        use ModChannel::{BeltRefill, DevMenu, PlayerPages, StashSend, VendorRefresh, WideStates};
        let all = [WideStates, PlayerPages, DevMenu, VendorRefresh, BeltRefill, StashSend];
        all.into_iter().find(|&c| self.number(c) == Some(number))
    }
}

enum Transport {
    Quic {
        conn: QuicConn,
        stream: QuicStream,
        /// The socket stays open as long as the game.
        dialer: Dialer,
    },
    Tcp {
        stream: TcpStream,
    },
}

struct Wire {
    transport: Transport,
    /// The number of a refusal that came as a message.
    refused: Arc<OnceLock<u32>>,
    /// Of the reads.
    until: Instant,
    looked: bool,
}

/// Why the server closed. The numbers are those of its `quic_admission.rs`.
fn closed(code: u32) -> Ended {
    let (reason, what) = match &code.to_be_bytes() {
        b"TICK" => (Reason::Ticket, "the game server refused the ticket"),
        b"CAPS" => (Reason::Unavailable, "the game server has too many players from this address"),
        b"PREF" | b"ADMT" => (Reason::NotAllowed, "the game server refused the player"),
        _ if code == LISTENER_BUSY_ERROR_CODE => (Reason::Unavailable, "the game server is full"),
        _ => (Reason::Closed, "the game server closed the connection"),
    };
    Ended::new(reason, what).with_detail(code)
}

impl Wire {
    fn new(conn: QuicConn, stream: QuicStream, dialer: Dialer) -> Self {
        Self {
            transport: Transport::Quic { conn, stream, dialer },
            refused: Arc::default(),
            until: Instant::now(),
            looked: false,
        }
    }

    fn new_tcp(stream: TcpStream) -> Self {
        Self { transport: Transport::Tcp { stream }, refused: Arc::default(), until: Instant::now(), looked: false }
    }

    fn twin(&self) -> Result<Self, Ended> {
        let transport = match &self.transport {
            Transport::Quic { conn, stream, dialer } => {
                let stream = stream.try_clone().map_err(|_| Ended::new(Reason::Internal, "sharing a stream"))?;
                Transport::Quic { conn: conn.clone(), stream, dialer: dialer.clone() }
            }
            Transport::Tcp { stream } => {
                let stream = stream.try_clone().map_err(|_| Ended::new(Reason::Internal, "sharing a stream"))?;
                Transport::Tcp { stream }
            }
        };
        Ok(Self { transport, refused: Arc::clone(&self.refused), until: Instant::now(), looked: false })
    }

    fn close(&self) {
        match &self.transport {
            Transport::Quic { conn, .. } => conn.close(0, b""),
            Transport::Tcp { stream } => {
                let _ = stream.shutdown(Shutdown::Both);
            }
        }
    }

    fn end_on(&self, stop: &Stop) -> Result<OnStop, Ended> {
        match &self.transport {
            Transport::Quic { conn, .. } => {
                let conn = conn.clone();
                let fallback = conn.clone();
                stop.on_stop(move || conn.close(0, b"")).inspect_err(|_| fallback.close(0, b""))
            }
            Transport::Tcp { stream } => {
                let wake = stream.try_clone().map_err(|_| Ended::new(Reason::Internal, "sharing a stream"))?;
                let fallback = stream.try_clone().map_err(|_| Ended::new(Reason::Internal, "sharing a stream"))?;
                stop.on_stop(move || {
                    let _ = wake.shutdown(Shutdown::Both);
                })
                .inspect_err(|_| {
                    let _ = fallback.shutdown(Shutdown::Both);
                })
            }
        }
    }

    fn channel_binding(&self) -> Result<[u8; 32], Ended> {
        match &self.transport {
            Transport::Quic { conn, .. } => {
                conn.channel_binding().map_err(|_| Ended::new(Reason::Internal, "binding to the connection"))
            }
            Transport::Tcp { .. } => Err(Ended::new(Reason::Internal, "binding to the connection")),
        }
    }

    fn finish_and_drain(&mut self, timeout: Duration) {
        match &mut self.transport {
            Transport::Quic { stream, .. } => {
                let _ = stream.finish_and_drain(timeout);
            }
            Transport::Tcp { stream } => {
                let _ = stream.flush();
                let _ = stream.shutdown(Shutdown::Write);
                let deadline = Instant::now() + timeout;
                let mut drain = [0u8; 64];
                loop {
                    let left = deadline.saturating_duration_since(Instant::now());
                    if left.is_zero() {
                        break;
                    }
                    if stream.set_read_timeout(Some(left.max(LEAST_WAIT))).is_err() {
                        break;
                    }
                    match stream.read(&mut drain) {
                        Ok(0) => break,
                        Ok(_) => {}
                        Err(e) if e.kind() == ErrorKind::Interrupted => {}
                        Err(_) => break,
                    }
                }
                let _ = stream.shutdown(Shutdown::Both);
            }
        }
    }

    /// Why nothing more comes or goes. `finished`: the server has said all it had to say.
    fn over(&self, stop: &Stop, finished: bool) -> Ended {
        if stop.is_stopped() {
            return Ended::stopped();
        }
        if let Some(&code) = self.refused.get() {
            return Ended::new(Reason::NotAllowed, "the game server refused the login").with_detail(code);
        }
        match &self.transport {
            Transport::Quic { conn, stream, .. } => match conn.close_code() {
                Some(code) => closed(code),
                None if finished || stream.peer_error_code().is_some() => {
                    Ended::new(Reason::Closed, "the game server ended the game")
                }
                None => Ended::new(Reason::Lost, "the connection to the game server is lost"),
            },
            Transport::Tcp { .. } => {
                if finished {
                    Ended::new(Reason::Closed, "the game server ended the game")
                } else {
                    Ended::new(Reason::Lost, "the connection to the game server is lost")
                }
            }
        }
    }

    /// The deadline of all reads until the next call of this. The first one looks at what is there even if it has passed.
    fn wait_until(&mut self, until: Instant) {
        (self.until, self.looked) = (until, false);
    }

    /// A message that can't go out until the deadline ends the connection, because half of it may be gone.
    fn send(&mut self, mut bytes: &[u8], call: Call<'_>) -> Result<(), Ended> {
        let _wake = self.end_on(call.stop)?;
        let mut tried = false;
        while !bytes.is_empty() {
            let left = call.left();
            let wrote = if tried && left.is_zero() {
                Err(ErrorKind::TimedOut.into())
            } else {
                let wait = Some(left.max(LEAST_WAIT));
                match &mut self.transport {
                    Transport::Quic { stream, .. } => stream.set_write_timeout(wait).and_then(|()| stream.write(bytes)),
                    Transport::Tcp { stream } => stream.set_write_timeout(wait).and_then(|()| stream.write(bytes)),
                }
            };
            tried = true;
            match wrote {
                Ok(count) => bytes = bytes.get(count..).unwrap_or_default(),
                Err(error) if error.kind() == ErrorKind::Interrupted => {}
                Err(_) => {
                    let ended = self.over(call.stop, false);
                    self.close();
                    return Err(ended);
                }
            }
        }
        Ok(())
    }
}

/// [`Inbound`] reads again and again until something comes out of it, so the deadline is looked at here.
impl Read for Wire {
    fn read(&mut self, into: &mut [u8]) -> io::Result<usize> {
        let left = self.until.saturating_duration_since(Instant::now());
        if self.looked && left.is_zero() {
            return Err(ErrorKind::TimedOut.into());
        }
        self.looked = true;
        let wait = Some(left.max(LEAST_WAIT));
        match &mut self.transport {
            Transport::Quic { stream, .. } => {
                stream.set_read_timeout(wait)?;
                stream.read(into)
            }
            Transport::Tcp { stream } => {
                stream.set_read_timeout(wait)?;
                stream.read(into)
            }
        }
    }
}

fn protocol(what: &'static str) -> Ended {
    Ended::new(Reason::Protocol, what)
}

/// The length of the message at the front, once it is all there.
pub(crate) fn measure(bytes: &[u8]) -> Result<Option<usize>, Ended> {
    let length = measure_first(bytes)?;
    // A length that says less than what it takes to say it.
    if let Some(message) = length.and_then(|length| bytes.get(..length))
        && !matches!(measure_first(message), Ok(again) if again == length)
    {
        return Err(protocol("a message with a wrong length"));
    }
    Ok(length)
}

pub(crate) fn measure_first(bytes: &[u8]) -> Result<Option<usize>, Ended> {
    let length = match *bytes {
        [] => return Ok(None),
        [MOD_MESSAGE, 0, 0, ..] => return Err(protocol("a mod's message without a mod")),
        [MOD_MESSAGE, _, _, low, high, ..] => {
            let size = usize::from(u16::from_le_bytes([low, high]));
            if size > MAX_MOD_MESSAGE_PAYLOAD {
                return Err(protocol("a mod's message that is too long"));
            }
            Some(MOD_HEADER + size)
        }
        // Before the events' sizer, which doesn't know these two.
        [STASH_CHUNK | STASH_CONTROL, ..] => stash_len(bytes).map_err(|_| protocol("a broken shared stash frame"))?,
        [EVENTS..=0xff, ..] => event_len(bytes).map_err(|_| protocol("a message that this client doesn't know"))?,
        // The common sizer takes only these three bytes and would read the rest as messages of the game.
        [WARDEN, low, high, ..] if u16::from_le_bytes([low, high]) > LONGEST_WARDEN => {
            return Err(protocol("a message with a wrong length"));
        }
        // The common sizer wants 9 bytes, which a hero without skills doesn't have.
        [SKILLS, count, ..] => Some(3 * (usize::from(count) + 2)),
        _ => match s2c_frame_len_for_profile(bytes, DataProfile::D2r34Extended) {
            FrameLen::Complete(length) => Some(length),
            FrameLen::Incomplete => None,
            FrameLen::Unsupported => return Err(protocol("a message that this client doesn't know")),
        },
    };
    match length {
        Some(0) => Err(protocol("a message without a length")),
        Some(length) => Ok((length <= bytes.len()).then_some(length)),
        None if bytes.len() > LONGEST_HEADER => Err(protocol("a message whose length never comes")),
        None => Ok(None),
    }
}

/// Where a message lies in what was read.
enum Found {
    Packet(Range<usize>),
    Mod(ModChannel, Range<usize>),
    Stash(Range<usize>),
}

pub struct GameReader {
    wire: Inbound<Wire>,
    /// Decompressed; up to `at` it was handed out.
    came: Vec<u8>,
    at: usize,
    channels: Channels,
    shared_stash: bool,
    left_out: u64,
}

impl GameReader {
    fn new(wire: Wire, channels: Channels, shared_stash: bool) -> Self {
        Self { wire: Inbound::new(wire), came: Vec::new(), at: 0, channels, shared_stash, left_out: 0 }
    }

    /// The next whole message, or `None` at the deadline; what came of a message by then waits for the next call.
    pub fn next(&mut self, stop: &Stop, until: Instant) -> Result<Option<ServerMessage<'_>>, Ended> {
        let call = Call { stop, until };
        let mut looked = false;
        let found = loop {
            stop.check()?;
            match measure(self.came.get(self.at..).unwrap_or_default())? {
                Some(length) => {
                    let start = self.at;
                    self.at += length;
                    if let Some(found) = self.look(start..self.at)? {
                        break found;
                    }
                }
                // Also a server that never stops sending what goes nowhere ends at the deadline.
                None if !(looked && call.left().is_zero()) && self.fill(call)? => looked = true,
                None => return Ok(None),
            }
        };
        let bytes = |range| self.came.get(range).unwrap_or_default();
        Ok(Some(match found {
            Found::Packet(range) => ServerMessage::Packet(bytes(range)),
            Found::Mod(channel, range) => ServerMessage::Mod { channel, payload: bytes(range) },
            Found::Stash(range) => ServerMessage::Stash(bytes(range)),
        }))
    }

    /// Messages of mods that this client has nothing for.
    pub fn left_out(&self) -> u64 {
        self.left_out
    }

    /// Waits for the server's first message and leaves it for [`Self::next`].
    fn greeting(&mut self, call: Call<'_>) -> Result<(), Ended> {
        while measure(&self.came)?.is_none() {
            if call.left().is_zero() || !self.fill(call)? {
                return Err(Ended::new(Reason::NoAnswer, "the game server doesn't start the game"));
            }
        }
        match *self.came.as_slice() {
            [COMPRESSION, ..] => Ok(()),
            [REFUSAL, a, b, c, d, ..] => {
                let _ = self.wire.refused.set(u32::from_le_bytes([a, b, c, d]));
                Err(self.wire.over(call.stop, true))
            }
            _ => Err(protocol("the game server starts with another message")),
        }
    }

    fn look(&mut self, range: Range<usize>) -> Result<Option<Found>, Ended> {
        let message = self.came.get(range.clone()).unwrap_or_default();
        match *message {
            [MOD_MESSAGE, low, high, ..] => {
                let Some(channel) = self.channels.of(u16::from_le_bytes([low, high])) else {
                    self.left_out += 1;
                    return Ok(None);
                };
                return Ok(Some(Found::Mod(channel, range.start + MOD_HEADER..range.end)));
            }
            [STASH_CHUNK | STASH_CONTROL, ..] => {
                return if self.shared_stash {
                    Ok(Some(Found::Stash(range)))
                } else {
                    Err(protocol("shared stash traffic that was not agreed on"))
                };
            }
            [COMPRESSION, mode, ..] => {
                let message = message.to_vec();
                // What came behind the first one is compressed and goes back.
                let mut behind = self.came.split_off(range.end);
                let new_table = self.wire.apply_compression_info(&message, &mut behind);
                self.came.append(&mut behind);
                if !matches!((mode, new_table), (0 | 1, _) | (0x81, true)) {
                    return Err(protocol("a compression that this client doesn't know"));
                }
            }
            [REFUSAL, a, b, c, d] => {
                let _ = self.wire.refused.set(u32::from_le_bytes([a, b, c, d]));
            }
            _ => {}
        }
        Ok(Some(Found::Packet(range)))
    }

    /// Reads what is there, or waits for it; false at the deadline.
    fn fill(&mut self, call: Call<'_>) -> Result<bool, Ended> {
        let _wake = self.wire.end_on(call.stop)?;
        self.came.drain(..self.at);
        self.at = 0;
        let have = self.came.len();
        self.came.resize(have + CHUNK, 0);
        self.wire.wait_until(call.until);
        let read = self.wire.read(self.came.get_mut(have..).unwrap_or_default());
        self.came.truncate(have + read.as_ref().map_or(0, |count| *count));
        // The game would go on with a wrong world.
        if self.wire.dropped_frames() > 0 {
            return Err(protocol("a compressed frame that is too long"));
        }
        match read {
            Ok(0) => Err(self.over(call.stop, true)),
            Ok(_) => Ok(true),
            Err(error) => match error.kind() {
                ErrorKind::TimedOut | ErrorKind::WouldBlock => Ok(false),
                ErrorKind::Interrupted => Ok(true),
                ErrorKind::InvalidData => Err(protocol("a compressed frame that is broken")),
                _ => Err(self.over(call.stop, false)),
            },
        }
    }

    /// An end in the middle of a message is no good one.
    fn over(&self, stop: &Stop, finished: bool) -> Ended {
        let ended = self.wire.over(stop, finished);
        if ended.reason == Reason::Closed && self.at < self.came.len() { Ended { reason: Reason::Lost, ..ended } } else { ended }
    }
}

pub struct GameWriter {
    wire: Wire,
    channels: Channels,
    shared_stash: bool,
}

impl GameWriter {
    /// One whole message in the server's form.
    pub fn send(&mut self, message: &[u8], stop: &Stop, until: Instant) -> Result<(), Ended> {
        self.wire.send(message, Call { stop, until })
    }

    /// A payload for a mod's channel.
    pub fn send_mod(&mut self, channel: ModChannel, payload: &[u8], stop: &Stop, until: Instant) -> Result<(), Ended> {
        let internal = |what| Ended::new(Reason::Internal, what);
        let number = self.channels.number(channel).ok_or_else(|| internal("this game has no such mod"))?;
        let message = encode_mod_message(number, payload).map_err(|_| internal("a mod's message that is too long"))?;
        self.send(&message, stop, until)
    }

    /// A `0xE6` REQUEST that moves items or gold. Uploads and rewards are never sent.
    pub fn send_stash_request(&mut self, frame: &[u8; 29], stop: &Stop, until: Instant) -> Result<(), Ended> {
        let internal = |what| Ended::new(Reason::Internal, what);
        if !self.shared_stash {
            return Err(internal("this game has no shared stash"));
        }
        match Request::decode(frame) {
            Ok(request) if !matches!(request.action, Action::Reward { .. }) => self.send(frame, stop, until),
            _ => Err(internal("not a shared stash request")),
        }
    }

    /// Nothing follows. Waits a moment for the server to take what was sent and to end the game itself. The reader sees that end too.
    pub fn finish(&mut self, stop: &Stop, until: Instant) -> Result<(), Ended> {
        let call = Call { stop, until };
        let _wake = self.wire.end_on(stop)?;
        // A server that has gone by now has nothing left to take.
        self.wire.finish_and_drain(call.left().min(PARTING));
        stop.check()
    }
}

#[cfg(feature = "fuzz-hooks")]
pub(crate) const PROFILE: d2_gs::d2r::Profile = open::PROFILE;

#[cfg(feature = "fuzz-hooks")]
pub(crate) fn answer_mods(
    manifest: &d2_gs::d2r::ModManifest,
) -> (d2_gs::d2r::ModHandshake, Option<u16>, Option<u16>) {
    let (handshake, channels) = open::answer(manifest);
    (handshake, channels.wide_states, channels.pages)
}

#[cfg(test)]
mod tests;
