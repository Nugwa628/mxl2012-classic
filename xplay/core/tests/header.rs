//! `core::abi` against `include/d2_xplay_client.h`: the same numbers and names, and the layout a C compiler gives.
// SPDX-License-Identifier: AGPL-3.0-or-later

#![allow(clippy::unwrap_used)]

use std::collections::BTreeMap;
use std::mem::{align_of, offset_of, size_of};
use std::path::{Path, PathBuf};
use std::process::Command;

use xplay_core::abi::*;

fn header() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../include/d2_xplay_client.h")
}

/// Every `#define XP_NAME number` of the header.
fn defines() -> BTreeMap<String, i64> {
    let text = std::fs::read_to_string(header()).unwrap();
    let define = |line: &str| {
        let (name, value) = line.strip_prefix("#define XP_")?.split_once(' ')?;
        let value = value.split("/*").next()?.trim().trim_matches(['(', ')']).trim_end_matches('u');
        Some((name.to_owned(), value.parse().ok()?))
    };
    text.lines().filter_map(define).collect()
}

/// `NoNetwork` to `NO_NETWORK`.
fn screaming(name: &str) -> String {
    let mut out = String::new();
    for c in name.chars() {
        if c.is_ascii_uppercase() && !out.is_empty() {
            out.push('_');
        }
        out.push(c.to_ascii_uppercase());
    }
    out
}

#[test]
fn every_number_is_the_headers() {
    let mut ours = BTreeMap::new();
    macro_rules! same { ($($name:ident)*) => { $(ours.insert(stringify!($name).to_owned(), i64::from($name));)* } }
    same!(ABI_VERSION TRUST_FINGERPRINT TRUST_CA MAX_TABLE_ROWS);
    same!(EVENT_BACKGROUND EVENT_FOREGROUND EVENT_NETWORK_CHANGED PAGES_CHANNEL);
    same!(DEVMENU_CHANNEL VENDOR_REFRESH_CHANNEL BELT_REFILL_CHANNEL STASHSEND_CHANNEL WARLOCK_CHANNEL);
    assert_eq!((ABI_VERSION, DEVMENU_CHANNEL, VENDOR_REFRESH_CHANNEL, BELT_REFILL_CHANNEL), (4, 8, 9, 10));
    assert_eq!((STASHSEND_CHANNEL, WARLOCK_CHANNEL, WARLOCK_MAX_PAYLOAD), (11, 12, 255));
    same!(LOGIN_CLASS7);
    macro_rules! sizes { ($($name:ident)*) => { $(ours.insert(stringify!($name).to_owned(), $name as i64);)* } }
    sizes!(MAX_BNET_FRAME MAX_REALM_FRAME MAX_GAME_FRAME PAGES_HEADER PAGES_MAX_PAYLOAD WARLOCK_MAX_PAYLOAD);
    macro_rules! list {
        ($prefix:literal $kind:ident) => {
            for item in $kind::ALL {
                assert_eq!($kind::from_code(item.code()), Some(*item));
                ours.insert(format!("{}_{}", $prefix, screaming(&format!("{item:?}"))), item.code().into());
            }
        };
    }
    list!("E" CallError);
    list!("CHANNEL" Channel);
    list!("STATE" State);
    list!("REASON" Reason);
    list!("TABLE" TableKind);
    for kind in TableKind::ALL {
        ours.insert(format!("ROW_{}", screaming(&format!("{kind:?}"))), kind.row_size() as i64);
    }
    ours.insert("OK".into(), 0);
    ours.insert("CHANNEL_COUNT".into(), Channel::ALL.len() as i64);
    assert_eq!(ours, defines());
}

#[test]
fn a_c_compiler_lays_it_out_the_same_way() {
    let mut checks = String::new();
    let mut check = |text: String, value: usize| checks += &format!("CHECK({text} == {value});\n");
    macro_rules! layout {
        ($rust:ident $c:literal $($field:ident)*) => {
            check(format!("sizeof({})", $c), size_of::<$rust>());
            check(format!("ALIGN({})", $c), align_of::<$rust>());
            $(check(format!("offsetof({}, {})", $c, stringify!($field)), offset_of!($rust, $field));)*
        };
    }
    layout!(Config "xp_config" struct_size abi_version host server_name trust trust_size trust_kind data_dir client_version);
    layout!(Credentials "xp_credentials" struct_size reserved account password);
    layout!(LoginInfo "xp_login_info" struct_size reserved account);
    layout!(ChannelInfo "xp_channel_info" struct_size state reason detail opened waiting);
    layout!(
        LocalGameParams "xp_local_game_params"
        struct_size abi_version data_dir mod_mpq_dir mods_dir save_dir character
        char_class difficulty expansion hardcore ladder has_seed reserved seed
    );
    for (compiler, flags, define) in [
        ("cc", ["-xc", "-std=c11"], "#define CHECK(x) _Static_assert(x, #x)\n#define ALIGN(x) _Alignof(x)\n"),
        ("c++", ["-xc++", "-std=c++17"], "#define CHECK(x) static_assert(x, #x)\n#define ALIGN(x) alignof(x)\n"),
    ] {
        let source = format!("#include \"d2_xplay_client.h\"\n#include <stddef.h>\n{define}{checks}");
        let file = Path::new(env!("CARGO_TARGET_TMPDIR")).join(format!("layout-{compiler}.txt"));
        std::fs::write(&file, source).unwrap();
        let out = Command::new(compiler)
            .args(flags)
            .args(["-Wall", "-Wextra", "-Werror", "-pedantic", "-fsyntax-only", "-I"])
            .arg(header().parent().unwrap())
            .arg(&file)
            .output()
            .unwrap();
        assert!(out.status.success(), "{compiler}: {}", String::from_utf8_lossy(&out.stderr));
    }
}
