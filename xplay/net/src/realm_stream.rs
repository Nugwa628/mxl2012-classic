//! The stream for characters and games. What the engine must not see or can't know is done here.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::collections::HashMap;
use std::net::SocketAddr;
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use d2_bnet::frame::PROTOCOL_BNCS;
use d2_bnet::statstring::parse_character;
use d2_bnet::wire::Body;
use d2_bnet::{mcp_client as client, mcp_server as server};
use d2_transport::JoinReach;
use d2_transport::quic::{MCP_BUSY_ERROR_CODE, QuicConn};
use xplay_core::abi::{Channel, Reason};
use xplay_core::login::Secret;

use crate::check::{Pass, engine_frame, realm_frame};
use crate::dial::wait_beside;
use crate::frames::{Call, Kind, OWN_MESSAGES, Reader, Writer, halves};
use crate::{Ended, Stop, lock};

const CREATE: u8 = 0x02;
const JOIN: u8 = 0x04;
const LOGON: u8 = 0x07;
const HEROES: u8 = 0x17;
const HEROES_WITH_TIME: u8 = 0x19;
const ENDPOINT: u8 = 0xe4;

/// The class that 1.14d does not have.
const WARLOCK: u8 = 7;
/// Only not zero: nothing ever connects to it.
const GAME_ADDRESS: [u8; 4] = [198, 18, 0, 1];

/// The gateway frees the place of the last realm stream a moment after its end, and closes everything after 16 tries in vain.
const BUSY_TRIES: u32 = 15;
const BUSY_PAUSE: Duration = Duration::from_millis(200);
/// How long another try may take when the reader's own deadline is nearer.
const BUSY_LIMIT: Duration = Duration::from_secs(5);
/// The engine sends one short frame before the first answer.
const MAX_OPENING: usize = 1024;

/// The hero that the player chose.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Hero {
    pub name: String,
    pub class: u8,
}

/// Where a joined game runs, and what its server wants to see.
#[derive(Debug)]
pub struct Endpoint {
    /// In the order to try them.
    pub candidates: Vec<SocketAddr>,
    /// SHA-256 of the server's certificate.
    pub certificate: [u8; 32],
    pub reach: JoinReach,
    pub ticket: Secret,
    /// The numbers of the good answer, for 0x68.
    pub token: u16,
    pub hash: u32,
    pub hero: Hero,
}

/// Outlives the stream: the engine may leave it while the game still opens.
#[derive(Clone, Default)]
pub(crate) struct Joined(Arc<Mutex<Option<Endpoint>>>);

impl Joined {
    pub fn take(&self) -> Option<Endpoint> {
        lock(&self.0).take()
    }

    fn put(&self, endpoint: Option<Endpoint>) {
        *lock(&self.0) = endpoint;
    }
}

/// What the stream has said about heroes and games so far.
#[derive(Default)]
struct Book {
    /// By lower-case name.
    classes: HashMap<String, u8>,
    /// Asked for and not answered yet.
    creates: Option<Hero>,
    chooses: Option<Hero>,
    /// The request id of the last join, until its answer.
    joins: Option<u16>,
    endpoint: Option<server::JoinGameEndpoint>,
    hero: Option<Hero>,
}

struct Shared {
    conn: QuicConn,
    writer: Writer,
    book: Mutex<Book>,
    /// What went out before the first answer, to say it again on another stream; none after it, or when it was too long.
    opening: Mutex<Option<Vec<u8>>>,
    joined: Joined,
}

pub struct RealmReader {
    frames: Reader,
    shared: Arc<Shared>,
    busy: u32,
}

pub struct RealmWriter(Arc<Shared>);

fn connect(conn: &QuicConn, call: Call<'_>) -> Result<(Reader, Writer), Ended> {
    let (twin, left) = (conn.clone(), call.left());
    let opened = wait_beside("xplay-realm", call.stop, call.until, move || twin.open_bi_timeout(left))?;
    let stream = match opened {
        Some(Ok(stream)) => stream,
        _ if conn.is_closed() => return Err(Ended::new(Reason::Closed, "the connection to the gateway is closed")),
        _ => return Err(Ended::new(Reason::NoAnswer, "the gateway takes no other stream")),
    };
    let (reader, writer) = halves(Kind::Realm, conn.clone(), stream)?;
    writer.send(&[PROTOCOL_BNCS], call)?;
    Ok((reader, writer))
}

pub(crate) fn open(conn: &QuicConn, joined: &Joined, call: Call<'_>) -> Result<(RealmReader, RealmWriter), Ended> {
    let (frames, writer) = connect(conn, call)?;
    let shared = Arc::new(Shared {
        conn: conn.clone(),
        writer,
        book: Mutex::default(),
        opening: Mutex::new(Some(Vec::new())),
        joined: joined.clone(),
    });
    Ok((RealmReader { frames, shared: Arc::clone(&shared), busy: 0 }, RealmWriter(shared)))
}

impl RealmReader {
    /// The next frame for the engine, `id body`; false at the deadline.
    pub fn read(&mut self, frame: &mut Vec<u8>, stop: &Stop, until: Instant) -> Result<bool, Ended> {
        let call = Call { stop, until };
        while self.next(frame, call)? {
            // The size is for the stream only.
            frame.drain(..2);
            self.shared.note(frame)?;
            // `realm_frame` takes the gateway's own messages for the engine's, which are shorter.
            let own = frame.first().is_some_and(|&id| id >= OWN_MESSAGES);
            match if own { Ok(Pass::Drop) } else { realm_frame(frame) } {
                Ok(Pass::Hand) => return Ok(true),
                Ok(Pass::Drop) if call.left().is_zero() => break,
                Ok(Pass::Drop) => {}
                Err(fault) => return Err(Ended::new(fault.reason, fault.what)),
            }
        }
        Ok(false)
    }

    fn next(&mut self, frame: &mut Vec<u8>, call: Call<'_>) -> Result<bool, Ended> {
        loop {
            match self.frames.next(frame, call) {
                Ok(true) => {
                    *lock(&self.shared.opening) = None;
                    return Ok(true);
                }
                Err(ended) if ended.detail == MCP_BUSY_ERROR_CODE && self.busy < BUSY_TRIES => {
                    self.busy += 1;
                    call.stop.pause(BUSY_PAUSE)?;
                    let opening = lock(&self.shared.opening);
                    let Some(said) = opening.as_deref() else { return Err(ended) };
                    let again = Call { until: call.until.max(Instant::now() + BUSY_LIMIT), ..call };
                    let (frames, writer) = connect(&self.shared.conn, again)?;
                    writer.send(said, again)?;
                    self.shared.writer.replace(&writer)?;
                    self.frames = frames;
                    if call.left().is_zero() {
                        return Ok(false);
                    }
                }
                other => return other,
            }
        }
    }
}

fn parse<T: Body>(body: &[u8]) -> Result<T, Ended> {
    T::from_body(body).map_err(|_| Ended::new(Reason::Protocol, "a realm message that makes no sense"))
}

impl Shared {
    /// Learns from a frame of the gateway, `id body`, and makes it right for the engine.
    fn note(&self, frame: &mut [u8]) -> Result<(), Ended> {
        let mut book = lock(&self.book);
        let Some((id, body)) = frame.split_first_mut() else { return Ok(()) };
        match *id {
            HEROES => {
                let list: server::CharList = parse(body)?;
                book.learn(list.characters.iter().map(|hero| (hero.name.as_str(), hero.statstring.as_slice())));
            }
            HEROES_WITH_TIME => {
                let list: server::CharList2 = parse(body)?;
                book.learn(list.characters.iter().map(|hero| (hero.name.as_str(), hero.statstring.as_slice())));
            }
            CREATE => {
                let made: server::CharCreate = parse(body)?;
                if let Some(hero) = book.creates.take().filter(|_| made.result == server::result::OK) {
                    book.classes.insert(hero.name.to_ascii_lowercase(), hero.class);
                }
            }
            LOGON => {
                let answer: server::CharLogon = parse(body)?;
                book.hero = book.chooses.take().filter(|_| answer.result == server::result::OK);
            }
            ENDPOINT => {
                let endpoint: server::JoinGameEndpoint = parse(body)?;
                if book.joins == Some(endpoint.request_id) {
                    book.endpoint = Some(endpoint);
                }
            }
            JOIN => {
                let answer: server::JoinGame = parse(body)?;
                if book.joins != Some(answer.request_id) {
                    return Ok(());
                }
                book.joins = None;
                let endpoint = book.endpoint.take();
                if answer.result != server::result::OK {
                    return Ok(());
                }
                if let Some(address) = body.get_mut(6..10) {
                    address.copy_from_slice(&GAME_ADDRESS);
                }
                let (Some(endpoint), Some(hero)) = (endpoint, book.hero.clone()) else { return Ok(()) };
                self.joined.put(Some(Endpoint {
                    candidates: endpoint.candidates,
                    certificate: endpoint.node_cert_sha256,
                    reach: endpoint.reach,
                    ticket: Secret::new(endpoint.ticket),
                    token: answer.game_token,
                    hash: answer.game_hash,
                    hero,
                }));
            }
            _ => {}
        }
        Ok(())
    }
}

impl Book {
    fn learn<'a>(&mut self, heroes: impl Iterator<Item = (&'a str, &'a [u8])>) {
        self.classes =
            heroes.filter_map(|(name, looks)| Some((name.to_ascii_lowercase(), parse_character(looks)?.class))).collect();
    }

    /// A hero that no list named has no class here, so no game opens with it.
    fn known(&self, name: String) -> Option<Hero> {
        let class = *self.classes.get(&name.to_ascii_lowercase())?;
        Some(Hero { name, class })
    }
}

impl RealmWriter {
    /// One whole frame, `id body`, which `engine_frame` must have let through. Gives the answer for the engine when the frame may
    /// not go out: a hero of a class that 1.14d can't play.
    pub fn send(&self, frame: &[u8], stop: &Stop, until: Instant) -> Result<Option<Vec<u8>>, Ended> {
        let internal = |what| Ended::new(Reason::Internal, what);
        engine_frame(Channel::Realm, frame).map_err(|_| internal("a realm message that may not go out"))?;
        let (id, body) = frame.split_first().ok_or_else(|| internal("an empty realm message"))?;
        if !self.may_go(*id, body) {
            let mut refusal = vec![LOGON];
            refusal.extend_from_slice(&server::result::LOGON_FAILED.to_le_bytes());
            return Ok(Some(refusal));
        }
        let frame = d2_bnet::frame::mcp_frame(*id, body).map_err(|_| internal("a realm message that is too long"))?;
        let call = Call { stop, until };
        let mut opening = lock(&self.0.opening);
        let Some(said) = opening.as_mut() else {
            drop(opening);
            return self.0.writer.send(&frame, call).map(|()| None);
        };
        said.extend_from_slice(&frame);
        if said.len() > MAX_OPENING {
            *opening = None;
        }
        match self.0.writer.send(&frame, call) {
            // The reader finds the same and says it again on another stream.
            Err(ended) if ended.detail == MCP_BUSY_ERROR_CODE && opening.is_some() => Ok(None),
            sent => sent.map(|()| None),
        }
    }

    /// Remembers what the engine asks for, and is false for a hero that can't be played. The gateway refuses what can't be read.
    fn may_go(&self, id: u8, body: &[u8]) -> bool {
        let mut book = lock(&self.0.book);
        match id {
            CREATE => {
                let asked = client::CharCreate::from_body(body).ok();
                book.creates =
                    asked.and_then(|hero| Some(Hero { name: hero.name, class: u8::try_from(hero.character_class).ok()? }));
            }
            LOGON => {
                (book.hero, book.chooses) = (None, None);
                let chosen = client::CharLogon::from_body(body).ok().and_then(|asked| book.known(asked.name));
                if chosen.as_ref().is_some_and(|hero| hero.class == WARLOCK) {
                    return false;
                }
                book.chooses = chosen;
            }
            JOIN => {
                book.joins = client::JoinGame::from_body(body).ok().map(|asked| asked.request_id);
                book.endpoint = None;
                self.0.joined.put(None);
            }
            _ => {}
        }
        true
    }
}

#[cfg(test)]
mod tests;
