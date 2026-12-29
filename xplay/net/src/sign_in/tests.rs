// SPDX-License-Identifier: AGPL-3.0-or-later

use std::sync::{Mutex, mpsc};
use std::thread;
use std::time::Duration;

use d2_bnet::bncs_client as client;
use d2_bnet::bncs_server::{self as server, RealmIdentityResult};
use d2_bnet::device_auth::{DeviceReply, SignedInAs};
use d2_bnet::hash::{password_hash, password_proof};
use d2_bnet::wire::{Body, CBytes};
use xplay_core::login::{OwnerProofParts, ProofBinding, ProofPurpose};

use super::*;
use crate::testing::{Gate, Memory, SERVER_TOKEN, Server, fill, limit, realm};

const INVITE: &str = "0123-4567-89ab-cdef";
const LINK: &str = "0123 4567";

fn invite(account: &str) -> SignIn {
    SignIn::Invite { code: Secret::new(INVITE.into()), account: account.into(), label: "a phone".into() }
}

fn link() -> SignIn {
    SignIn::LinkCode { code: Secret::new(LINK.into()), label: "a phone".into() }
}

fn login(method: u32, account: &str, seed: u8) -> SavedLogin {
    let principal = if method == SIGN_IN_INVITE { PRINCIPAL_INVITED } else { PRINCIPAL_OWNER };
    SavedLogin { account: account.into(), principal, method, device_key: Secret::new(vec![seed; 32]) }
}

fn public(login: &SavedLogin) -> [u8; 32] {
    key_of(login).unwrap().public()
}

fn is_login(request: &DeviceRequest, of: &SavedLogin) -> bool {
    matches!(request, DeviceRequest::Login { device_key, .. } if *device_key == public(of))
}

/// A made-up proof that shows what it was made for.
struct Proof(Option<Reason>);

impl OwnerProof for Proof {
    fn prove(&self, binding: &ProofBinding) -> Result<OwnerProofParts, Reason> {
        assert_eq!(binding.purpose, ProofPurpose::Gateway);
        match self.0 {
            Some(reason) => Err(reason),
            None => Ok(OwnerProofParts {
                token: Secret::new(b"made up".to_vec()),
                proof: Secret::new([binding.nonce, binding.exporter].concat()),
                machine_hash: [9; 20],
            }),
        }
    }
}

fn owner(refuses: Option<Reason>) -> SignIn {
    SignIn::Owner { account: "Owner".into(), password: Secret::new(b"PassWord".to_vec()), proof: Arc::new(Proof(refuses)) }
}

fn sign_in(server: &Server, how: SignIn, store: &dyn LoginStore) -> Result<Gateway, Ended> {
    Gateway::sign_in(&realm(server), how, store, &Stop::new(), limit())
}

fn failed(server: &Server, how: SignIn, store: &dyn LoginStore) -> Ended {
    sign_in(server, how, store).err().expect("signed in")
}

/// The gateway's part up to the wait for the password's answer, and the answer itself.
fn password(gate: &mut Gate, status: u32, info: Option<&str>) {
    let logon: client::LogonResponse2 = gate.take(0x3a);
    assert_eq!(logon.account, "Owner");
    assert_eq!((logon.client_token, logon.server_token), (gate.client_token, SERVER_TOKEN));
    assert_eq!(logon.password_proof, password_proof(gate.client_token, SERVER_TOKEN, &password_hash("password")));
    gate.send(0x3a, &server::LogonResponse2 { status, info: info.map(Into::into) });
}

fn challenge(gate: &mut Gate) {
    gate.send(0xe6, &server::RealmIdentityProof::Challenge { challenge: vec![5; 32] });
}

fn identity(gate: &mut Gate, code: RealmIdentityResult) {
    let proof: client::RealmIdentityProof = gate.take(0xe6);
    assert_eq!((proof.token.as_slice(), proof.machine_hash), (&b"made up"[..], [9; 20]));
    assert_eq!(proof.proof, [[5; 32], gate.conn.channel_binding().unwrap()].concat());
    gate.send(0xe6, &server::RealmIdentityProof::Result { code });
}

#[test]
fn a_saved_login_signs_in_and_learns_its_name() {
    let (server, saved) = (Server::start(), login(SIGN_IN_LINK_CODE, "", 1));
    let store = Memory::with(Slot::Current, saved.clone());
    let gate = server.serve(|next| {
        let mut gate = next();
        gate.greet();
        let request = gate.device();
        gate.let_in(SignedInAs::Owner, "owner");
        gate.gone();
        request
    });
    let gateway = sign_in(&server, SignIn::Saved, &*store).unwrap();
    assert_eq!(
        (gateway.player.account.as_str(), gateway.player.principal, gateway.player.method),
        ("owner", PRINCIPAL_OWNER, SIGN_IN_LINK_CODE)
    );
    assert!(matches!(&gateway.player.seat, SeatKey::Device(key) if key.public() == public(&saved)));
    drop(gateway);
    assert!(is_login(&gate.join().unwrap(), &saved));
    assert_eq!(store.get(Slot::Current), Some(login(SIGN_IN_LINK_CODE, "owner", 1)));
}

#[test]
fn without_a_saved_login_nobody_is_called() {
    let server = Server::start();
    let store = Memory::with(Slot::Pending, login(SIGN_IN_INVITE, "a", 1));
    assert_eq!(failed(&server, SignIn::Saved, &*store).reason, Reason::NoSavedLogin);
    assert_eq!(server.connections(), 0);
}

#[test]
fn a_code_makes_a_key_that_is_kept_before_it_goes_out() {
    let old = login(SIGN_IN_INVITE, "old", 1);
    for by_link in [false, true] {
        let (server, store) = (Server::start(), Memory::with(Slot::Current, old.clone()));
        let gate = server.serve({
            let (store, old) = (Arc::clone(&store), old.clone());
            move |next| {
                let mut gate = next();
                gate.greet();
                let request = gate.device();
                let pending = store.get(Slot::Pending).expect("the key is not kept");
                assert_eq!(*request.proof().unwrap().0, public(&pending));
                assert_eq!(store.get(Slot::Current), Some(old));
                let who = if by_link { SignedInAs::Owner } else { SignedInAs::InvitedClassic };
                gate.let_in(who, "named");
                (request, pending, gate)
            }
        });
        let gateway = sign_in(&server, if by_link { link() } else { invite("Named") }, &*store).unwrap();
        let (request, pending, _) = gate.join().unwrap();
        match request {
            DeviceRequest::Redeem { code, account, label, .. } if !by_link => {
                assert!(code == INVITE.parse().unwrap());
                assert_eq!((account.as_str(), label.as_str()), ("Named", "a phone"));
            }
            DeviceRequest::LinkClaim { code, label, .. } if by_link => {
                assert!(code == LINK.parse().unwrap());
                assert_eq!(label, "a phone");
            }
            other => panic!("{other:?}"),
        }
        let method = if by_link { SIGN_IN_LINK_CODE } else { SIGN_IN_INVITE };
        let expected = SavedLogin { device_key: pending.device_key, ..login(method, "named", 0) };
        assert_eq!(
            (gateway.player.account.as_str(), gateway.player.principal, gateway.player.method),
            ("named", expected.principal, method)
        );
        assert_eq!(store.get(Slot::Current), Some(expected));
        assert_eq!(store.get(Slot::Pending), None);
    }
}

fn reason_of(refusal: DeviceRefusal) -> (Reason, u32) {
    let reason = match refusal {
        DeviceRefusal::Disabled => Reason::ClassicOff,
        DeviceRefusal::BadCode => Reason::BadCode,
        DeviceRefusal::BadProof => Reason::BadProof,
        DeviceRefusal::UnknownDevice => Reason::UnknownDevice,
        DeviceRefusal::AccountNameTaken => Reason::NameTaken,
        DeviceRefusal::InvalidName => Reason::InvalidName,
        DeviceRefusal::RateLimited => return (Reason::RateLimited, 0),
        DeviceRefusal::Banned => Reason::Banned,
        DeviceRefusal::OwnerProofStale => Reason::OwnerProofStale,
        DeviceRefusal::AccountInUse => Reason::AccountInUse,
        DeviceRefusal::NotAllowed => Reason::NotAllowed,
        DeviceRefusal::TooManyDevices => Reason::TooManyDevices,
        DeviceRefusal::Unavailable => Reason::Unavailable,
    };
    (reason, refusal.code())
}

/// Every refusal of the first signed request, one connection each.
fn refusals(server: &Server) -> thread::JoinHandle<Vec<DeviceRequest>> {
    server.serve(|next| {
        let one = |refusal| {
            let mut gate = next();
            gate.greet();
            let request = gate.device();
            gate.refuse_and_close(refusal);
            request
        };
        DeviceRefusal::ALL.map(one).into()
    })
}

#[test]
fn a_refused_saved_login_stays() {
    let (server, saved) = (Server::start(), login(SIGN_IN_INVITE, "a", 1));
    let store = Memory::with(Slot::Current, saved.clone());
    let gate = refusals(&server);
    for refusal in DeviceRefusal::ALL {
        let ended = failed(&server, SignIn::Saved, &*store);
        assert_eq!((ended.reason, ended.detail), reason_of(refusal));
        assert_eq!(store.get(Slot::Current).as_ref(), Some(&saved));
    }
    assert!(gate.join().unwrap().iter().all(|request| is_login(request, &saved)));
}

#[test]
fn a_refused_code_takes_its_key_along_and_leaves_the_old_login() {
    let old = login(SIGN_IN_INVITE, "old", 1);
    for by_link in [false, true] {
        let server = Server::start();
        let gate = refusals(&server);
        for refusal in DeviceRefusal::ALL {
            let store = Memory::with(Slot::Current, old.clone());
            let ended = failed(&server, if by_link { link() } else { invite("new") }, &*store);
            let (current, pending) = (store.get(Slot::Current).unwrap(), store.get(Slot::Pending));
            if by_link && refusal == DeviceRefusal::AccountInUse {
                assert_eq!((ended.reason, ended.detail), (Reason::Linked, refusal.code()));
                assert!(current != old && current.method == SIGN_IN_LINK_CODE && pending.is_none());
                continue;
            }
            assert_eq!((ended.reason, ended.detail), reason_of(refusal));
            assert_eq!(current, old, "{refusal:?}");
            let unsure = matches!(refusal, DeviceRefusal::AccountInUse | DeviceRefusal::Unavailable);
            assert_eq!(pending.is_some(), unsure, "{refusal:?}");
        }
        gate.join().unwrap();
    }
}

#[test]
fn a_linked_device_signs_in_with_its_key_once_the_pc_is_gone() {
    let (server, store) = (Server::start(), Arc::new(Memory::default()));
    let gate = server.serve(|next| {
        let mut first = next();
        first.greet();
        let claim = first.device();
        first.refuse(DeviceRefusal::AccountInUse);
        first.gone();
        let mut second = next();
        second.greet();
        let login = second.device();
        second.let_in(SignedInAs::Owner, "owner");
        (claim, login)
    });
    assert_eq!(failed(&server, link(), &*store).reason, Reason::Linked);
    let saved = store.get(Slot::Current).unwrap();
    assert_eq!(sign_in(&server, SignIn::Saved, &*store).unwrap().player.account, "owner");
    let (claim, login) = gate.join().unwrap();
    assert_eq!(*claim.proof().unwrap().0, public(&saved));
    assert!(is_login(&login, &saved));
}

#[test]
fn a_code_whose_answer_is_lost_is_not_sent_again() {
    for by_link in [false, true] {
        let how = || if by_link { link() } else { invite("new") };
        let (server, store) = (Server::start(), Arc::new(Memory::default()));
        let gate = server.serve(|next| {
            let mut first = next();
            first.greet();
            let request = first.device();
            first.conn.close(0, b"");
            let mut second = next();
            second.greet();
            let login = second.device();
            second.let_in(SignedInAs::Owner, "new");
            (request, login)
        });
        assert_eq!(failed(&server, how(), &*store).reason, Reason::Closed);
        let pending = store.get(Slot::Pending).expect("the key is gone");
        assert_eq!(store.get(Slot::Current), None);
        drop(sign_in(&server, how(), &*store).unwrap());
        let (request, again) = gate.join().unwrap();
        assert_eq!(*request.proof().unwrap().0, public(&pending));
        assert!(is_login(&again, &pending));
        assert_eq!(store.get(Slot::Current).map(|login| login.device_key), Some(pending.device_key));
        assert_eq!(store.get(Slot::Pending), None);
    }
}

#[test]
fn a_key_that_the_realm_never_took_makes_room_for_a_new_one() {
    let pending = login(SIGN_IN_INVITE, "new", 1);
    for closes in [false, true] {
        let (server, store) = (Server::start(), Memory::with(Slot::Pending, pending.clone()));
        let gate = server.serve(move |next| {
            let mut gate = next();
            gate.greet();
            let login = gate.device();
            if closes {
                gate.refuse_and_close(DeviceRefusal::UnknownDevice);
                gate = next();
                gate.greet();
            } else {
                gate.refuse(DeviceRefusal::UnknownDevice);
            }
            let redeem = gate.device();
            gate.let_in(SignedInAs::InvitedClassic, "new");
            (login, redeem)
        });
        drop(sign_in(&server, invite("new"), &*store).unwrap());
        let (first, second) = gate.join().unwrap();
        assert!(is_login(&first, &pending));
        assert!(matches!(second, DeviceRequest::Redeem { .. }));
        assert_eq!(*second.proof().unwrap().0, public(&store.get(Slot::Current).unwrap()));
        assert!(store.get(Slot::Pending).is_none() && store.get(Slot::Current).unwrap().device_key != pending.device_key);
    }
}

#[test]
fn a_pending_key_that_is_refused_keeps_the_code_back() {
    for method in [SIGN_IN_INVITE, SIGN_IN_LINK_CODE] {
        let pending = login(method, "", 1);
        let server = Server::start();
        let gate = refusals(&server);
        for refusal in DeviceRefusal::ALL {
            let store = Memory::with(Slot::Pending, pending.clone());
            if refusal == DeviceRefusal::UnknownDevice {
                // Goes on with a new connection, which the test above covers. Here it only takes this server's turn.
                assert_eq!(
                    failed(&server, SignIn::Saved, &*Memory::with(Slot::Current, pending.clone())).reason,
                    Reason::UnknownDevice
                );
                continue;
            }
            let ended = failed(&server, invite("new"), &*store);
            let known = refusal == DeviceRefusal::AccountInUse;
            let linked = known && method == SIGN_IN_LINK_CODE;
            assert_eq!((ended.reason, ended.detail), if linked { (Reason::Linked, refusal.code()) } else { reason_of(refusal) });
            assert_eq!(store.get(if known { Slot::Current } else { Slot::Pending }).as_ref(), Some(&pending), "{refusal:?}");
            assert_eq!(store.get(if known { Slot::Pending } else { Slot::Current }), None, "{refusal:?}");
        }
        assert!(gate.join().unwrap().iter().all(|request| is_login(request, &pending)));
    }
}

#[test]
fn a_key_that_can_t_be_kept_costs_no_code() {
    let (server, store) = (Server::start(), Arc::new(Memory::default()));
    let gate = server.serve(|next| {
        let mut first = next();
        first.greet();
        first.gone();
        let mut second = next();
        second.greet();
        second.device();
        second.let_in(SignedInAs::InvitedClassic, "new");
        second.gone();
    });
    *store.refuses.lock().unwrap() = Some(Slot::Pending);
    assert_eq!(failed(&server, invite("new"), &*store).reason, Reason::Storage);
    *store.refuses.lock().unwrap() = Some(Slot::Current);
    assert_eq!(failed(&server, invite("new"), &*store).reason, Reason::Storage);
    assert!(store.get(Slot::Pending).is_some() && store.get(Slot::Current).is_none());
    gate.join().unwrap();
}

#[test]
fn what_can_t_be_right_is_not_sent() {
    let (server, store) = (Server::start(), Memory::default());
    let coded = |code: &str| SignIn::Invite { code: Secret::new(code.into()), account: "a".into(), label: String::new() };
    for (how, reason) in [
        (coded("0123-4567"), Reason::BadCode),
        (coded("0123-4567-89ab-cdeu"), Reason::BadCode),
        (SignIn::LinkCode { code: Secret::new(vec![0xff; 8]), label: String::new() }, Reason::BadCode),
        (invite(""), Reason::InvalidName),
        (invite("a234567890123456"), Reason::InvalidName),
        (invite("a\nb"), Reason::InvalidName),
        (SignIn::LinkCode { code: Secret::new(LINK.into()), label: "a".repeat(33) }, Reason::Internal),
        (
            SignIn::Owner { account: "a".repeat(32), password: Secret::new(vec![b'a']), proof: Arc::new(Proof(None)) },
            Reason::InvalidName,
        ),
        (
            SignIn::Owner { account: "\u{3a9}mega".into(), password: Secret::new(vec![b'a']), proof: Arc::new(Proof(None)) },
            Reason::InvalidName,
        ),
    ] {
        assert_eq!(failed(&server, how, &store).reason, reason);
    }
    assert_eq!(server.connections(), 0);
}

#[test]
fn a_gateway_with_another_certificate_gets_nothing() {
    let (server, store) = (Server::start(), Memory::default());
    let other = Realm::new(&server.addr().to_string(), None, crate::Trust::Fingerprint([1; 32])).unwrap();
    for how in [invite("new"), owner(None)] {
        let ended = Gateway::sign_in(&other, how, &store, &Stop::new(), limit()).err().unwrap();
        assert_eq!(ended.reason, Reason::Certificate);
    }
    assert_eq!((server.connections(), store.get(Slot::Pending)), (0, None));
}

#[test]
fn the_owner_signs_in_with_password_and_proof() {
    let (server, store) = (Server::start(), Memory::default());
    let gate = server.serve(|next| {
        let mut gate = next();
        gate.greet();
        password(&mut gate, 0, None);
        challenge(&mut gate);
        identity(&mut gate, RealmIdentityResult::Ok);
        gate
    });
    let gateway = sign_in(&server, owner(None), &store).unwrap();
    assert_eq!(
        (gateway.player.account.as_str(), gateway.player.principal, gateway.player.method),
        ("Owner", PRINCIPAL_OWNER, SIGN_IN_OWNER_FILE)
    );
    assert!(matches!(gateway.player.seat, SeatKey::Owner(_)));
    gate.join().unwrap();
    assert!(store.get(Slot::Current).is_none() && store.get(Slot::Pending).is_none());
}

#[test]
fn an_owner_may_have_a_name_in_latin_1() {
    let (server, store) = (Server::start(), Memory::default());
    let gate = server.serve(|next| {
        let mut gate = next();
        gate.greet();
        let logon: client::LogonResponse2 = gate.take(0x3a);
        gate.send(0x3a, &server::LogonResponse2 { status: 1, info: None });
        logon.account
    });
    let how = SignIn::Owner { account: "Zo\u{eb}".into(), password: Secret::new(vec![b'a']), proof: Arc::new(Proof(None)) };
    assert_eq!(failed(&server, how, &store).reason, Reason::BadPassword);
    assert_eq!(gate.join().unwrap(), "Zo\u{eb}");
}

/// A proof that takes until the test lets it go.
struct Slow(Mutex<(mpsc::Sender<()>, mpsc::Receiver<()>)>);

impl OwnerProof for Slow {
    fn prove(&self, _: &ProofBinding) -> Result<OwnerProofParts, Reason> {
        let both = self.0.lock().unwrap();
        both.0.send(()).unwrap();
        let _ = both.1.recv_timeout(Duration::from_secs(20));
        Err(Reason::OwnerFileBroken)
    }
}

#[test]
fn neither_a_stop_nor_the_deadline_waits_for_a_slow_proof() {
    for stops in [true, false] {
        let (server, stop) = (Server::start(), Stop::new());
        let gate = server.serve(|next| {
            let mut gate = next();
            gate.greet();
            password(&mut gate, 0, None);
            challenge(&mut gate);
            gate.gone();
        });
        let (started, starts) = mpsc::channel();
        let (go_on, waits) = mpsc::channel();
        let SignIn::Owner { account, password, .. } = owner(None) else { unreachable!() };
        let how = SignIn::Owner { account, password, proof: Arc::new(Slow(Mutex::new((started, waits)))) };
        let client = thread::spawn({
            let (realm, stop) = (realm(&server), stop.clone());
            let until = if stops { limit() } else { Instant::now() + Duration::from_secs(4) };
            move || Gateway::sign_in(&realm, how, &Memory::default(), &stop, until).err().expect("signed in")
        });
        starts.recv_timeout(Duration::from_secs(20)).unwrap();
        let started = Instant::now();
        if stops {
            stop.stop();
        }
        let ended = client.join().unwrap();
        assert_eq!(ended.reason, if stops { Reason::None } else { Reason::Internal });
        assert!(started.elapsed() < Duration::from_secs(10), "took {:?}", started.elapsed());
        gate.join().unwrap();
        drop(go_on);
    }
}

#[test]
fn a_gateway_that_takes_nothing_does_not_answer() {
    let (go_on, waits) = mpsc::channel::<()>();
    let server = Server::start();
    let gate = server.serve(move |next| {
        let mut gate = next();
        gate.info();
        gate.check();
        let _ = waits.recv();
    });
    let stop = Stop::new();
    let mut session = Session::open(&realm(&server), Call { stop: &stop, until: limit() }).unwrap();
    fill(&session.writer, &[0; 8000]);
    let ended = session.announce(Call { stop: &stop, until: Instant::now() + Duration::from_millis(100) }).unwrap_err();
    assert_eq!(ended.reason, Reason::NoAnswer);
    drop(go_on);
    gate.join().unwrap();
}

#[test]
fn what_the_gateway_says_to_a_password() {
    const CASES: [(u32, Option<&str>, Reason, u32); 8] = [
        (1, None, Reason::BadPassword, 1),
        (2, None, Reason::BadPassword, 2),
        (6, Some("Account already in use."), Reason::AccountInUse, 6),
        (6, Some("Too many logon attempts. Try again later."), Reason::RateLimited, 0),
        (6, Some("Realm temporarily unavailable."), Reason::Unavailable, 6),
        (6, Some("This realm requires a QUIC connection."), Reason::NotAllowed, 6),
        (6, None, Reason::NotAllowed, 6),
        (9, None, Reason::NotAllowed, 9),
    ];
    let server = Server::start();
    let gate = server.serve(|next| {
        for (status, info, ..) in CASES {
            let mut gate = next();
            gate.greet();
            password(&mut gate, status, info);
            gate.gone();
        }
    });
    for (_, _, reason, detail) in CASES {
        let ended = failed(&server, owner(None), &Memory::default());
        assert_eq!((ended.reason, ended.detail), (reason, detail));
    }
    gate.join().unwrap();
}

#[test]
fn what_the_gateway_says_to_a_proof() {
    const CASES: [(RealmIdentityResult, Reason); 4] = [
        (RealmIdentityResult::BadProof, Reason::OwnerRefused),
        (RealmIdentityResult::BoundToAnotherIdentity, Reason::OtherOwner),
        (RealmIdentityResult::Expired, Reason::OwnerFileOld),
        (RealmIdentityResult::NotRequired, Reason::OwnerRefused),
    ];
    let server = Server::start();
    let gate = server.serve(|next| {
        for (code, _) in CASES {
            let mut gate = next();
            gate.greet();
            password(&mut gate, 0, None);
            challenge(&mut gate);
            identity(&mut gate, code);
            gate.gone();
        }
        let mut gate = next();
        gate.greet();
        password(&mut gate, 0, None);
        challenge(&mut gate);
        gate.gone();
        let mut gate = next();
        gate.greet();
        password(&mut gate, 0, None);
        gate.send(0xe6, &server::RealmIdentityProof::Challenge { challenge: vec![5; 31] });
        gate.gone();
    });
    for (code, reason) in CASES {
        let ended = failed(&server, owner(None), &Memory::default());
        assert_eq!((ended.reason, ended.detail), (reason, code.as_u32()));
    }
    assert_eq!(failed(&server, owner(Some(Reason::OwnerFileBroken)), &Memory::default()).reason, Reason::OwnerFileBroken);
    assert_eq!(failed(&server, owner(None), &Memory::default()).reason, Reason::Protocol);
    gate.join().unwrap();
}

#[test]
fn a_gateway_that_takes_no_1_14d_client() {
    let server = Server::start();
    let gate = server.serve(|next| {
        // Only a plain end says that.
        let ends: [fn(&mut Gate); 2] = [
            |gate| gate.conn.close(7, b""),
            |gate| {
                std::io::Write::write_all(&mut gate.stream, &[0xff, 0xe8]).unwrap();
                gate.finish();
            },
        ];
        for end in ends {
            let mut gate = next();
            gate.info();
            gate.check();
            gate.read();
            end(&mut gate);
        }
        let mut gate = next();
        gate.info();
        gate.check();
        gate.read();
        gate.conn.close(0, b"");
        let mut gate = next();
        gate.info();
        gate.check();
        gate.read();
        gate.finish();
        let mut gate = next();
        gate.info();
        gate.check();
        gate.read();
        gate.refuse_and_close(DeviceRefusal::Disabled);
        let mut gate = next();
        gate.info();
        gate.read();
        gate.send(0x51, &server::AuthCheck { result: 0x101, info: String::new() });
        gate.gone();
        let mut gate = next();
        gate.read();
        gate.send(0x50, &server::AuthInfo { logon_type: 2, value_string: CBytes(b"AAECAw==".to_vec()), ..Default::default() });
        gate.gone();
    });
    let off = Reason::ClassicOff;
    let others = [(Reason::Closed, 7), (Reason::Lost, 0)];
    for (reason, detail) in
        others.into_iter().chain([(off, 0), (off, 0), (off, 1), (Reason::ClientTooOld, 0x101), (Reason::Protocol, 0)])
    {
        let ended = failed(&server, owner(None), &Memory::default());
        assert_eq!((ended.reason, ended.detail), (reason, detail));
    }
    gate.join().unwrap();
}

#[test]
fn answers_that_make_no_sense() {
    let reply = |reply: DeviceReply| d2_bnet::frame::bncs_frame(0xe8, &reply.to_body().unwrap()).unwrap();
    let good = reply(DeviceReply::SignedIn { principal: SignedInAs::InvitedClassic, account: "new".into() });
    let mut longer = good.clone();
    longer.push(0);
    longer[2] += 1;
    let answers = vec![
        vec![0, 0xe8, 4, 0],
        vec![0xff, 0xe8, 3, 0],
        vec![0xff, 0xe8, 1, 0x20],
        vec![0xff, 0x0f, 4, 0],
        vec![0xff, 0x25, 7, 0, 1, 2, 3],
        longer,
        reply(DeviceReply::Announced { forms: 1, nonce: [1; 32] }),
    ];
    let count = answers.len();
    let server = Server::start();
    let gate = server.serve(move |next| {
        for answer in answers {
            let mut gate = next();
            gate.greet();
            gate.device();
            std::io::Write::write_all(&mut gate.stream, &answer).unwrap();
            gate.gone();
        }
    });
    for at in 0..count {
        let store = Memory::default();
        assert_eq!(failed(&server, invite("new"), &store).reason, Reason::Protocol, "{at}");
        assert!(store.get(Slot::Pending).is_some());
    }
    gate.join().unwrap();
}

#[derive(Clone, Copy, PartialEq, Debug)]
enum Act {
    Silent,
    Close,
    Stop,
}

/// The gateway goes along for `phase` steps and then does something else.
fn in_phase(by_owner: bool, phase: usize, act: Act) {
    let steps: &[fn(&mut Gate)] = if by_owner {
        &[Gate::info, Gate::check, Gate::announced, |gate| password(gate, 0, None), challenge]
    } else {
        &[Gate::info, Gate::check, Gate::announced]
    };
    let (server, stop, store) = (Server::start(), Stop::new(), Arc::new(Memory::default()));
    let (send, reached) = mpsc::channel();
    let gate = server.serve(move |next| {
        let mut gate = next();
        steps[..phase].iter().for_each(|step| step(&mut gate));
        // After the password's answer it is the gateway's turn to ask.
        if phase != 4 {
            gate.read().unwrap();
        }
        send.send(()).unwrap();
        match act {
            Act::Close => gate.conn.close(0, b""),
            Act::Silent | Act::Stop => while gate.read().is_some() {},
        }
    });
    let client = thread::spawn({
        let (realm, stop, store) = (realm(&server), stop.clone(), Arc::clone(&store));
        let until = if act == Act::Silent { Instant::now() + Duration::from_secs(4) } else { limit() };
        let how = if by_owner { owner(None) } else { invite("new") };
        move || Gateway::sign_in(&realm, how, &*store, &stop, until).err().expect("signed in")
    });
    reached.recv_timeout(Duration::from_secs(20)).unwrap();
    let acted = Instant::now();
    if act == Act::Stop {
        stop.stop();
    }
    let ended = client.join().unwrap();
    let expected = match act {
        Act::Silent => Reason::NoAnswer,
        Act::Close if phase == 2 => Reason::ClassicOff,
        // During the handshake QUIC says only that the connection has ended, not that the server closed it.
        Act::Close if phase == 0 && ended.reason == Reason::Lost => Reason::Lost,
        Act::Close => Reason::Closed,
        Act::Stop => Reason::None,
    };
    assert_eq!(ended.reason, expected, "owner {by_owner}, phase {phase}, {act:?}: {ended}");
    assert!(acted.elapsed() < Duration::from_secs(10), "phase {phase}, {act:?} took {:?}", acted.elapsed());
    assert_eq!(store.get(Slot::Pending).is_some(), !by_owner && phase == 3);
    gate.join().unwrap();
}

fn in_every_phase(act: Act) {
    thread::scope(|scope| {
        for (by_owner, phases) in [(false, 0..4), (true, 2..6)] {
            phases.for_each(|phase| drop(scope.spawn(move || in_phase(by_owner, phase, act))));
        }
    });
}

#[test]
fn silence_ends_every_phase_at_the_deadline() {
    in_every_phase(Act::Silent);
}

#[test]
fn a_close_ends_every_phase() {
    in_every_phase(Act::Close);
}

#[test]
fn a_stop_ends_every_phase_at_once() {
    in_every_phase(Act::Stop);
}
