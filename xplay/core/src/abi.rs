//! The numbers and structures of `xplay/include/d2_xplay_client.h`. `tests/header.rs` compares both sides.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::ffi::c_char;

pub const ABI_VERSION: u32 = 4;

pub const MAX_BNET_FRAME: usize = 8192;
pub const MAX_REALM_FRAME: usize = 1024;
/// `Game.cpp` reads each message into 512 bytes.
pub const MAX_GAME_FRAME: usize = 512;

pub const TRUST_FINGERPRINT: u32 = 1;
pub const TRUST_CA: u32 = 2;

/// A bit of [`LoginInfo`]'s `reserved`: this session may create and play class 7.
pub const LOGIN_CLASS7: u32 = 1;

pub const EVENT_BACKGROUND: i32 = 1;
pub const EVENT_FOREGROUND: i32 = 2;
pub const EVENT_NETWORK_CHANGED: i32 = 3;

/// Fixed on the engine's side; the server's own number is another one in each game.
pub const PAGES_CHANNEL: u16 = 6;
pub const PAGES_HEADER: usize = 5;
pub const PAGES_MAX_PAYLOAD: usize = 224;
pub const DEVMENU_CHANNEL: u16 = 8;
pub const VENDOR_REFRESH_CHANNEL: u16 = 9;
pub const BELT_REFILL_CHANNEL: u16 = 10;
pub const STASHSEND_CHANNEL: u16 = 11;
/// Library to engine only: wide states and the Warlock's events.
pub const WARLOCK_CHANNEL: u16 = 12;
/// A wide state with the longest stat stream; the other channels keep [`PAGES_MAX_PAYLOAD`].
pub const WARLOCK_MAX_PAYLOAD: usize = 255;

pub const MAX_TABLE_ROWS: u32 = 65536;

macro_rules! numbers {
    ($(#[$doc:meta])* $name:ident { $($item:ident = $value:literal,)* }) => {
        $(#[$doc])*
        #[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
        #[repr(i32)]
        pub enum $name { $($item = $value,)* }

        impl $name {
            pub const ALL: &'static [Self] = &[$(Self::$item,)*];

            pub const fn code(self) -> i32 {
                self as i32
            }

            pub const fn from_code(code: i32) -> Option<Self> {
                match code {
                    $($value => Some(Self::$item),)*
                    _ => None,
                }
            }
        }
    };
}

numbers! {
    /// `XP_E_*`: what a call returns below 0.
    CallError {
        Argument = -1,
        State = -2,
        Empty = -3,
        Ended = -4,
        Space = -5,
        Full = -6,
        Refused = -7,
        Busy = -8,
        Internal = -9,
        Abi = -10,
        NoRealm = -11,
    }
}

numbers! {
    /// `XP_CHANNEL_*`.
    Channel {
        Bnet = 0,
        Realm = 1,
        Game = 2,
    }
}

numbers! {
    /// `XP_STATE_*`.
    State {
        Closed = 0,
        Opening = 1,
        Open = 2,
        Ended = 3,
    }
}

numbers! {
    /// `XP_REASON_*`: why a channel ended. The menus have words for each one.
    Reason {
        None = 0,
        Internal = 1,
        Protocol = 2,
        Closed = 3,
        Lost = 4,
        NoNetwork = 10,
        NoAddress = 11,
        NoAnswer = 12,
        Certificate = 13,
        ClassicOff = 20,
        ClientTooOld = 21,
        Unavailable = 22,
        BadProof = 31,
        Exists = 33,
        InvalidName = 34,
        RateLimited = 35,
        Banned = 36,
        AccountClosed = 37,
        InUse = 38,
        NotAllowed = 39,
        WrongPassword = 41,
        NoAccount = 42,
        NoEndpoint = 60,
        Ticket = 61,
        Warlock = 62,
        Area = 63,
        Mods = 64,
        SeatProof = 65,
        GameFull = 66,
        GameOver = 67,
        Revoked = 68,
        NeedsExpansion = 69,
        NotTranslatable = 70,
        TooSlow = 71,
        Page = 72,
    }
}

numbers! {
    /// `XP_TABLE_*`: the engine's tables that `xp_set_tables` brings.
    TableKind {
        Stats = 1,
        Skills = 2,
        Monsters = 3,
        Looks = 4,
        Objects = 5,
        States = 6,
        Classes = 7,
        Items = 8,
        Runes = 9,
        Counts = 10,
    }
}

impl TableKind {
    /// `XP_ROW_*`.
    pub const fn row_size(self) -> usize {
        match self {
            Self::Stats => 12,
            Self::Skills | Self::Monsters => 2,
            Self::Looks => 16,
            Self::Objects | Self::States | Self::Classes => 1,
            Self::Items => 40,
            Self::Runes => 48,
            Self::Counts => 36,
        }
    }
}

impl Channel {
    pub const fn max_frame(self) -> usize {
        match self {
            Self::Bnet => MAX_BNET_FRAME,
            Self::Realm => MAX_REALM_FRAME,
            Self::Game => MAX_GAME_FRAME,
        }
    }
}

#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct Config {
    pub struct_size: u32,
    pub abi_version: u32,
    pub host: *const c_char,
    pub server_name: *const c_char,
    pub trust: *const u8,
    pub trust_size: u32,
    pub trust_kind: u32,
    pub data_dir: *const c_char,
    pub client_version: *const c_char,
}

/// Holds a pointer to the password, so it has no `Debug`.
#[derive(Clone, Copy)]
#[repr(C)]
pub struct Credentials {
    pub struct_size: u32,
    pub reserved: u32,
    pub account: *const c_char,
    pub password: *const c_char,
}

#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct LoginInfo {
    pub struct_size: u32,
    pub reserved: u32,
    pub account: [u8; 32],
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(C)]
pub struct ChannelInfo {
    pub struct_size: u32,
    pub state: i32,
    pub reason: i32,
    pub detail: u32,
    pub opened: u32,
    pub waiting: u32,
}

#[derive(Clone, Copy, Debug)]
#[repr(C)]
pub struct LocalGameParams {
    pub struct_size: u32,
    pub abi_version: u32,
    pub data_dir: *const c_char,
    pub mod_mpq_dir: *const c_char,
    pub mods_dir: *const c_char,
    pub save_dir: *const c_char,
    pub character: *const c_char,
    pub char_class: u8,
    pub difficulty: u8,
    pub expansion: u8,
    pub hardcore: u8,
    pub ladder: u8,
    pub has_seed: u8,
    pub reserved: u16,
    pub seed: u32,
}
