//! The ways to sign in, and what becomes of a device's key.
//!
//! The rule for keys: a code works once, and the gateway may have used it although its answer never came. So
//!
//! 1. A new key is on the disk as [`Slot::Pending`] before its code goes out. The login in [`Slot::Current`] stays untouched.
//! 2. The realm knows the key (signed in, or AccountInUse after a link code): it takes the place of the current login.
//! 3. The realm refused the code: the pending key goes. Not at Unavailable: that can come after the store has used the code.
//! 4. Anything else (no answer, a lost connection, a stop, an answer that makes no sense): the pending key stays.
//! 5. A pending key signs in first, before any code is used, whatever the code is for. If the realm knows it, the code is not sent. Only at
//!    UnknownDevice does the pending key go and the code gets a new one.
//!
//! A current login that the realm refuses stays until the player signs out.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::sync::Arc;
use std::time::Instant;

use d2_bnet::device_auth::{
    DeviceRefusal, DeviceRequest, InviteCode, LinkCode, MAX_ACCOUNT_LEN, MAX_DEVICE_LABEL_LEN, MAX_INVITED_ACCOUNT_LEN,
};
use d2_tickets::DeviceKey;
use d2_transport::quic::QuicConn;
use xplay_core::abi::{PRINCIPAL_INVITED, PRINCIPAL_OWNER, Reason, SIGN_IN_INVITE, SIGN_IN_LINK_CODE, SIGN_IN_OWNER_FILE};
use xplay_core::login::{LoginStore, OwnerProof, SavedLogin, Secret, Slot};

use crate::chat::{ChatReader, ChatWriter};
use crate::frames::Call;
use crate::realm_stream::{self, Classes, Endpoint, Joined, RealmReader, RealmWriter};
use crate::session::{Session, Verdict, refused};
use crate::{Dialer, Ended, Realm, Stop};

/// How the player signs in. Texts are UTF-8 as typed.
pub enum SignIn {
    /// With the login that an earlier code left here.
    Saved,
    Invite {
        code: Secret,
        account: String,
        label: String,
    },
    LinkCode {
        code: Secret,
        label: String,
    },
    Owner {
        account: String,
        password: Secret,
        proof: Arc<dyn OwnerProof>,
    },
}

/// What proves the player's seat at a game server.
#[derive(Clone)]
pub enum SeatKey {
    Device(Arc<DeviceKey>),
    Owner(Arc<dyn OwnerProof>),
}

/// A connection to the gateway with a player signed in to chat. It closes when the last part of it is dropped.
pub struct Gateway {
    pub reader: ChatReader,
    pub writer: ChatWriter,
    pub player: Player,
}

/// Who signed in, and what their other connections are made from.
pub struct Player {
    pub account: String,
    /// `PRINCIPAL_*` and `SIGN_IN_*`.
    pub principal: u32,
    pub method: u32,
    pub seat: SeatKey,
    /// The game's connection uses it too: the game server has to see the address that the gateway saw.
    pub dialer: Dialer,
    conn: QuicConn,
    classes: Classes,
    joined: Joined,
}

impl Player {
    /// Opens the stream for characters and games.
    pub fn open_realm(&self, stop: &Stop, until: Instant) -> Result<(RealmReader, RealmWriter), Ended> {
        realm_stream::open(&self.conn, &self.dialer, &self.classes, &self.joined, Call { stop, until })
    }

    /// The game of the last good join, once: a ticket is good for one connection.
    pub fn take_endpoint(&self) -> Option<Endpoint> {
        self.joined.take()
    }
}

enum Code {
    Invite(InviteCode, String),
    Link(LinkCode),
}

impl Code {
    fn login(&self, key: &DeviceKey) -> SavedLogin {
        let (account, principal, method) = match self {
            Self::Invite(_, account) => (account.clone(), PRINCIPAL_INVITED, SIGN_IN_INVITE),
            // The gateway tells the name of the account that showed the code.
            Self::Link(_) => (String::new(), PRINCIPAL_OWNER, SIGN_IN_LINK_CODE),
        };
        SavedLogin { account, principal, method, device_key: Secret::new(key.seed().to_vec()) }
    }

    fn request(&self, key: &DeviceKey, label: &str) -> DeviceRequest {
        let (device_key, label, signature) = (key.public(), label.to_owned(), [0; 64]);
        match self {
            Self::Invite(code, account) => {
                DeviceRequest::Redeem { code: *code, account: account.clone(), device_key, label, signature }
            }
            Self::Link(code) => DeviceRequest::LinkClaim { code: *code, device_key, label, signature },
        }
    }
}

/// Finds an account in use after the realm took a link code: the owner's PC still holds it, and the device is linked.
fn in_use(method: u32) -> Ended {
    let ended = refused(DeviceRefusal::AccountInUse);
    if method == SIGN_IN_LINK_CODE { Ended { reason: Reason::Linked, ..ended } } else { ended }
}

fn is_text(text: &str, length: std::ops::RangeInclusive<usize>) -> bool {
    length.contains(&text.len()) && !text.chars().any(char::is_control)
}

fn read_code<T: std::str::FromStr>(code: &Secret) -> Result<T, Ended> {
    let text = std::str::from_utf8(code.expose()).ok();
    text.and_then(|text| text.parse().ok()).ok_or_else(|| Ended::new(Reason::BadCode, "the code is not one"))
}

fn name(account: &str, longest: usize) -> Result<(), Ended> {
    if is_text(account, 1..=longest) { Ok(()) } else { Err(Ended::new(Reason::InvalidName, "no account has such a name")) }
}

fn key_of(login: &SavedLogin) -> Result<DeviceKey, Ended> {
    let seed = login.device_key.expose().first_chunk().ok_or_else(|| Ended::new(Reason::Storage, "the saved key is broken"))?;
    Ok(DeviceKey::from_seed(seed))
}

struct Keys<'a> {
    realm: &'a Realm,
    store: &'a dyn LoginStore,
    call: Call<'a>,
}

impl Keys<'_> {
    fn load(&self, slot: Slot) -> Result<Option<SavedLogin>, Ended> {
        self.store.load(slot).map_err(|reason| Ended::new(reason, "reading the saved login"))
    }

    fn save(&self, slot: Slot, login: &SavedLogin) -> Result<(), Ended> {
        self.store.save(slot, login).map_err(|reason| Ended::new(reason, "saving the login"))
    }

    /// The realm knows the pending key.
    fn promote(&self, login: &SavedLogin) -> Result<(), Ended> {
        self.save(Slot::Current, login)?;
        // Left behind it does no harm: it signs in to the same account.
        let _ = self.store.forget(Slot::Pending);
        Ok(())
    }

    fn drop_pending(&self) -> Result<(), Ended> {
        self.store.forget(Slot::Pending).map_err(|reason| Ended::new(reason, "removing a refused key"))
    }

    fn announced(&self) -> Result<Session, Ended> {
        let mut session = Session::open(self.realm, self.call)?;
        session.announce(self.call)?;
        Ok(session)
    }

    fn log_in(&self, session: &mut Session, key: &DeviceKey) -> Result<Verdict, Ended> {
        session.ask(DeviceRequest::Login { device_key: key.public(), signature: [0; 64] }, key, self.call)
    }

    fn saved(&self) -> Result<Gateway, Ended> {
        let login = self.load(Slot::Current)?.ok_or_else(|| Ended::new(Reason::NoSavedLogin, "no login is saved"))?;
        let key = key_of(&login)?;
        let mut session = self.announced()?;
        match self.log_in(&mut session, &key)? {
            Verdict::SignedIn { principal, account } => {
                let now = SavedLogin { account, principal, ..login.clone() };
                if now != login {
                    // Only the name to show, which a link code leaves open: the next sign-in tells it again.
                    let _ = self.store.save(Slot::Current, &now);
                }
                Ok(Gateway::with_device(session, key, now))
            }
            Verdict::Refused(refusal) => Err(refused(refusal)),
        }
    }

    /// Rule 5: `Ok(Err(..))` when the realm does not know the key.
    fn pending(&self, login: SavedLogin) -> Result<Result<Gateway, Session>, Ended> {
        let key = key_of(&login)?;
        let mut session = self.announced()?;
        match self.log_in(&mut session, &key)? {
            Verdict::SignedIn { principal, account } => {
                let login = SavedLogin { account, principal, ..login };
                self.promote(&login)?;
                Ok(Ok(Gateway::with_device(session, key, login)))
            }
            Verdict::Refused(DeviceRefusal::AccountInUse) => {
                self.promote(&login)?;
                Err(in_use(login.method))
            }
            Verdict::Refused(DeviceRefusal::UnknownDevice) => {
                self.drop_pending()?;
                Ok(Err(if session.takes_more() { session } else { self.announced()? }))
            }
            Verdict::Refused(refusal) => Err(refused(refusal)),
        }
    }

    fn by_code(&self, code: &Code, label: &str) -> Result<Gateway, Ended> {
        let mut session = match self.load(Slot::Pending)?.map(|login| self.pending(login)).transpose()? {
            Some(Ok(gateway)) => return Ok(gateway),
            Some(Err(session)) => session,
            None => self.announced()?,
        };
        let key = DeviceKey::generate().map_err(|_| Ended::new(Reason::Internal, "the system gives no random numbers"))?;
        let login = code.login(&key);
        self.save(Slot::Pending, &login)?;
        match session.ask(code.request(&key, label), &key, self.call)? {
            Verdict::SignedIn { principal, account } => {
                let login = SavedLogin { account, principal, ..login };
                self.promote(&login)?;
                Ok(Gateway::with_device(session, key, login))
            }
            Verdict::Refused(DeviceRefusal::AccountInUse) if login.method == SIGN_IN_LINK_CODE => {
                self.promote(&login)?;
                Err(in_use(login.method))
            }
            Verdict::Refused(refusal @ (DeviceRefusal::AccountInUse | DeviceRefusal::Unavailable)) => Err(refused(refusal)),
            Verdict::Refused(refusal) => {
                self.drop_pending()?;
                Err(refused(refusal))
            }
        }
    }
}

impl Gateway {
    /// Connects, signs in and leaves the connection in chat. Every refusal of the realm ends the connection.
    pub fn sign_in(realm: &Realm, how: SignIn, store: &dyn LoginStore, stop: &Stop, until: Instant) -> Result<Self, Ended> {
        let call = Call { stop, until };
        let keys = Keys { realm, store, call };
        let label = |label: &str| {
            let good = is_text(label, 0..=MAX_DEVICE_LABEL_LEN);
            if good { Ok(()) } else { Err(Ended::new(Reason::Internal, "the device's label is not a short text")) }
        };
        match how {
            SignIn::Saved => keys.saved(),
            SignIn::Invite { code, account, label: device } => {
                name(&account, MAX_INVITED_ACCOUNT_LEN)?;
                label(&device)?;
                keys.by_code(&Code::Invite(read_code(&code)?, account), &device)
            }
            SignIn::LinkCode { code, label: device } => {
                label(&device)?;
                keys.by_code(&Code::Link(read_code(&code)?), &device)
            }
            SignIn::Owner { account, password, proof } => {
                name(&account, MAX_ACCOUNT_LEN)?;
                // The password's message has one byte for each character.
                if account.chars().any(|c| u32::from(c) > 0xff) {
                    return Err(Ended::new(Reason::InvalidName, "no account has such a name"));
                }
                let password = std::str::from_utf8(password.expose())
                    .map_err(|_| Ended::new(Reason::BadPassword, "the password is no text"))?;
                let mut session = keys.announced()?;
                session.owner_login(&account, password, &proof, call)?;
                Ok(Self::with(session, SeatKey::Owner(proof), account, PRINCIPAL_OWNER, SIGN_IN_OWNER_FILE))
            }
        }
    }

    fn with_device(session: Session, key: DeviceKey, login: SavedLogin) -> Self {
        Self::with(session, SeatKey::Device(Arc::new(key)), login.account, login.principal, login.method)
    }

    fn with(session: Session, seat: SeatKey, account: String, principal: u32, method: u32) -> Self {
        let Session { dialer, conn, tokens, reader, writer, .. } = session;
        Self {
            reader,
            writer: ChatWriter::new(writer, tokens),
            player: Player {
                account,
                principal,
                method,
                seat,
                dialer,
                conn,
                classes: Classes::default(),
                joined: Joined::default(),
            },
        }
    }
}

#[cfg(test)]
mod tests;
