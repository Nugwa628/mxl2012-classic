//! Signing in with an account's name and password, and what the player's other connections are made from.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::sync::Arc;
use std::time::Instant;

use d2_tickets::SessionKey;
use d2_transport::quic::QuicConn;
use xplay_core::abi::Reason;
use xplay_core::login::Secret;

use crate::chat::{ChatReader, ChatWriter};
use crate::frames::Call;
use crate::realm_stream::{self, Classes, Endpoint, Joined, RealmReader, RealmWriter};
use crate::session::Session;
use crate::{Dialer, Ended, Realm, Stop};

/// An account's name and password, UTF-8 as typed. The password is wiped when this is dropped.
#[derive(Debug)]
pub struct Credentials {
    pub account: String,
    pub password: Secret,
}

#[derive(Debug)]
pub enum SignIn {
    /// To an account that exists.
    Existing(Credentials),
    /// Creates the account first.
    New(Credentials),
}

/// The longest name that the realm signs in, and the longest that it gives to a new account here.
const LONGEST_NAME: usize = 31;
const LONGEST_NEW_NAME: usize = 15;

/// A connection to the gateway with a player signed in to chat. It closes when the last part of it is dropped.
pub struct Gateway {
    pub reader: ChatReader,
    pub writer: ChatWriter,
    pub player: Player,
}

/// Who signed in, and what their other connections are made from.
pub struct Player {
    pub account: String,
    /// Proves the player's seat at a game server. Made for this sign-in and nowhere but in memory.
    pub key: Arc<SessionKey>,
    /// The game's connection uses it too: the game server has to see the address that the gateway saw.
    pub dialer: Dialer,
    /// The gateway lets this player create and play class 7.
    pub class7: bool,
    conn: QuicConn,
    classes: Classes,
    joined: Joined,
}

impl Player {
    /// Opens the stream for characters and games.
    pub fn open_realm(&self, stop: &Stop, until: Instant) -> Result<(RealmReader, RealmWriter), Ended> {
        realm_stream::open(&self.conn, &self.dialer, &self.classes, &self.joined, self.class7, Call { stop, until })
    }

    /// The game of the last good join, once: a ticket is good for one connection.
    pub fn take_endpoint(&self) -> Option<Endpoint> {
        self.joined.take()
    }
}

/// The messages have one byte for each character of a name.
fn is_name(account: &str, longest: usize) -> bool {
    (1..=longest).contains(&account.len()) && !account.chars().any(|c| c.is_control() || u32::from(c) > 0xff)
}

impl SignIn {
    /// Whether the account is new, and with what. A name that no account can have is not sent.
    fn checked(self) -> Result<(bool, Credentials), Ended> {
        let (new, credentials, longest, reason) = match self {
            Self::Existing(credentials) => (false, credentials, LONGEST_NAME, Reason::NoAccount),
            Self::New(credentials) => (true, credentials, LONGEST_NEW_NAME, Reason::InvalidName),
        };
        if !is_name(&credentials.account, longest) {
            return Err(Ended::new(reason, "no account can have such a name"));
        }
        Ok((new, credentials))
    }
}

impl Gateway {
    /// Connects, signs in and leaves the connection in chat. Every refusal of the realm ends the connection.
    pub fn sign_in(realm: &Realm, how: SignIn, stop: &Stop, until: Instant) -> Result<Self, Ended> {
        let call = Call { stop, until };
        let (new, Credentials { account, password }) = how.checked()?;
        let key = SessionKey::generate().map_err(|_| Ended::new(Reason::Internal, "the system gives no random numbers"))?;
        let mut session = Session::open(realm, call)?;
        let class7 = session.bind(&key, call)?;
        if new {
            session.create_account(&account, &password, call)?;
        }
        // The gateway signs nobody in for having made an account.
        session.log_on(&account, &password, call)?;
        drop(password);
        let Session { dialer, conn, tokens, reader, writer } = session;
        Ok(Self {
            reader,
            writer: ChatWriter::new(writer, tokens),
            player: Player {
                account,
                key: Arc::new(key),
                dialer,
                class7,
                conn,
                classes: Classes::default(),
                joined: Joined::default(),
            },
        })
    }
}

#[cfg(test)]
mod tests;
