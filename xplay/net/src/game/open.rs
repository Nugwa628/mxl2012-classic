//! The way into a game: reach the server, show the ticket, agree on the profile, prove the seat, agree on the mods.
//!
//! What the server says is not trusted, although its certificate is the one of the ticket: every answer has one good form here and
//! anything else ends the way. Nothing is signed for a server that asks for the proof of another client, 0xED action 1.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::io::{self, ErrorKind, Read};
use std::net::{SocketAddr, TcpStream};
use std::sync::{Arc, mpsc};
use std::thread;
use std::time::{Duration, Instant};

use d2_gs::d2r::{
    ALL_CAPABILITIES, CAP_REALM_PROOF, CAP_SHARED_STASH, ClientModEntry, EXTENDED_CAPABILITIES, EXTENDED_STASH_CAPABILITIES,
    ModHandshake, ModManifest, ModReject, PROFILE_LEN, Profile, ProofResult, ProofStatus, STASH_CAPABILITIES, WIDE_STATES,
    WIDE_STATES_VERSION, version_satisfies_min,
};
use d2_gs::seat_proof::{SeatChallenge, SeatProof};
use d2_tickets::{ProofBinding, SEAT_CAP_CLASS7, SeatTicketBody, SessionKey};
use d2_transport::preface::GsPreface;
use d2_transport::quic::{ALPN_GS, PunchConfig, PunchDirection, PunchOutcome};
use d2_transport::udp::canonical_addr;
use d2_transport::{JoinReach, ServerTrust};
use xplay_core::abi::Reason;
use xplay_core::login::Secret;
use xplay_core::translate::Mods;

use super::{Channels, Game, GameReader, GameWriter, Login, PARTING, Wire, protocol};
use crate::dial::wait_beside;
use crate::frames::Call;
use crate::{Dialer, Ended, Endpoint, Stop};

/// The realm's profile without the shared stash. Any profile but these two speaks another language about items and stats.
pub(super) const PROFILE: Profile = Profile::new(95032, EXTENDED_CAPABILITIES | CAP_REALM_PROOF);
const STASH_PROFILE: Profile = Profile::new(95032, EXTENDED_CAPABILITIES | CAP_REALM_PROOF | CAP_SHARED_STASH);
const LOCAL_PROFILES: [Profile; 4] = [
    Profile::new(95032, EXTENDED_STASH_CAPABILITIES),
    Profile::new(95032, EXTENDED_CAPABILITIES),
    Profile::new(95032, STASH_CAPABILITIES),
    Profile::new(95032, ALL_CAPABILITIES),
];
const LOCAL_PREFACE_MAGIC: &[u8; 4] = b"D2SP";
const LOCAL_PREFACE_VERSION: [u8; 2] = [0x01, 0x00];
const HELLO: &[u8] = b"D2RX\x01\x00";

/// The realm's data package; it has no messages of its own.
const DATA: &str = "median-xl-2012";
const PAGES: &str = "median-xl-2012-player-pages";
const DEV_MENU: &str = "median-xl-2012-dev-menu";
const VENDOR_REFRESH: &str = "median-xl-2012-vendor-refresh";
const BELT_REFILL: &str = "median-xl-2012-belt-refill";
const STASH_SEND: &str = "median-xl-2012-stash-send";
/// Known so that the game is not refused; its messages are dropped and none is sent.
const STASH_TABS: &str = "median-xl-2012-stash-tabs";
/// The mods that this client can play with, and their versions.
const KNOWN: [(&str, &str); 9] = [
    (WIDE_STATES, WIDE_STATES_VERSION),
    ("core-bag-rows", "1.0.0"),
    (DATA, "0.1.0"),
    (PAGES, "0.1.0"),
    (DEV_MENU, "0.1.0"),
    (VENDOR_REFRESH, "0.1.0"),
    (BELT_REFILL, "0.1.0"),
    (STASH_SEND, "0.1.0"),
    (STASH_TABS, "0.1.0"),
];

/// The first class that 1.14d doesn't have.
const WARLOCK: u8 = 7;
/// How long the server may take for one answer.
const STEP: Duration = Duration::from_secs(10);

/// One step of the way. Remembers why it failed, which the codecs' errors don't say.
struct Step<'a> {
    wire: &'a mut Wire,
    call: Call<'a>,
    failed: Option<Ended>,
}

impl Read for Step<'_> {
    fn read(&mut self, into: &mut [u8]) -> io::Result<usize> {
        let read = self.wire.read(into);
        match &read {
            Ok(0) => self.failed = Some(self.wire.over(self.call.stop, true)),
            Err(error) if matches!(error.kind(), ErrorKind::TimedOut | ErrorKind::WouldBlock) => {
                self.failed = Some(Ended::new(Reason::NoAnswer, "the game server doesn't answer"));
            }
            Err(error) if error.kind() != ErrorKind::Interrupted => self.failed = Some(self.wire.over(self.call.stop, false)),
            _ => {}
        }
        read
    }
}

struct Way<'a> {
    wire: Wire,
    call: Call<'a>,
}

impl Way<'_> {
    fn call(&self) -> Call<'_> {
        Call { stop: self.call.stop, until: self.call.until.min(Instant::now() + STEP) }
    }

    fn send(&mut self, bytes: &[u8]) -> Result<(), Ended> {
        let call = Call { stop: self.call.stop, until: self.call.until.min(Instant::now() + STEP) };
        self.wire.send(bytes, call)
    }

    /// `broken` is for the log, when what came makes no sense.
    fn receive<T>(&mut self, broken: &'static str, read: impl FnOnce(&mut Step<'_>) -> io::Result<T>) -> Result<T, Ended> {
        let call = Call { stop: self.call.stop, until: self.call.until.min(Instant::now() + STEP) };
        self.wire.wait_until(call.until);
        let mut step = Step { wire: &mut self.wire, call, failed: None };
        read(&mut step).map_err(|_| step.failed.take().unwrap_or_else(|| protocol(broken)))
    }

    fn block(&mut self) -> Result<[u8; PROFILE_LEN], Ended> {
        self.receive("the game server's profile makes no sense", |stream| {
            let mut block = [0; PROFILE_LEN];
            let (first, rest) = block.split_at_mut(1);
            // A server for the common client says something shorter and would wait for this side now.
            stream.read_exact(first)?;
            if first != b"D" {
                return Err(ErrorKind::InvalidData.into());
            }
            stream.read_exact(rest)?;
            Ok(block)
        })
    }

    fn show_ticket(&mut self, ticket: &Secret) -> Result<(), Ended> {
        let preface = GsPreface::with_ticket(ticket.expose().to_vec());
        let bytes = preface.encode().map(Secret::new);
        drop(Secret::new(preface.ticket));
        self.send(bytes.map_err(|_| Ended::new(Reason::Internal, "making the first message"))?.expose())
    }

    /// True when the server's profile has the shared stash.
    fn agree_on_profile(&mut self, candidates: &[Profile]) -> Result<bool, Ended> {
        let hello = self.block().map_err(|ended| match ended {
            // Without a word: so an older server refuses a ticket.
            Ended { reason: Reason::Closed, .. } => Ended { reason: Reason::Ticket, ..ended },
            ended => ended,
        })?;
        if !hello.starts_with(HELLO) {
            return Err(protocol("the game server's profile makes no sense"));
        }
        let (profile, selection) = candidates
            .iter()
            .find_map(|&candidate| candidate.select(&hello).ok().map(|selection| (candidate, selection)))
            .ok_or_else(|| Ended::new(Reason::ClientTooOld, "the game server has another profile than this client"))?;
        self.send(&selection)?;
        let result = self.block()?;
        profile.accepted(&result).map_err(|error| match (error.kind(), result.get(5)) {
            (ErrorKind::ConnectionRefused, Some(&status)) => {
                Ended::new(Reason::ClientTooOld, "the game server refused the profile").with_detail(status.into())
            }
            _ => protocol("the game server's answer to the profile makes no sense"),
        })?;
        Ok(profile.supports(CAP_SHARED_STASH))
    }

    /// The ticket names `key` and this server, or [`check`] would have ended it.
    fn prove(&mut self, key: &SessionKey, ticket: &Secret) -> Result<(), Ended> {
        const QUESTION: &str = "the game server asks for another proof";
        let exporter = self.wire.channel_binding()?;
        let nonce = self.receive(QUESTION, |stream| SeatChallenge::read_from(stream))?.nonce;
        let signature = key.sign_seat(&ProofBinding { exporter, nonce }, ticket.expose());
        self.send(&SeatProof { signature }.encode())?;
        let result =
            self.receive("the game server's answer to the proof makes no sense", |stream| ProofResult::read_from(stream))?;
        verdict(result.status)
    }

    fn agree_on_mods(&mut self) -> Result<Channels, Ended> {
        let manifest = self.receive("the game server's list of mods makes no sense", |stream| ModManifest::read_from(stream))?;
        let (answer, channels) = answer(&manifest);
        let refused = answer.refusal_reason.is_some();
        self.send(&answer.encode().map_err(|_| Ended::new(Reason::Internal, "writing the answer to the mods"))?)?;
        if refused {
            // So that the server's log has it too.
            self.wire.finish_and_drain(self.call.left().min(PARTING));
            return Err(Ended::new(Reason::Mods, "the realm runs a mod that this client doesn't have, or a newer version"));
        }
        let verdict =
            self.receive("the game server's answer about mods makes no sense", |stream| ModReject::read_from(stream))?;
        if verdict.accepted { Ok(channels) } else { Err(Ended::new(Reason::Mods, "the game server refused this client's mods")) }
    }
}

fn verdict(status: ProofStatus) -> Result<(), Ended> {
    let reason = match status {
        ProofStatus::Accepted => return Ok(()),
        ProofStatus::Expired | ProofStatus::SessionExpired | ProofStatus::UnknownOrReplayedNonce => Reason::Ticket,
        ProofStatus::InvalidProof | ProofStatus::ChannelBindingMismatch | ProofStatus::AudienceMismatch => Reason::SeatProof,
        ProofStatus::DuplicateIdentity => Reason::InUse,
        ProofStatus::EntitlementMissing => Reason::NeedsExpansion,
        ProofStatus::Busy | ProofStatus::InternalError => Reason::Unavailable,
        ProofStatus::VersionMismatch => Reason::ClientTooOld,
        ProofStatus::Malformed => Reason::Protocol,
    };
    Err(Ended::new(reason, "the game server refused the proof").with_detail(status as u32))
}

/// Every mod is named, or the answer is a refusal that names the first one this client can't play with.
pub(super) fn answer(manifest: &ModManifest) -> (ModHandshake, Channels) {
    let mut channels = Channels::default();
    let mut answer = ModHandshake::default();
    for entry in &manifest.mods {
        let ours = KNOWN.iter().find(|(id, _)| *id == entry.mod_id).map(|(_, version)| *version);
        let Some(version) = ours.filter(|ours| version_satisfies_min(ours, &entry.min_version) == Ok(true)) else {
            answer.refusal_reason = Some(format!("this client doesn't have {} or a newer version of it", entry.mod_id));
            return (answer, Channels::default());
        };
        match entry.mod_id.as_str() {
            WIDE_STATES => channels.wide_states = Some(entry.channel_id),
            PAGES => channels.pages = Some(entry.channel_id),
            DEV_MENU => channels.dev_menu = Some(entry.channel_id),
            VENDOR_REFRESH => channels.vendor_refresh = Some(entry.channel_id),
            BELT_REFILL => channels.belt_refill = Some(entry.channel_id),
            STASH_SEND => channels.stash_send = Some(entry.channel_id),
            _ => {}
        }
        answer.mods.push(ClientModEntry { mod_id: entry.mod_id.clone(), version: version.to_owned() });
    }
    (answer, channels)
}

/// What can be known before anything is sent: the hero can be played, and the ticket is for this player, this server and this hero.
fn check(endpoint: &Endpoint, key: &SessionKey) -> Result<SeatTicketBody, Ended> {
    let no_class = || Ended::new(Reason::Warlock, "1.14d has no such class");
    if endpoint.hero.class > WARLOCK {
        return Err(no_class());
    }
    let bad = |what| Ended::new(Reason::Ticket, what);
    let body =
        SeatTicketBody::decode_unverified(endpoint.ticket.expose()).map_err(|_| bad("the join brought no ticket for 1.14d"))?;
    if *body.grant.session_key() != key.public() {
        return Err(bad("the ticket is for another player"));
    }
    if body.ticket.node_cert_sha256 != endpoint.certificate {
        return Err(bad("the ticket is for another server"));
    }
    if !body.ticket.character_name().is_ok_and(|name| name.eq_ignore_ascii_case(&endpoint.hero.name)) {
        return Err(bad("the ticket is for another hero"));
    }
    if endpoint.hero.class == WARLOCK && body.grant.capabilities.flags & SEAT_CAP_CLASS7 == 0 {
        return Err(no_class());
    }
    Ok(body)
}

/// Opens the way through the player's router to a server that opens one too. Gives the first address that answered. Nobody knocks
/// again after that, nor after a stop or the deadline.
fn punch(dialer: &Dialer, to: &[SocketAddr], nonce: [u8; 32], call: Call<'_>) -> Result<Option<SocketAddr>, Ended> {
    let (endpoint, to) = (Arc::clone(dialer.endpoint()), to.to_vec());
    let wanted = Arc::new(());
    let (still, stop) = (Arc::downgrade(&wanted), call.stop.clone());
    let found = wait_beside("xplay-knock", call.stop, call.until, move || {
        let (answered, answers) = mpsc::channel();
        for peer in to {
            let (endpoint, answered, still, beside) = (Arc::clone(&endpoint), answered.clone(), still.clone(), stop.beside());
            let one = move || {
                let _beside = beside;
                let usual = PunchConfig::default();
                // One by one, for the transport can't end a row of them.
                let mut knocks = (0..usual.burst_count).take_while(|_| still.strong_count() > 0);
                let found = knocks.find_map(|_| {
                    let once = PunchConfig { burst_count: 1, ..usual };
                    match endpoint.punch_and_wait(peer, &nonce, PunchDirection::ClientToNode, once) {
                        Ok(PunchOutcome::PeerVerified { from, .. }) => Some(from),
                        _ => None,
                    }
                });
                if let Some(from) = found {
                    // Nobody may want it any more.
                    let _ = answered.send(canonical_addr(from));
                }
            };
            // Without a thread this address is only dialled.
            let _ = thread::Builder::new().name("xplay-punch".into()).spawn(one);
        }
        drop(answered);
        answers.recv().ok()
    });
    drop(wanted);
    Ok(found?.flatten())
}

impl Game {
    /// Goes the whole way. The ticket is good for one try, so it is used up whatever comes of it.
    pub fn open(endpoint: Endpoint, key: &SessionKey, dialer: &Dialer, stop: &Stop, until: Instant) -> Result<Self, Ended> {
        let body = check(&endpoint, key)?;
        // From here, not by the clock: a phone's clock may be wrong, and the server looks at its own.
        let fresh = until.min(Instant::now() + Duration::from_millis(body.ticket.ttl_ms.into()));
        let mut to = endpoint.candidates;
        if endpoint.reach == JoinReach::Punch
            && let Some(peer) = punch(dialer, &to, body.ticket.nonce_hash(), Call { stop, until: fresh })?
        {
            to.retain(|addr| canonical_addr(*addr) != peer);
            to.insert(0, peer);
        }
        let conn = dialer.dial(&to, ALPN_GS, &ServerTrust::Pinned { fingerprint: endpoint.certificate }, stop, fresh)?;
        if conn.peer_fingerprint() != Some(endpoint.certificate) {
            return Err(Ended::new(Reason::Certificate, "the game server is not the one of the ticket"));
        }
        let _wake = {
            let twin = conn.clone();
            stop.on_stop(move || twin.close(0, b""))?
        };
        let call = Call { stop, until };
        let step = until.min(Instant::now() + STEP);
        let stream = conn.open_bi_timeout(Call { stop, until: step }.left());
        let stream = stream.map_err(|_| match stop.check() {
            Err(stopped) => stopped,
            Ok(()) => {
                conn.close_code().map_or_else(|| Ended::new(Reason::NoAnswer, "the game server takes no stream"), super::closed)
            }
        })?;
        let mut way = Way { wire: Wire::new(conn.clone(), stream, dialer.clone()), call };
        let opened = (|| {
            way.show_ticket(&endpoint.ticket)?;
            let shared_stash = way.agree_on_profile(&[PROFILE, STASH_PROFILE])?;
            way.prove(key, &endpoint.ticket)?;
            let channels = way.agree_on_mods()?;
            let writer = GameWriter { wire: way.wire.twin()?, channels, shared_stash };
            let call = way.call();
            let mut reader = GameReader::new(way.wire.twin()?, channels, shared_stash);
            reader.greeting(call)?;
            Ok(Self {
                reader,
                writer,
                login: Login {
                    token: endpoint.hash,
                    game_id: endpoint.token,
                    class: endpoint.hero.class,
                    name: body.ticket.character,
                },
                has_pages: channels.pages.is_some(),
                mods: Mods {
                    dev_menu: channels.dev_menu.is_some(),
                    vendor_refresh: channels.vendor_refresh.is_some(),
                    belt_refill: channels.belt_refill.is_some(),
                    stash_send: channels.stash_send.is_some(),
                },
            })
        })();
        opened.inspect_err(|_| conn.close(0, b""))
    }

    /// Connects to a local loopback single-player `d2-server-classic` over TCP with the 38-byte `D2SP` preface.
    pub fn open_local_tcp(
        addr: SocketAddr,
        token: [u8; 32],
        login: Login,
        stop: &Stop,
        until: Instant,
    ) -> Result<Self, Ended> {
        if !addr.ip().is_loopback() {
            return Err(Ended::new(Reason::NotAllowed, "local single-player server must be loopback"));
        }
        stop.check()?;
        let call = Call { stop, until };
        let timeout = call.left().min(STEP).max(crate::frames::LEAST_WAIT);
        let stream = TcpStream::connect_timeout(&addr, timeout).map_err(|_| match stop.check() {
            Err(stopped) => stopped,
            Ok(()) => Ended::new(Reason::NoAnswer, "the local game server didn't answer"),
        })?;
        let _ = stream.set_nodelay(true);
        let mut way = Way { wire: Wire::new_tcp(stream), call };
        let opened = (|| {
            let mut preface = Vec::with_capacity(38);
            preface.extend_from_slice(LOCAL_PREFACE_MAGIC);
            preface.extend_from_slice(&LOCAL_PREFACE_VERSION);
            preface.extend_from_slice(&token);
            way.send(&preface)?;
            let shared_stash = way.agree_on_profile(&LOCAL_PROFILES)?;
            let channels = way.agree_on_mods()?;
            let writer = GameWriter { wire: way.wire.twin()?, channels, shared_stash };
            let call = way.call();
            let mut reader = GameReader::new(way.wire.twin()?, channels, shared_stash);
            reader.greeting(call)?;
            Ok(Self {
                reader,
                writer,
                login,
                has_pages: channels.pages.is_some(),
                mods: Mods {
                    dev_menu: channels.dev_menu.is_some(),
                    vendor_refresh: channels.vendor_refresh.is_some(),
                    belt_refill: channels.belt_refill.is_some(),
                    stash_send: channels.stash_send.is_some(),
                },
            })
        })();
        opened.inspect_err(|_| way.wire.close())
    }
}
