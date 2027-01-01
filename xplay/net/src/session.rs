//! The connection to the gateway until somebody is signed in.
// SPDX-License-Identifier: AGPL-3.0-or-later

use d2_bnet::bncs_client::{AuthCheck, AuthInfo, CreateAccount2, LogonResponse2};
use d2_bnet::bncs_server as server;
use d2_bnet::device_auth::{DEVICE_AUTH_ID, DeviceRefusal, DeviceReply, DeviceRequest, FORM_CLASS7, FORM_SEAT_TICKETS_V2};
use d2_bnet::frame::{PROTOCOL_BNCS, bncs_frame};
use d2_bnet::hash::{CLASSIC_VERSION, modern_check_revision, password_proof, xsha1};
use d2_bnet::wire::Body;
use d2_tickets::{ProofBinding, SessionKey};
use d2_transport::quic::QuicConn;
use xplay_core::abi::Reason;
use xplay_core::login::Secret;

use crate::chat::{ChatReader, Tokens};
use crate::frames::{Call, Kind, Writer, halves, open_stream};
use crate::{Dialer, Ended, Realm};

const LOGON: u8 = 0x3a;
const CREATE_ACCOUNT: u8 = 0x3d;
const AUTH_INFO: u8 = 0x50;
const AUTH_CHECK: u8 = 0x51;

/// Channel bits to show: wide states (0), pages (1), stash send (2) and tabs (3), vendor (4), belt refill (5), dev menu (7).
const MOD_CHANNELS: u32 = 0b1011_1111;

pub(crate) struct Session {
    pub dialer: Dialer,
    pub conn: QuicConn,
    pub tokens: Tokens,
    pub reader: ChatReader,
    pub writer: Writer,
}

/// A pause has no number: its detail would be a time, which the gateway does not tell.
fn refusal(reason: Reason, code: u32, what: &str) -> Ended {
    Ended::new(reason, what).with_detail(if reason == Reason::RateLimited { 0 } else { code })
}

fn refused(by: DeviceRefusal) -> Ended {
    let reason = match by {
        DeviceRefusal::Disabled => Reason::ClassicOff,
        DeviceRefusal::BadProof => Reason::BadProof,
        DeviceRefusal::RateLimited => Reason::RateLimited,
        DeviceRefusal::NotAllowed => Reason::NotAllowed,
        DeviceRefusal::Unavailable => Reason::Unavailable,
    };
    refusal(reason, by.code(), "the gateway refused this client")
}

/// The gateway tells these apart only by their text.
fn told(text: Option<&str>) -> Option<Reason> {
    match text? {
        "Account closed." => Some(Reason::AccountClosed),
        "Account banned." => Some(Reason::Banned),
        "Account already in use." => Some(Reason::InUse),
        "Too many logon attempts. Try again later." => Some(Reason::RateLimited),
        "Realm temporarily unavailable." => Some(Reason::Unavailable),
        _ => None,
    }
}

fn garbled(what: &str) -> Ended {
    Ended::new(Reason::Protocol, format!("{what} makes no sense"))
}

/// [`d2_bnet::hash::password_hash`], which would leave a copy of the password behind.
fn password_hash(password: &Secret) -> Result<[u8; 20], Ended> {
    let text = std::str::from_utf8(password.expose()).map_err(|_| Ended::new(Reason::Internal, "the password is no text"))?;
    Ok(xsha1(Secret::new(text.to_lowercase().into_bytes()).expose()))
}

impl Session {
    /// Connects and passes the version check.
    pub fn open(realm: &Realm, call: Call<'_>) -> Result<Self, Ended> {
        let dialer = Dialer::new()?;
        let conn = realm.connect(&dialer, call.stop, call.until)?;
        let stream = open_stream(&conn, call)?;
        let (frames, writer) = halves(Kind::Chat, conn.clone(), stream, dialer.clone())?;
        let mut token = [0; 4];
        getrandom::fill(&mut token).map_err(|_| Ended::new(Reason::Internal, "the system gives no random numbers"))?;
        let mut session = Self {
            dialer,
            conn,
            tokens: Tokens { client: u32::from_le_bytes(token), server: 0 },
            reader: ChatReader::new(frames, writer.clone()),
            writer,
        };
        session.check_version(call)?;
        Ok(session)
    }

    fn send(&self, id: u8, body: &impl Body, call: Call<'_>) -> Result<(), Ended> {
        let internal = |_| Ended::new(Reason::Internal, format!("making message {id:#04x}"));
        // It can hold a password's hash.
        let body = Secret::new(body.to_body().map_err(internal)?);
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

    /// Tells the gateway that this is a 1.14d client and gives the nonce for its key. A gateway that takes none closes, as at any
    /// message it doesn't know. Gives the nonce, and whether the gateway lets this client play class 7.
    fn announce(&mut self, call: Call<'_>) -> Result<([u8; 32], bool), Ended> {
        const WHAT: &str = "the answer to the announcement";
        const FORMS: u32 = FORM_SEAT_TICKETS_V2 | FORM_CLASS7;
        let announce = DeviceRequest::Announce { forms: FORMS, mod_channels: MOD_CHANNELS };
        let answer = self.send(DEVICE_AUTH_ID, &announce, call).and_then(|()| self.receive(DEVICE_AUTH_ID, WHAT, call));
        match answer {
            Ok(DeviceReply::Announced { forms, .. }) if forms & !FORMS != 0 => Err(garbled(WHAT)),
            Ok(DeviceReply::Announced { forms, nonce, .. }) => Ok((nonce, forms & FORM_CLASS7 != 0)),
            Ok(DeviceReply::Refused { reason, .. }) => Err(refused(reason)),
            Ok(DeviceReply::Bound) => Err(garbled(WHAT)),
            // Any other code, or an answer cut short, says something else.
            Err(ended) if ended.reason == Reason::Closed && ended.detail == 0 => {
                Err(Ended { reason: Reason::ClassicOff, ..ended })
            }
            Err(ended) => Err(ended),
        }
    }

    /// Announces a 1.14d client and binds `key` to this connection: the tickets of its games name it. True: class 7 is unlocked.
    pub fn bind(&mut self, key: &SessionKey, call: Call<'_>) -> Result<bool, Ended> {
        const WHAT: &str = "the answer to the session key";
        let (nonce, class7) = self.announce(call)?;
        let exporter = self.conn.channel_binding();
        let exporter = exporter.map_err(|_| Ended::new(Reason::Internal, "binding to the connection"))?;
        let bind = DeviceRequest::ClassicBind { session_key: key.public(), signature: [0; 64] };
        let bind = bind.signed(|part| key.sign_classic_bind(&ProofBinding { exporter, nonce }, part));
        self.send(DEVICE_AUTH_ID, &bind.map_err(|_| Ended::new(Reason::Internal, "signing for the session"))?, call)?;
        match self.receive(DEVICE_AUTH_ID, WHAT, call)? {
            DeviceReply::Bound => Ok(class7),
            DeviceReply::Refused { reason, .. } => Err(refused(reason)),
            DeviceReply::Announced { .. } => Err(garbled(WHAT)),
        }
    }

    /// Makes the account and signs nobody in.
    pub fn create_account(&mut self, account: &str, password: &Secret, call: Call<'_>) -> Result<(), Ended> {
        use server::account_create as status;
        let create = CreateAccount2 { password_hash: password_hash(password)?, account: account.to_owned() };
        self.send(CREATE_ACCOUNT, &create, call)?;
        let answer: server::CreateAccount2 = self.receive(CREATE_ACCOUNT, "the answer to the new account", call)?;
        let reason = match answer.status {
            status::OK => return Ok(()),
            status::EXISTS => Reason::Exists,
            // So the gateway asks for a pause.
            status::STILL_BEING_CREATED => Reason::RateLimited,
            status::NAME_TOO_SHORT..=status::TOO_MUCH_PUNCTUATION => Reason::InvalidName,
            _ => told(answer.suggestion.as_deref()).unwrap_or(Reason::NotAllowed),
        };
        Err(refusal(reason, answer.status, "the gateway refused the new account"))
    }

    pub fn log_on(&mut self, account: &str, password: &Secret, call: Call<'_>) -> Result<(), Ended> {
        use server::logon as status;
        let Tokens { client, server } = self.tokens;
        let logon = LogonResponse2 {
            client_token: client,
            server_token: server,
            password_proof: password_proof(client, server, &password_hash(password)?),
            account: account.to_owned(),
        };
        self.send(LOGON, &logon, call)?;
        let answer: server::LogonResponse2 = self.receive(LOGON, "the answer to the password", call)?;
        let reason = match answer.status {
            status::OK => return Ok(()),
            status::NO_ACCOUNT => Reason::NoAccount,
            status::WRONG_PASSWORD => Reason::WrongPassword,
            status::CLOSED => told(answer.info.as_deref()).unwrap_or(Reason::AccountClosed),
            _ => Reason::NotAllowed,
        };
        Err(refusal(reason, answer.status, "the gateway refused the sign-in"))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_password_s_hash_is_that_of_every_other_client() {
        for password in ["a", "PassWord", "\u{c4}rger \u{3a3}\u{391}\u{3a3}", &"Z".repeat(64)] {
            let ours = password_hash(&Secret::new(password.into())).unwrap();
            assert_eq!(ours, d2_bnet::hash::password_hash(password), "{password}");
        }
        assert_eq!(password_hash(&Secret::new(vec![0xff])).unwrap_err().reason, Reason::Internal);
    }
}
