//! The proof that a player owns the game.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::sync::Arc;

use xplay_core::abi::Reason;
use xplay_core::login::{OwnerProof, Secret};

use crate::Ended;

/// Reads the owner's login file, which takes a moment. `machine_id` is Windows' MachineGuid and `volume` the serial of the volume
/// with Windows, both of the PC that wrote the file. A build without `owner-file` can't use one.
pub fn owner_proof(file: &Secret, machine_id: Option<&str>, volume: Option<&str>) -> Result<Arc<dyn OwnerProof>, Ended> {
    #[cfg(feature = "rig-proof")]
    if file.expose().starts_with(b"RIGP") {
        let broken = || Ended::new(Reason::OwnerFileBroken, "the made-up owner's file is broken");
        return Ok(Arc::new(rig::RigOwner::read(file.expose()).ok_or_else(broken)?));
    }
    #[cfg(feature = "owner-file")]
    return Ok(Arc::new(file::FileOwner::read(file, machine_id, volume)?));
    #[cfg(not(feature = "owner-file"))]
    {
        let _ = (file, machine_id, volume);
        Err(Ended::new(Reason::NotAllowed, "this build can't use an owner's file"))
    }
}

/// The proof from the login file that the owner's Diablo II: Resurrected keeps on this PC.
#[cfg(feature = "owner-file")]
mod file {
    use std::sync::OnceLock;

    use bnet_crypt_vm::{PreparedLogin, STATUS_BUSY, STATUS_EXPIRED, Vm};
    use xplay_core::login::{OwnerProofParts, ProofBinding};

    use super::*;

    fn vm() -> Option<&'static Vm> {
        static VM: OnceLock<Option<Vm>> = OnceLock::new();
        VM.get_or_init(Vm::embedded).as_ref()
    }

    /// The file's signature stays in here and is wiped at the end.
    pub struct FileOwner(PreparedLogin<'static>);

    impl OwnerProof for FileOwner {
        /// The gateway and the game server take the same proof; nonce and exporter tell them apart.
        fn prove(&self, binding: &ProofBinding) -> Result<OwnerProofParts, Reason> {
            // Fails only once the file has expired, which can happen while the game runs.
            let proof = self.0.prove(binding.nonce, binding.exporter).ok_or(Reason::OwnerFileOld)?;
            Ok(OwnerProofParts {
                token: Secret::new(self.0.token().to_vec()),
                proof: Secret::new(proof.to_vec()),
                machine_hash: self.0.machine_hash(),
            })
        }
    }

    /// The serial of a volume as Windows shows it, `XXXX-XXXX` or `XXXXXXXX`, with or without `0x`.
    fn volume_serial(text: &str) -> Option<u32> {
        let digits = text.strip_prefix("0x").or_else(|| text.strip_prefix("0X")).unwrap_or(text);
        let digits = match digits.split_once('-') {
            Some((high, low)) if high.len() == 4 && low.len() == 4 => [high, low].concat(),
            Some(_) => return None,
            None => digits.to_owned(),
        };
        let hex = digits.len() == 8 && digits.bytes().all(|digit| digit.is_ascii_hexdigit());
        u32::from_str_radix(&digits, 16).ok().filter(|_| hex)
    }

    impl FileOwner {
        /// Reads and checks the file once; the proofs come from what it gives.
        pub fn read(file: &Secret, machine_id: Option<&str>, volume: Option<&str>) -> Result<Self, Ended> {
            let broken = |what| Ended::new(Reason::OwnerFileBroken, what);
            let machine_id = machine_id.ok_or_else(|| broken("this PC's machine id is not known"))?;
            let volume = volume.and_then(volume_serial).ok_or_else(|| broken("this PC's volume serial is not known"))?;
            let vm = vm().ok_or_else(|| Ended::new(Reason::Internal, "the owner's proof can't start"))?;
            let login = vm.prepare_cookie(file.expose(), machine_id, &volume.to_string()).map_err(|status| {
                let reason = match status {
                    STATUS_EXPIRED => Reason::OwnerFileOld,
                    STATUS_BUSY => Reason::Internal,
                    _ => Reason::OwnerFileBroken,
                };
                Ended::new(reason, "checking the owner's file").with_detail(status)
            })?;
            Ok(Self(login))
        }
    }

    #[cfg(test)]
    mod tests {
        use super::*;

        const MACHINE: Option<&str> = Some("01234567-89ab-cdef-0123-456789abcdef");
        const VOLUME: Option<&str> = Some("9A2E-C938");

        fn reason(file: &[u8], machine: Option<&str>, volume: Option<&str>) -> Reason {
            owner_proof(&Secret::new(file.to_vec()), machine, volume).err().expect("a made-up file is good").reason
        }

        #[test]
        fn serials_as_windows_shows_them() {
            for good in ["9A2E-C938", "9a2ec938", "0x9A2EC938", "0X9a2e-c938"] {
                assert_eq!(volume_serial(good), Some(0x9a2e_c938), "{good}");
            }
            for bad in
                ["", "9A2E", "9A2EC93", "9A2EC9380", "9A2-EC938", "9A2E-C938-", " 9A2EC938", "+A2EC938", "9A2EC93G", "2586757432"]
            {
                assert_eq!(volume_serial(bad), None, "{bad}");
            }
        }

        #[test]
        fn what_is_no_login_file_is_broken() {
            for file in [&b""[..], b"not a login", &[0; 5000], &[0xff; 2 << 20]] {
                assert_eq!(reason(file, MACHINE, VOLUME), Reason::OwnerFileBroken);
            }
            for (machine, volume) in [(None, VOLUME), (MACHINE, None), (Some("no machine"), VOLUME), (MACHINE, Some("serial"))] {
                assert_eq!(reason(b"not a login", machine, volume), Reason::OwnerFileBroken);
            }
        }
    }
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
    fn an_owners_file_is_only_called_broken_where_it_can_be_read() {
        let refused = if cfg!(feature = "owner-file") { Reason::OwnerFileBroken } else { Reason::NotAllowed };
        assert_eq!(reason(b"a login file"), refused);
        #[cfg(not(feature = "rig-proof"))]
        assert_eq!(reason(RIG_FILE), refused);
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
