//! Which realm this build plays on.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::net::IpAddr;
use std::time::Instant;

use d2_transport::ServerTrust;
use d2_transport::quic::{ALPN_GATEWAY, QuicConn, build_client_tls_config};
use d2_transport::udp::parse_host_port;
use xplay_core::abi::CallError;

use crate::{Dialer, Ended, Stop, lookup};

/// The port when the host names none.
const DEFAULT_PORT: u16 = 6112;
const MAX_NAME: usize = 253;

/// How the realm's gateway proves that it is the one.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Trust {
    /// SHA-256 of its certificate.
    Fingerprint([u8; 32]),
    /// The CA that signed it, DER.
    Ca(Vec<u8>),
}

#[derive(Clone, Debug)]
pub struct Realm {
    pub(crate) host: String,
    pub(crate) port: u16,
    pub(crate) trust: ServerTrust,
}

fn is_name(name: &str) -> bool {
    let plain = |c: char| c.is_ascii_alphanumeric() || matches!(c, '.' | '-' | '_');
    name.parse::<IpAddr>().is_ok() || (1..=MAX_NAME).contains(&name.len()) && name.chars().all(plain)
}

impl Realm {
    /// `host` as in `xp_config`. `NoRealm` for an empty host and a fingerprint of zeros, `Argument` for what makes no sense.
    pub fn new(host: &str, server_name: Option<&str>, trust: Trust) -> Result<Self, CallError> {
        if host.trim().is_empty() || trust == Trust::Fingerprint([0; 32]) {
            return Err(CallError::NoRealm);
        }
        let (host, port) = parse_host_port(host, DEFAULT_PORT).map_err(|_| CallError::Argument)?;
        let name = server_name.unwrap_or(&host);
        if !is_name(&host) || !is_name(name) {
            return Err(CallError::Argument);
        }
        let trust = match trust {
            Trust::Fingerprint(fingerprint) => ServerTrust::Pinned { fingerprint },
            Trust::Ca(der) => ServerTrust::RealmCa { roots_der: vec![der], server_name: name.to_owned(), spki_pins: Vec::new() },
        };
        // Finds a CA that can't be read now and not at the first sign-in.
        build_client_tls_config(&trust, ALPN_GATEWAY).map_err(|_| CallError::Argument)?;
        Ok(Self { host, port, trust })
    }

    /// Finds the gateway and connects to it.
    pub fn connect(&self, dialer: &Dialer, stop: &Stop, until: Instant) -> Result<QuicConn, Ended> {
        let found = lookup(&self.host, self.port, stop, until)?;
        dialer.dial(&found, ALPN_GATEWAY, &self.trust, stop, until)
    }
}

#[cfg(test)]
mod tests {
    use d2_transport::quic::Identity;
    use xplay_core::abi::Reason;

    use super::*;
    use crate::testing::{Server, limit};

    #[test]
    fn a_build_without_a_realm_says_so() {
        for host in ["", "  "] {
            assert_eq!(Realm::new(host, None, Trust::Fingerprint([1; 32])).err(), Some(CallError::NoRealm));
        }
        assert_eq!(Realm::new("a.example", None, Trust::Fingerprint([0; 32])).err(), Some(CallError::NoRealm));
    }

    #[test]
    fn hosts_ports_and_names() {
        let pin = Trust::Fingerprint([1; 32]);
        for (host, name, port) in [
            ("a.example", "a.example", 6112),
            ("a.example:24001", "a.example", 24001),
            ("[::1]:24001", "::1", 24001),
            ("127.0.0.1", "127.0.0.1", 6112),
        ] {
            let realm = Realm::new(host, None, pin.clone()).unwrap();
            assert_eq!((realm.host.as_str(), realm.port), (name, port));
        }
        for bad in ["a:0", "a:b", ":1", "a b", "[::1", "a/b", "ä.example"] {
            assert_eq!(Realm::new(bad, None, pin.clone()).err(), Some(CallError::Argument), "{bad}");
        }
        assert_eq!(Realm::new("a", Some("b c"), pin).err(), Some(CallError::Argument));
    }

    #[test]
    fn a_ca_is_read_at_once() {
        assert_eq!(Realm::new("a", None, Trust::Ca(vec![1, 2, 3])).err(), Some(CallError::Argument));
        let identity = Identity::generate_self_signed(&["a".into()]).unwrap();
        let realm = Realm::new("127.0.0.1", Some("a"), Trust::Ca(identity.leaf_der().to_vec())).unwrap();
        assert_eq!(realm.trust.server_name(), "a");
    }

    #[test]
    fn a_name_leads_to_the_gateway() {
        let server = Server::start();
        let connect = |trust| {
            let realm = Realm::new(&format!("localhost:{}", server.addr().port()), Some("realm.test"), trust).unwrap();
            realm.connect(&Dialer::new().unwrap(), &Stop::new(), limit()).map(drop)
        };
        assert_eq!(connect(Trust::Fingerprint(server.fingerprint())), Ok(()));
        assert_eq!(connect(Trust::Ca(server.cert())), Ok(()));
        assert_eq!(connect(Trust::Fingerprint([1; 32])).unwrap_err().reason, Reason::Certificate);
    }
}
