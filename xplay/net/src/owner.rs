//! The proof that a player owns the game.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::sync::Arc;

use xplay_core::abi::Reason;
use xplay_core::login::{OwnerProof, Secret};

use crate::Ended;

/// Reads the owner's login file. Only a build with `rig-proof` can use one, the made-up owner's.
pub fn owner_proof(file: &Secret, _machine_id: Option<&str>, _volume: Option<&str>) -> Result<Arc<dyn OwnerProof>, Ended> {
    #[cfg(feature = "rig-proof")]
    if file.expose().starts_with(b"RIGP") {
        let broken = || Ended::new(Reason::OwnerFileBroken, "the made-up owner's file is broken");
        return Ok(Arc::new(rig::RigOwner::read(file.expose()).ok_or_else(broken)?));
    }
    let _ = file;
    Err(Ended::new(Reason::NotAllowed, "this build can't use an owner's file"))
}

/// TEST ONLY: a made-up owner for a realm on this machine. Its file is the made-up token.
#[cfg(feature = "rig-proof")]
mod rig {
    use d2_tickets::rig::present;
    use xplay_core::login::{OwnerProofParts, ProofBinding};

    use super::*;

    pub struct RigOwner {
        name: String,
        entitlements: u32,
    }

    impl RigOwner {
        /// `"RIGP" 1 entitlements:u32 length:u8 name`
        pub fn read(file: &[u8]) -> Option<Self> {
            let (entitlements, rest) = file.strip_prefix(b"RIGP\x01")?.split_first_chunk()?;
            let (&length, name) = rest.split_first()?;
            let good = usize::from(length) == name.len() && (1..=32).contains(&name.len());
            let name = std::str::from_utf8(name).ok().filter(|_| good)?.to_owned();
            Some(Self { name, entitlements: u32::from_le_bytes(*entitlements) })
        }
    }

    impl OwnerProof for RigOwner {
        fn prove(&self, binding: &ProofBinding) -> Result<OwnerProofParts, Reason> {
            let made =
                present(&self.name, self.entitlements, &binding.nonce, &binding.exporter).ok_or(Reason::OwnerFileBroken)?;
            Ok(OwnerProofParts {
                token: Secret::new(made.token),
                proof: Secret::new(made.proof),
                machine_hash: made.machine_hash,
            })
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const RIG_FILE: &[u8] = b"RIGP\x01\x07\0\0\0\x05Rigby";

    fn reason(file: &[u8]) -> Reason {
        let machine = Some("01234567-89ab-cdef-0123-456789abcdef");
        owner_proof(&Secret::new(file.to_vec()), machine, Some("9A2E-C938")).err().expect("the file is good").reason
    }

    #[test]
    fn an_owners_file_is_not_called_broken() {
        assert_eq!(reason(b"a login file"), Reason::NotAllowed);
        #[cfg(not(feature = "rig-proof"))]
        assert_eq!(reason(RIG_FILE), Reason::NotAllowed);
    }

    #[cfg(feature = "rig-proof")]
    #[test]
    fn a_made_up_owner_answers_for_this_connection() {
        use d2_tickets::rig;
        use xplay_core::login::{ProofBinding, ProofPurpose};

        let owner = owner_proof(&Secret::new(RIG_FILE.to_vec()), None, None).unwrap();
        let (nonce, exporter) = ([1; 32], [2; 32]);
        let parts = owner.prove(&ProofBinding { purpose: ProofPurpose::Gateway, nonce, exporter }).unwrap();
        let check = |nonce| rig::verify(nonce, &exporter, parts.proof.expose(), parts.token.expose(), &parts.machine_hash);
        assert_eq!(check(&nonce), Some(rig::RigLogin { user_hash: rig::user_hash("Rigby"), entitlements: 7 }));
        assert_eq!(check(&[3; 32]), None);
        for broken in
            [&RIG_FILE[..13], b"RIGP\x02\x07\0\0\0\x05Rigby", b"RIGP\x01\x07\0\0\0\0", b"RIGP\x01\x07\0\0\0\x02\xff\xff"]
        {
            assert_eq!(reason(broken), Reason::OwnerFileBroken);
        }
    }

    #[cfg(feature = "rig-proof")]
    #[test]
    fn a_rig_build_stays_on_this_machine() {
        assert!(d2_transport::udp::check_bind_addr(([0, 0, 0, 0], 0).into()).is_err());
    }
}
