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
use d2_transport::quic::QuicConn;
use xplay_core::abi::{Channel, Reason};
use xplay_core::login::Secret;

use crate::check::{Pass, engine_frame, realm_frame};
use crate::frames::{Call, Kind, OWN_MESSAGES, Reader, Writer, busy, halves, is_busy, open_stream, wipe};
use crate::{Dialer, Ended, Stop, lock};

const CREATE: u8 = 0x02;
const CREATE_GAME: u8 = 0x03;
const JOIN: u8 = 0x04;
const LOGON: u8 = 0x07;
const HEROES: u8 = 0x17;
const HEROES_WITH_TIME: u8 = 0x19;
const ENDPOINT: u8 = 0xe4;

/// The class that 1.14d does not have without the gateway's grant.
const WARLOCK: u8 = 7;
/// The engine counts the heroes of a list in a byte.
const MAX_HEROES: usize = 255;
/// Only not zero: nothing ever connects to it.
const GAME_ADDRESS: [u8; 4] = [198, 18, 0, 1];

/// The gateway frees the place of the last realm stream a moment after its end, and closes everything after 16 tries in vain.
const BUSY_TRIES: u32 = 15;
const BUSY_PAUSE: Duration = Duration::from_millis(200);
/// How long the reader tries to get a place, from the first refusal.
const BUSY_LIMIT: Duration = Duration::from_secs(15);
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

/// The classes of the account's heroes by lower-case name. Outlives the stream: the engine lists them once for several streams.
#[derive(Clone, Default)]
pub(crate) struct Classes(Arc<Mutex<HashMap<String, u8>>>);

impl Classes {
    fn learn<'a>(&self, heroes: impl Iterator<Item = (&'a str, &'a [u8])>) {
        *lock(&self.0) = heroes
            .filter_map(|(name, looks)| Some((name.to_ascii_lowercase(), parse_character(looks)?.class)))
            .take(MAX_HEROES)
            .collect();
    }

    fn add(&self, hero: &Hero) {
        let (mut classes, name) = (lock(&self.0), hero.name.to_ascii_lowercase());
        if classes.len() < MAX_HEROES || classes.contains_key(&name) {
            classes.insert(name, hero.class);
        }
    }

    /// A hero that no list named has no class here, so no game opens with it.
    fn known(&self, name: String) -> Option<Hero> {
        let class = *lock(&self.0).get(&name.to_ascii_lowercase())?;
        Some(Hero { name, class })
    }
}

/// What the stream has said about heroes and games so far.
#[derive(Default)]
struct Book {
    /// Asked for and not answered yet.
    creates: Option<Hero>,
    chooses: Option<Hero>,
    /// The request id of the last join, until its answer.
    joins: Option<u16>,
    /// Its ticket stands beside it.
    endpoint: Option<(server::JoinGameEndpoint, Secret)>,
    hero: Option<Hero>,
}

struct Shared {
    conn: QuicConn,
    dialer: Dialer,
    out: Mutex<Out>,
    book: Mutex<Book>,
    classes: Classes,
    joined: Joined,
    /// A hero of class 7 may be chosen.
    class7: bool,
}

/// Never locked while something goes over the network.
struct Out {
    writer: Writer,
    /// What went out before the first answer, to say it again on another stream; none after it, or when it was too long.
    said: Option<Vec<u8>>,
    /// The reader opens another stream, and sends there what is said until then.
    reopening: bool,
    /// Why the reader ended. The engine hears the same from the writer.
    over: Option<Ended>,
}

pub struct RealmReader {
    frames: Reader,
    shared: Arc<Shared>,
    /// How often the gateway had no place.
    busy: u32,
    /// When to open another stream, after one that got no place.
    again: Option<Instant>,
    /// When to try no more.
    limit: Option<Instant>,
}

pub struct RealmWriter(Arc<Shared>);

fn connect(conn: &QuicConn, dialer: &Dialer, call: Call<'_>) -> Result<(Reader, Writer), Ended> {
    let stream = open_stream(conn, call)?;
    let (reader, writer) = halves(Kind::Realm, conn.clone(), stream, dialer.clone())?;
    writer.send(&[PROTOCOL_BNCS], call)?;
    Ok((reader, writer))
}

pub(crate) fn open(
    conn: &QuicConn,
    dialer: &Dialer,
    classes: &Classes,
    joined: &Joined,
    class7: bool,
    call: Call<'_>,
) -> Result<(RealmReader, RealmWriter), Ended> {
    let (frames, writer) = connect(conn, dialer, call)?;
    let shared = Arc::new(Shared {
        conn: conn.clone(),
        dialer: dialer.clone(),
        out: Mutex::new(Out { writer, said: Some(Vec::new()), reopening: false, over: None }),
        book: Mutex::default(),
        classes: classes.clone(),
        joined: joined.clone(),
        class7,
    });
    Ok((RealmReader { frames, shared: Arc::clone(&shared), busy: 0, again: None, limit: None }, RealmWriter(shared)))
}

impl RealmReader {
    /// The next frame for the engine, `id body`; false at the deadline.
    pub fn read(&mut self, frame: &mut Vec<u8>, stop: &Stop, until: Instant) -> Result<bool, Ended> {
        let call = Call { stop, until };
        while self.next(frame, call)? {
            // The size is for the stream only.
            frame.drain(..2);
            let noted = self.shared.note(frame);
            // `realm_frame` takes the gateway's own messages for the engine's, which are shorter.
            let own = frame.first().is_some_and(|&id| id >= OWN_MESSAGES);
            if own {
                wipe(frame);
            }
            noted?;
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
            let got = match self.again {
                Some(due) => self.reopen(due, call),
                None => self.frames.next(frame, call),
            };
            match got {
                Err(ended) if is_busy(&ended) && self.tries_again() => {}
                Ok(true) if self.again.take().is_some() => {}
                Ok(false) => return Ok(false),
                end => {
                    let mut out = lock(&self.shared.out);
                    (out.said, out.over) = (None, end.as_ref().err().cloned());
                    return end;
                }
            }
        }
    }

    /// Plans another stream, unless there were too many or what was said can't be said again.
    fn tries_again(&mut self) -> bool {
        let mut out = lock(&self.shared.out);
        if out.said.is_none() || self.busy == BUSY_TRIES {
            return false;
        }
        out.reopening = true;
        self.busy += 1;
        let now = Instant::now();
        self.again = Some(now + BUSY_PAUSE);
        self.limit.get_or_insert(now + BUSY_LIMIT);
        true
    }

    /// Opens another stream when `due` has come and says everything again. False at the deadline.
    fn reopen(&mut self, due: Instant, call: Call<'_>) -> Result<bool, Ended> {
        call.stop.pause(due.min(call.until).saturating_duration_since(Instant::now()))?;
        if Instant::now() < due {
            return Ok(false);
        }
        let until = self.limit.map_or(call.until, |limit| limit.min(call.until));
        let (frames, writer) = match connect(&self.shared.conn, &self.shared.dialer, Call { until, ..call }) {
            // The gateway lets no stream open yet. That is no refusal, and the next call goes on with it.
            Err(ended) if ended.reason == Reason::NoAnswer && self.limit.is_some_and(|limit| Instant::now() < limit) => {
                return Ok(false);
            }
            opened => opened?,
        };
        let mut sent = 0;
        loop {
            let more = {
                let mut out = lock(&self.shared.out);
                let more = out.said.as_ref().ok_or_else(busy)?.get(sent..).unwrap_or_default().to_vec();
                if more.is_empty() {
                    (out.writer, out.reopening, self.frames) = (writer, false, frames);
                    return Ok(true);
                }
                more
            };
            writer.send(&more, call)?;
            sent += more.len();
        }
    }
}

fn parse<T: Body>(body: &[u8]) -> Result<T, Ended> {
    T::from_body(body).map_err(|_| Ended::new(Reason::Protocol, "a realm message that makes no sense"))
}

fn refusal(id: u8, body: &impl Body) -> Result<Vec<u8>, Ended> {
    let body = body.to_body().map_err(|_| Ended::new(Reason::Internal, "a refusal that can't be written"))?;
    Ok([&[id], body.as_slice()].concat())
}

/// Of a request for a game, also when the rest can't be read.
fn request_id(body: &[u8]) -> u16 {
    body.first_chunk().map_or(0, |&id| u16::from_le_bytes(id))
}

/// All else is zero: the engine takes any address for a good answer, whatever the result.
fn no_join(request_id: u16) -> Result<Vec<u8>, Ended> {
    refusal(JOIN, &server::JoinGame { request_id, result: server::result::LOGON_FAILED, ..Default::default() })
}

impl Shared {
    /// Learns from a frame of the gateway, `id body`, and makes it right for the engine.
    fn note(&self, frame: &mut Vec<u8>) -> Result<(), Ended> {
        let mut book = lock(&self.book);
        let Some((id, body)) = frame.split_first_mut() else { return Ok(()) };
        match *id {
            HEROES => {
                let list: server::CharList = parse(body)?;
                self.classes.learn(list.characters.iter().map(|hero| (hero.name.as_str(), hero.statstring.as_slice())));
            }
            HEROES_WITH_TIME => {
                let list: server::CharList2 = parse(body)?;
                self.classes.learn(list.characters.iter().map(|hero| (hero.name.as_str(), hero.statstring.as_slice())));
            }
            CREATE => {
                let made: server::CharCreate = parse(body)?;
                if let Some(hero) = book.creates.take().filter(|_| made.result == server::result::OK) {
                    self.classes.add(&hero);
                }
            }
            LOGON => {
                let answer: server::CharLogon = parse(body)?;
                book.hero = book.chooses.take().filter(|_| answer.result == server::result::OK);
            }
            ENDPOINT => {
                let mut endpoint: server::JoinGameEndpoint = parse(body)?;
                let ticket = Secret::new(std::mem::take(&mut endpoint.ticket));
                if book.joins == Some(endpoint.request_id) {
                    book.endpoint = Some((endpoint, ticket));
                }
            }
            JOIN => {
                let answer: server::JoinGame = parse(body)?;
                let asked = book.joins.take_if(|id| *id == answer.request_id).is_some();
                let endpoint = if asked { book.endpoint.take() } else { None };
                if answer.result != server::result::OK {
                    return Ok(());
                }
                let (Some((endpoint, ticket)), Some(hero)) = (endpoint, book.hero.clone()) else {
                    *frame = no_join(answer.request_id)?;
                    return Ok(());
                };
                if let Some(address) = body.get_mut(6..10) {
                    address.copy_from_slice(&GAME_ADDRESS);
                }
                self.joined.put(Some(Endpoint {
                    candidates: endpoint.candidates,
                    certificate: endpoint.node_cert_sha256,
                    reach: endpoint.reach,
                    ticket,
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

impl RealmWriter {
    /// One whole frame, `id body`, which `engine_frame` must have let through. Gives the answer for the engine when the frame may
    /// not go out: a hero of a class that this player can't play, or a game without a known hero.
    pub fn send(&self, frame: &[u8], stop: &Stop, until: Instant) -> Result<Option<Vec<u8>>, Ended> {
        let internal = |what| Ended::new(Reason::Internal, what);
        engine_frame(Channel::Realm, frame).map_err(|_| internal("a realm message that may not go out"))?;
        let (id, body) = frame.split_first().ok_or_else(|| internal("an empty realm message"))?;
        stop.check()?;
        if let Some(refusal) = self.refuses(*id, body)? {
            return Ok(Some(refusal));
        }
        let frame = d2_bnet::frame::mcp_frame(*id, body).map_err(|_| internal("a realm message that is too long"))?;
        let call = Call { stop, until };
        let (writer, kept) = {
            let mut out = lock(&self.0.out);
            if let Some(ended) = &out.over {
                return Err(ended.clone());
            }
            if let Some(said) = &mut out.said {
                said.extend_from_slice(&frame);
            }
            out.said.take_if(|said| said.len() > MAX_OPENING);
            let kept = out.said.is_some();
            if out.reopening {
                // Nobody sends what is too long to be kept.
                return if kept { Ok(None) } else { Err(busy()) };
            }
            (out.writer.clone(), kept)
        };
        match writer.send(&frame, call) {
            // The reader finds the same and says it again on another stream.
            Err(ended) if kept && is_busy(&ended) => Ok(None),
            sent => sent.map(|()| None),
        }
    }

    /// Remembers what the engine asks for, and answers what may not go out: a join would hold a seat that nobody can take. The
    /// gateway refuses what can't be read.
    fn refuses(&self, id: u8, body: &[u8]) -> Result<Option<Vec<u8>>, Ended> {
        let result = server::result::LOGON_FAILED;
        let mut book = lock(&self.0.book);
        match id {
            CREATE => {
                let asked = client::CharCreate::from_body(body).ok();
                book.creates =
                    asked.and_then(|hero| Some(Hero { name: hero.name, class: u8::try_from(hero.character_class).ok()? }));
            }
            LOGON => {
                (book.hero, book.chooses) = (None, None);
                let chosen = client::CharLogon::from_body(body).ok().and_then(|asked| self.0.classes.known(asked.name));
                if !self.0.class7 && chosen.as_ref().is_some_and(|hero| hero.class == WARLOCK) {
                    return refusal(LOGON, &server::CharLogon { result }).map(Some);
                }
                book.chooses = chosen;
            }
            CREATE_GAME if book.hero.is_none() => {
                let request_id = request_id(body);
                return refusal(CREATE_GAME, &server::CreateGame { request_id, result, ..Default::default() }).map(Some);
            }
            JOIN => {
                (book.joins, book.endpoint) = (None, None);
                self.0.joined.put(None);
                if book.hero.is_none() {
                    return no_join(request_id(body)).map(Some);
                }
                book.joins = client::JoinGame::from_body(body).ok().map(|asked| asked.request_id);
            }
            _ => {}
        }
        Ok(None)
    }
}

#[cfg(test)]
mod tests;
