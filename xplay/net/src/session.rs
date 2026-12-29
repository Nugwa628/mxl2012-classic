//! The connection to the gateway until somebody is signed in.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::sync::Arc;

use d2_bnet::bncs_client::{AuthCheck, AuthInfo, LogonResponse2, MAX_IDENTITY_PROOF_LEN, MAX_IDENTITY_TOKEN_LEN};
use d2_bnet::bncs_server as server;
use d2_bnet::bncs_server::{REALM_IDENTITY_KIND_PROOF, REALM_IDENTITY_PROOF_VERSION, RealmIdentityResult};
use d2_bnet::device_auth::{DEVICE_AUTH_ID, DeviceRefusal, DeviceReply, DeviceRequest, FORM_SEAT_TICKETS_V2, SignedInAs};
use d2_bnet::frame::{PROTOCOL_BNCS, bncs_frame};
use d2_bnet::hash::{CLASSIC_VERSION, modern_check_revision, password_hash, password_proof};
use d2_bnet::wire::Body;
use d2_tickets::DeviceKey;
use d2_transport::quic::QuicConn;
use xplay_core::abi::{PRINCIPAL_INVITED, PRINCIPAL_OWNER, Reason};
use xplay_core::login::{OwnerProof, OwnerProofParts, ProofBinding, ProofPurpose, Secret};

use crate::chat::{ChatReader, Tokens};
use crate::dial::wait_beside;
use crate::frames::{Call, Kind, Writer, halves};
use crate::{Dialer, Ended, Realm};

const LOGON: u8 = 0x3a;
const AUTH_INFO: u8 = 0x50;
const AUTH_CHECK: u8 = 0x51;
const IDENTITY: u8 = 0xe6;

/// The mod's channels that this client can show: core's wide states and the character pages.
const MOD_CHANNELS: u32 = 0b11;

/// What the gateway says to a request with a device key.
pub(crate) enum Verdict {
    SignedIn { principal: u32, account: String },
    Refused(DeviceRefusal),
}

pub(crate) struct Session {
    pub dialer: Dialer,
    pub conn: QuicConn,
    pub tokens: Tokens,
    pub reader: ChatReader,
    pub writer: Writer,
    exporter: [u8; 32],
    /// For the next signed request; none when the gateway takes no more of them on this connection.
    nonce: Option<[u8; 32]>,
}

pub(crate) fn refused(refusal: DeviceRefusal) -> Ended {
    let reason = match refusal {
        DeviceRefusal::Disabled => Reason::ClassicOff,
        DeviceRefusal::BadCode => Reason::BadCode,
        DeviceRefusal::BadProof => Reason::BadProof,
        DeviceRefusal::UnknownDevice => Reason::UnknownDevice,
        DeviceRefusal::AccountNameTaken => Reason::NameTaken,
        DeviceRefusal::InvalidName => Reason::InvalidName,
        // Its detail is a time, which the gateway does not tell.
        DeviceRefusal::RateLimited => return Ended::new(Reason::RateLimited, "the gateway wants a pause"),
        DeviceRefusal::Banned => Reason::Banned,
        DeviceRefusal::OwnerProofStale => Reason::OwnerProofStale,
        DeviceRefusal::AccountInUse => Reason::AccountInUse,
        DeviceRefusal::NotAllowed => Reason::NotAllowed,
        DeviceRefusal::TooManyDevices => Reason::TooManyDevices,
        DeviceRefusal::Unavailable => Reason::Unavailable,
    };
    Ended::new(reason, "the gateway refused the device").with_detail(refusal.code())
}

/// The gateway tells these apart only by their text.
fn closed_account(info: Option<&str>) -> Reason {
    match info {
        Some("Account already in use.") => Reason::AccountInUse,
        Some("Too many logon attempts. Try again later.") => Reason::RateLimited,
        Some("Realm temporarily unavailable.") => Reason::Unavailable,
        _ => Reason::NotAllowed,
    }
}

fn garbled(what: &str) -> Ended {
    Ended::new(Reason::Protocol, format!("{what} makes no sense"))
}

/// The body of [`d2_bnet::bncs_client::RealmIdentityProof`], whose own writer would leave parts of the proof behind as it grows.
fn identity(parts: &OwnerProofParts) -> Option<Vec<u8>> {
    let (token, proof) = (parts.token.expose(), parts.proof.expose());
    if token.len() > MAX_IDENTITY_TOKEN_LEN || proof.len() > MAX_IDENTITY_PROOF_LEN {
        return None;
    }
    let mut body = Vec::with_capacity(2 + 2 + token.len() + parts.machine_hash.len() + 2 + proof.len());
    body.extend_from_slice(&[REALM_IDENTITY_PROOF_VERSION, REALM_IDENTITY_KIND_PROOF]);
    body.extend_from_slice(&u16::try_from(token.len()).ok()?.to_le_bytes());
    body.extend_from_slice(token);
    body.extend_from_slice(&parts.machine_hash);
    body.extend_from_slice(&u16::try_from(proof.len()).ok()?.to_le_bytes());
    body.extend_from_slice(proof);
    Some(body)
}

impl Session {
    /// Connects and passes the version check.
    pub fn open(realm: &Realm, call: Call<'_>) -> Result<Self, Ended> {
        let internal = |what: &'static str| move |_| Ended::new(Reason::Internal, what);
        let dialer = Dialer::new()?;
        let conn = realm.connect(&dialer, call.stop, call.until)?;
        let exporter = conn.channel_binding().map_err(internal("binding to the connection"))?;
        let stream = {
            let twin = conn.clone();
            let _wake = call.stop.on_stop(move || twin.close(0, b""))?;
            conn.open_bi_timeout(call.left())
        };
        let stream = stream.map_err(|_| match call.stop.check() {
            Err(stopped) => stopped,
            Ok(()) => Ended::new(Reason::NoAnswer, "the gateway takes no stream"),
        })?;
        let (frames, writer) = halves(Kind::Chat, conn.clone(), stream, dialer.clone())?;
        let mut token = [0; 4];
        getrandom::fill(&mut token).map_err(|_| Ended::new(Reason::Internal, "the system gives no random numbers"))?;
        let mut session = Self {
            dialer,
            conn,
            tokens: Tokens { client: u32::from_le_bytes(token), server: 0 },
            reader: ChatReader::new(frames, writer.clone()),
            writer,
            exporter,
            nonce: None,
        };
        session.check_version(call)?;
        Ok(session)
    }

    fn send(&self, id: u8, body: &impl Body, call: Call<'_>) -> Result<(), Ended> {
        let internal = |_| Ended::new(Reason::Internal, format!("making message {id:#04x}"));
        // It can hold a code.
        self.send_body(id, &Secret::new(body.to_body().map_err(internal)?), call)
    }

    fn send_body(&self, id: u8, body: &Secret, call: Call<'_>) -> Result<(), Ended> {
        let internal = |_| Ended::new(Reason::Internal, format!("making message {id:#04x}"));
        self.send_bytes(&Secret::new(bncs_frame(id, body.expose()).map_err(internal)?), call)
    }

    /// Until somebody is signed in, a gateway that takes nothing is one that doesn't answer.
    fn send_bytes(&self, bytes: &Secret, call: Call<'_>) -> Result<(), Ended> {
        self.writer.send(bytes.expose(), call).map_err(|ended| match ended.reason {
            Reason::Lost if call.left().is_zero() => Ended::new(Reason::NoAnswer, "the gateway takes nothing more"),
            _ => ended,
        })
    }

    fn receive<T: Body>(&mut self, id: u8, what: &str, call: Call<'_>) -> Result<T, Ended> {
        let mut frame = Vec::new();
        if !self.reader.next(&mut frame, call)? {
            return Err(Ended::new(Reason::NoAnswer, format!("{what} did not come")));
        }
        match frame.as_slice() {
            [_, got, _, _, body @ ..] if *got == id => T::from_body(body).map_err(|_| garbled(what)),
            _ => Err(Ended::new(Reason::Protocol, format!("another message came instead of {what}"))),
        }
    }

    fn check_version(&mut self, call: Call<'_>) -> Result<(), Ended> {
        self.send_bytes(&Secret::new(vec![PROTOCOL_BNCS]), call)?;
        self.send(AUTH_INFO, &AuthInfo::classic_lod(), call)?;
        const CHALLENGE: &str = "the version challenge";
        let info: server::AuthInfo = self.receive(AUTH_INFO, CHALLENGE, call)?;
        if info.logon_type != 0 {
            return Err(garbled(CHALLENGE));
        }
        self.tokens.server = info.server_token;
        let answer = modern_check_revision(info.value_string.as_slice(), CLASSIC_VERSION).ok_or_else(|| garbled(CHALLENGE))?;
        let check = AuthCheck::modern(self.tokens.client, &answer, "").map_err(|_| garbled(CHALLENGE))?;
        self.send(AUTH_CHECK, &check, call)?;
        let checked: server::AuthCheck = self.receive(AUTH_CHECK, "the answer to the version check", call)?;
        if checked.result != 0 {
            return Err(Ended::new(Reason::ClientTooOld, "the gateway refused the version").with_detail(checked.result));
        }
        Ok(())
    }

    /// Tells the gateway that this is a 1.14d client. One that takes none closes, as at any message it doesn't know.
    pub fn announce(&mut self, call: Call<'_>) -> Result<(), Ended> {
        const WHAT: &str = "the answer to the announcement";
        let announce = DeviceRequest::Announce { forms: FORM_SEAT_TICKETS_V2, mod_channels: MOD_CHANNELS };
        let answer = self.send(DEVICE_AUTH_ID, &announce, call).and_then(|()| self.receive(DEVICE_AUTH_ID, WHAT, call));
        match answer {
            Ok(DeviceReply::Announced { nonce, .. }) => self.nonce = Some(nonce),
            Ok(DeviceReply::Refused { reason, .. }) => return Err(refused(reason)),
            Ok(_) => return Err(garbled(WHAT)),
            // Any other code, or an answer cut short, says something else.
            Err(ended) if ended.reason == Reason::Closed && ended.detail == 0 => {
                return Err(Ended { reason: Reason::ClassicOff, ..ended });
            }
            Err(ended) => return Err(ended),
        }
        Ok(())
    }

    /// Whether another signed request can follow a refused one.
    pub fn takes_more(&self) -> bool {
        self.nonce.is_some()
    }

    /// Signs a request for this connection, sends it and waits for the verdict.
    pub fn ask(&mut self, request: DeviceRequest, key: &DeviceKey, call: Call<'_>) -> Result<Verdict, Ended> {
        const WHAT: &str = "the answer to the device";
        let nonce = self.nonce.take().ok_or_else(|| Ended::new(Reason::Internal, "no nonce for the device"))?;
        let binding = d2_tickets::ProofBinding { exporter: self.exporter, nonce };
        let request = request.signed(|part| key.sign_login(&binding, part));
        let request = request.map_err(|_| Ended::new(Reason::Internal, "signing for the device"))?;
        self.send(DEVICE_AUTH_ID, &request, call)?;
        match self.receive(DEVICE_AUTH_ID, WHAT, call)? {
            DeviceReply::SignedIn { principal, account } => {
                let principal = match principal {
                    SignedInAs::Owner => PRINCIPAL_OWNER,
                    SignedInAs::InvitedClassic => PRINCIPAL_INVITED,
                };
                Ok(Verdict::SignedIn { principal, account })
            }
            DeviceReply::Refused { reason, next_nonce } => {
                self.nonce = next_nonce;
                Ok(Verdict::Refused(reason))
            }
            _ => Err(garbled(WHAT)),
        }
    }

    /// Password and proof of the game. A gateway that asks for no proof is not trusted with the login.
    pub fn owner_login(
        &mut self,
        account: &str,
        password: &str,
        proof: &Arc<dyn OwnerProof>,
        call: Call<'_>,
    ) -> Result<(), Ended> {
        let Tokens { client, server } = self.tokens;
        let logon = LogonResponse2 {
            client_token: client,
            server_token: server,
            password_proof: password_proof(client, server, &password_hash(password)),
            account: account.to_owned(),
        };
        self.send(LOGON, &logon, call)?;
        let answer: server::LogonResponse2 = self.receive(LOGON, "the answer to the password", call)?;
        let reason = match answer.status {
            server::logon::OK => return self.prove(proof, call),
            server::logon::NO_ACCOUNT | server::logon::WRONG_PASSWORD => Reason::BadPassword,
            server::logon::CLOSED => closed_account(answer.info.as_deref()),
            _ => Reason::NotAllowed,
        };
        let detail = if reason == Reason::RateLimited { 0 } else { answer.status };
        Err(Ended::new(reason, "the gateway refused the password").with_detail(detail))
    }

    fn prove(&mut self, proof: &Arc<dyn OwnerProof>, call: Call<'_>) -> Result<(), Ended> {
        const CHALLENGE: &str = "the question for the owner's proof";
        const RESULT: &str = "the answer to the owner's proof";
        let server::RealmIdentityProof::Challenge { challenge } = self.receive(IDENTITY, CHALLENGE, call)? else {
            return Err(garbled(CHALLENGE));
        };
        let nonce = challenge.try_into().map_err(|_| garbled(CHALLENGE))?;
        let binding = ProofBinding { purpose: ProofPurpose::Gateway, nonce, exporter: self.exporter };
        let proof = Arc::clone(proof);
        let parts = wait_beside("xplay-proof", call.stop, call.until, move || proof.prove(&binding))?
            .ok_or_else(|| Ended::new(Reason::Internal, "making the owner's proof took too long"))?
            .map_err(|reason| Ended::new(reason, "making the owner's proof"))?;
        let body = identity(&parts).ok_or_else(|| Ended::new(Reason::Internal, "an owner's proof that is too long"))?;
        self.send_body(IDENTITY, &Secret::new(body), call)?;
        let server::RealmIdentityProof::Result { code } = self.receive(IDENTITY, RESULT, call)? else {
            return Err(garbled(RESULT));
        };
        let reason = match code {
            RealmIdentityResult::Ok => return Ok(()),
            RealmIdentityResult::Expired => Reason::OwnerFileOld,
            RealmIdentityResult::BoundToAnotherIdentity => Reason::OtherOwner,
            RealmIdentityResult::BadProof | RealmIdentityResult::NotRequired => Reason::OwnerRefused,
        };
        Err(Ended::new(reason, "the gateway refused the owner's proof").with_detail(code.as_u32()))
    }
}
