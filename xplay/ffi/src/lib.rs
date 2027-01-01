//! The C functions of `xplay/include/d2_xplay_client.h`. The only crate with `unsafe`.
//!
//! Each function checks what it is given, copies it and calls the client. A panic ends all channels and never gets out.
// SPDX-License-Identifier: AGPL-3.0-or-later

mod channels;
mod client;
#[cfg(feature = "fuzz-hooks")]
pub mod fuzz_hooks;
mod line;
mod local_sp;
mod log;
mod network;
mod play;
mod tables;
mod text;
mod translate;

use std::ffi::{c_char, c_void};
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::path::PathBuf;
use std::sync::{Arc, LazyLock, Mutex, MutexGuard, PoisonError, TryLockError};
use std::time::Duration;

use xplay_core::abi::*;
use xplay_core::translate::ModChannel;
use xplay_net::{Credentials as Login, Realm, SignIn, Trust, check};

use channels::{Channels, Received};
use client::{Client, login_info};
use log::Log;
use network::Network;

const MOST_TRUST: usize = 65536;

/// They outlive a client: a reader may still wait when it goes, and `opened` never starts anew.
static CHANNELS: LazyLock<Arc<Channels>> = LazyLock::new(Arc::default);
static LOG: LazyLock<Arc<Log>> = LazyLock::new(Arc::default);
static CLIENT: Mutex<Option<Arc<Client>>> = Mutex::new(None);
/// Held by `xp_open`, `xp_close` and `xp_sign_out` for all they do.
static LIFE: Mutex<()> = Mutex::new(());

/// Runs a call; a panic never gets out.
fn call(f: impl FnOnce() -> Result<(), CallError>) -> i32 {
    match catch_unwind(AssertUnwindSafe(f)) {
        Ok(Ok(())) => 0,
        Ok(Err(error)) => error.code(),
        Err(_) => {
            // Nothing here can panic but a broken lock, and those are taken over.
            let _ = catch_unwind(|| {
                LOG.line("a fault inside a call ended all channels");
                CHANNELS.end_all(Reason::Internal);
            });
            CallError::Internal.code()
        }
    }
}

fn only_one() -> Result<MutexGuard<'static, ()>, CallError> {
    match LIFE.try_lock() {
        Ok(guard) => Ok(guard),
        Err(TryLockError::Poisoned(broken)) => Ok(broken.into_inner()),
        Err(TryLockError::WouldBlock) => Err(CallError::Busy),
    }
}

fn slot() -> MutexGuard<'static, Option<Arc<Client>>> {
    CLIENT.lock().unwrap_or_else(PoisonError::into_inner)
}

fn client() -> Result<Arc<Client>, CallError> {
    slot().clone().ok_or(CallError::State)
}

fn channel(number: i32) -> Result<Channel, CallError> {
    Channel::from_code(number).ok_or(CallError::Argument)
}

/// # Safety
/// `structure` is null or begins with a readable `u32`.
unsafe fn has_size<T>(structure: *const T) -> Result<(), CallError> {
    // SAFETY: every structure of the header begins with its size.
    if structure.is_null() || unsafe { structure.cast::<u32>().read() } as usize != size_of::<T>() {
        return Err(CallError::Argument);
    }
    Ok(())
}

/// # Safety
/// `size` and `buffer` are null or good for writing, `buffer` for `capacity` bytes.
unsafe fn received(buffer: *mut u8, capacity: u32, size: *mut u32, take: impl FnOnce(&mut [u8]) -> Received) -> i32 {
    if !size.is_null() {
        // SAFETY: not null, else by the caller's promise.
        unsafe { size.write(0) };
    }
    call(|| {
        if size.is_null() || (buffer.is_null() && capacity > 0) {
            return Err(CallError::Argument);
        }
        let room = match capacity {
            0 => &mut [][..],
            // Nothing handed out is longer, and a caller that names too many bytes loses nothing by it.
            // SAFETY: not null, and at most as many bytes as the caller promised.
            _ => unsafe { std::slice::from_raw_parts_mut(buffer, (capacity as usize).min(MAX_BNET_FRAME)) },
        };
        let (length, result) = take(room);
        // SAFETY: not null.
        unsafe { size.write(length as u32) };
        result
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn xp_abi_version() -> u32 {
    ABI_VERSION
}

#[unsafe(no_mangle)]
pub extern "C" fn xp_build_info() -> *const c_char {
    concat!("xplay realm library ", env!("CARGO_PKG_VERSION"), ", AGPL-3.0-or-later\0").as_ptr().cast()
}

/// # Safety
/// `config` is null or as the header says.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn xp_open(config: *const Config) -> i32 {
    call(|| {
        let _life = only_one()?;
        let numbers = config.cast::<u32>();
        // SAFETY: not null, and the size is the first number in every version of the structure.
        if numbers.is_null() || (unsafe { numbers.read() } as usize) < 2 * size_of::<u32>() {
            return Err(CallError::Argument);
        }
        // SAFETY: the version is the second one, and there is room for both.
        if unsafe { numbers.add(1).read() } != ABI_VERSION {
            return Err(CallError::Abi);
        }
        // SAFETY: the caller's promise, here and for each pointer in it; the size says that the structure is whole.
        let (host, name, trust) = unsafe {
            has_size(config)?;
            let c = &*config;
            let host = text::text(c.host, 0..=255)?;
            let name = text::optional(c.server_name, 1..=255)?;
            let trust = match c.trust_kind {
                TRUST_FINGERPRINT => {
                    let bytes = text::bytes(c.trust, c.trust_size, 32..=32)?;
                    Trust::Fingerprint(bytes.try_into().map_err(|_| CallError::Argument)?)
                }
                TRUST_CA => Trust::Ca(text::bytes(c.trust, c.trust_size, 1..=MOST_TRUST)?.to_vec()),
                _ => return Err(CallError::Argument),
            };
            // Nothing is kept on the disk.
            text::optional(c.data_dir, 1..=4096)?;
            text::text(c.client_version, 1..=32)?;
            (host, name, trust)
        };
        if slot().is_some() {
            return Err(CallError::State);
        }
        let realm = Realm::new(&host, name.as_deref(), trust)?;
        let network = Box::new(Network::new(realm, translate::world, Arc::clone(&LOG)));
        CHANNELS.unshut();
        *slot() = Some(Arc::new(Client::new(Arc::clone(&CHANNELS), Arc::clone(&LOG), network)));
        LOG.line("open");
        Ok(())
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn xp_close() -> i32 {
    call(|| {
        let _life = only_one()?;
        let client = slot().take();
        if let Some(client) = client {
            client.close();
            LOG.line("closed");
        }
        Ok(())
    })
}

/// # Safety
/// `credentials` is null or as the header says.
unsafe fn login(credentials: *const Credentials, longest_name: usize) -> Result<Login, CallError> {
    // SAFETY: the caller's promise, here and for each pointer in it.
    unsafe {
        has_size(credentials)?;
        let c = &*credentials;
        if c.reserved != 0 {
            return Err(CallError::Argument);
        }
        Ok(Login { account: text::text(c.account, 1..=longest_name)?, password: text::secret(c.password, 1..=64)? })
    }
}

/// # Safety
/// `credentials` is null or as the header says.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn xp_sign_in(credentials: *const Credentials) -> i32 {
    call(|| {
        // SAFETY: the caller's promise.
        let login = unsafe { login(credentials, 31) }?;
        client()?.sign_in(SignIn::Existing(login))
    })
}

/// # Safety
/// `credentials` is null or as the header says.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn xp_create_account(credentials: *const Credentials) -> i32 {
    call(|| {
        // SAFETY: the caller's promise.
        let login = unsafe { login(credentials, 15) }?;
        client()?.sign_in(SignIn::New(login))
    })
}

/// # Safety
/// `out` is null or as the header says.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn xp_signed_in(out: *mut LoginInfo) -> i32 {
    call(|| {
        // SAFETY: the caller's promise.
        unsafe { has_size(out) }?;
        let info = login_info(&client()?.signed_in().ok_or(CallError::State)?);
        // SAFETY: not null, and of this size.
        unsafe { out.write(info) };
        Ok(())
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn xp_sign_out() -> i32 {
    call(|| {
        let _life = only_one()?;
        client()?.sign_out();
        Ok(())
    })
}

/// # Safety
/// `rows` is null or good for reading `row_size * row_count` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn xp_set_tables(kind: u32, row_size: u32, row_count: u32, rows: *const c_void) -> i32 {
    call(|| {
        // SAFETY: the caller's promise.
        let (kind, rows) = unsafe { tables::copy(kind, row_size, row_count, rows) }?;
        client()?.set_table(kind, rows)
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn xp_open_channel(number: i32) -> i32 {
    call(|| match channel(number)? {
        Channel::Bnet => Err(CallError::Argument),
        channel => client()?.open_channel(channel),
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn xp_close_channel(number: i32) -> i32 {
    call(|| {
        let ch = channel(number)?;
        if let Some(c) = slot().clone() {
            c.close_channel(ch);
        } else {
            CHANNELS.close(ch);
        }
        Ok(())
    })
}

/// # Safety
/// `out` is null or as the header says.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn xp_get_channel(number: i32, out: *mut ChannelInfo) -> i32 {
    call(|| {
        let channel = channel(number)?;
        // SAFETY: the caller's promise.
        unsafe { has_size(out) }?;
        let info = CHANNELS.info(channel);
        let info = ChannelInfo {
            struct_size: size_of::<ChannelInfo>() as u32,
            state: info.state.code(),
            reason: info.reason.code(),
            detail: info.detail,
            opened: info.opened,
            waiting: info.waiting as u32,
        };
        // SAFETY: not null, and of this size.
        unsafe { out.write(info) };
        Ok(())
    })
}

/// # Safety
/// `frame` is null or good for reading `size` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn xp_send(number: i32, frame: *const u8, size: u32) -> i32 {
    call(|| {
        let channel = channel(number)?;
        // SAFETY: the caller's promise.
        let frame = unsafe { text::bytes(frame, size, 1..=channel.max_frame()) }?;
        check::engine_frame(channel, frame)?;
        if channel == Channel::Game
            && let Some(mod_channel) = check::optional_mod(frame)
            && CHANNELS.info(channel).state == State::Open
            && !client()?.has(mod_channel)
        {
            return Err(CallError::Refused);
        }
        CHANNELS.send(channel, frame)
    })
}

/// # Safety
/// `size` and `buffer` are null or good for writing, `buffer` for `capacity` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn xp_recv(number: i32, buffer: *mut u8, capacity: u32, size: *mut u32, timeout_ms: u32) -> i32 {
    let take = |room: &mut [u8]| match channel(number) {
        Ok(channel) => CHANNELS.recv(channel, room, Duration::from_millis(timeout_ms.into())),
        Err(error) => (0, Err(error)),
    };
    // SAFETY: the caller's promise.
    unsafe { received(buffer, capacity, size, take) }
}

#[unsafe(no_mangle)]
pub extern "C" fn xp_notify(event: i32) -> i32 {
    call(|| {
        let what = match event {
            EVENT_BACKGROUND => "the app is in the background",
            EVENT_FOREGROUND => "the app is back",
            EVENT_NETWORK_CHANGED => "another network",
            _ => return Err(CallError::Argument),
        };
        let client = client()?;
        LOG.line(what);
        // The phone may have changed its network while the app slept, without a word about it.
        if event != EVENT_BACKGROUND {
            client.network_changed();
        }
        Ok(())
    })
}

/// # Safety
/// `size` and `buffer` are null or good for writing, `buffer` for `capacity` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn xp_next_log(buffer: *mut c_char, capacity: u32, size: *mut u32) -> i32 {
    // SAFETY: the caller's promise.
    unsafe { received(buffer.cast(), capacity, size, |room| LOG.next(room)) }
}

#[unsafe(no_mangle)]
pub extern "C" fn xp_has_player_pages() -> i32 {
    i32::from(catch_unwind(|| client().is_ok_and(|client| client.has_pages())).unwrap_or(false))
}

fn has_mod(channel: ModChannel) -> i32 {
    i32::from(catch_unwind(|| client().is_ok_and(|client| client.has(channel))).unwrap_or(false))
}

#[unsafe(no_mangle)]
pub extern "C" fn xp_has_dev_menu() -> i32 {
    has_mod(ModChannel::DevMenu)
}

#[unsafe(no_mangle)]
pub extern "C" fn xp_has_vendor_refresh() -> i32 {
    has_mod(ModChannel::VendorRefresh)
}

#[unsafe(no_mangle)]
pub extern "C" fn xp_has_belt_refill() -> i32 {
    has_mod(ModChannel::BeltRefill)
}

#[unsafe(no_mangle)]
pub extern "C" fn xp_has_stash_send() -> i32 {
    has_mod(ModChannel::StashSend)
}

#[unsafe(no_mangle)]
pub extern "C" fn xp_has_shared_stash() -> i32 {
    i32::from(catch_unwind(|| client().is_ok_and(|client| client.has_shared_stash())).unwrap_or(false))
}

#[unsafe(no_mangle)]
pub extern "C" fn xp_sp_server_available() -> bool {
    catch_unwind(local_sp::server_available).unwrap_or(false)
}

/// # Safety
/// `params` is null or as the header says.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn xp_open_local_game(params: *const LocalGameParams) -> i32 {
    call(|| {
        let _life = only_one()?;
        let numbers = params.cast::<u32>();
        // SAFETY: not null, and the size is the first number in every version of the structure.
        if numbers.is_null() || (unsafe { numbers.read() } as usize) < 2 * size_of::<u32>() {
            return Err(CallError::Argument);
        }
        // SAFETY: the version is the second one, and there is room for both.
        if unsafe { numbers.add(1).read() } != ABI_VERSION {
            return Err(CallError::Abi);
        }
        // SAFETY: the caller's promise, here and for each pointer in it; the size says that the structure is whole.
        let spec = unsafe {
            has_size(params)?;
            let p = &*params;
            if p.reserved != 0 || p.char_class > 7 || p.difficulty > 2 {
                return Err(CallError::Argument);
            }
            let data_dir_str = text::text(p.data_dir, 1..=4096)?;
            let save_dir_str = text::text(p.save_dir, 1..=4096)?;
            if !local_sp::is_valid_host_dir(&data_dir_str) || !local_sp::is_valid_host_dir(&save_dir_str) {
                return Err(CallError::Argument);
            }
            let data_dir = PathBuf::from(data_dir_str);
            let mod_mpq_dir = text::optional(p.mod_mpq_dir, 0..=4096)?.filter(|s| !s.is_empty()).map(PathBuf::from);
            let mods_dir = text::optional(p.mods_dir, 0..=4096)?.filter(|s| !s.is_empty()).map(PathBuf::from);
            let save_dir = PathBuf::from(save_dir_str);
            let character = text::text(p.character, 1..=15)?;
            local_sp::LocalGameSpec {
                data_dir,
                mod_mpq_dir,
                mods_dir,
                save_dir,
                character,
                char_class: p.char_class,
                difficulty: p.difficulty,
                expansion: p.expansion != 0,
                hardcore: p.hardcore != 0,
                ladder: p.ladder != 0,
                seed: (p.has_seed != 0).then_some(p.seed),
            }
        };
        if !local_sp::server_available() {
            return Err(CallError::State);
        }
        if slot().is_some() {
            return Err(CallError::State);
        }
        let realm = Box::new(local_sp::LocalSpRealm::new(spec, translate::world, Arc::clone(&LOG)));
        CHANNELS.unshut();
        *slot() = Some(Arc::new(Client::new(Arc::clone(&CHANNELS), Arc::clone(&LOG), realm)));
        LOG.line("local single-player open");
        Ok(())
    })
}
