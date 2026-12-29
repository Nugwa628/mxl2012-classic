//! Checks that rules.rs agrees with contracts/PACKETS.md and contracts/PACKETS-C2S.md, and that every pass or convert
//! row appears in a test. Run with XPLAY_CONTRACTS pointing to the contracts folder.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

use std::collections::{BTreeMap, BTreeSet};
use std::fs;
use std::path::{Path, PathBuf};

use xplay_world::rules::{Rule, client_rule, server_rule};

#[derive(Debug)]
struct Row {
    rule: String,
    classic_form: String,
}

fn contracts_dir() -> PathBuf {
    PathBuf::from(std::env::var("XPLAY_CONTRACTS").expect("set XPLAY_CONTRACTS to the contracts folder"))
}

fn parse_table(text: &str, heading: &str, end_marker: &str) -> BTreeMap<u8, Row> {
    let start = text.find(heading).expect("table heading not found");
    let rest = &text[start..];
    let end = rest[heading.len()..].find(end_marker).map(|n| n + heading.len()).unwrap_or(rest.len());
    let mut rows = BTreeMap::new();
    for line in rest[..end].lines() {
        let Some(after) = line.strip_prefix("| `") else { continue };
        let Some((id_str, _)) = after.split_once("` |") else { continue };
        let Some(hex) = id_str.strip_prefix("0x") else { continue };
        let id = u8::from_str_radix(hex, 16).expect("valid hex opcode");
        let cols: Vec<&str> = line.trim_matches('|').split(" | ").map(str::trim).collect();
        assert_eq!(cols.len(), 8, "0x{id:02X}: expected 8 columns");
        let rule = cols[4].trim_matches('`').to_owned();
        assert!(matches!(rule.as_str(), "pass" | "convert" | "drop" | "refuse"), "0x{id:02X}: unknown rule {rule}");
        let prev = rows.insert(id, Row { rule, classic_form: cols[3].to_owned() });
        assert!(prev.is_none(), "0x{id:02X}: duplicate row");
    }
    assert!(!rows.is_empty(), "no rows parsed for {heading}");
    rows
}

fn rule_matches(contract: Option<&str>, actual: Rule) -> bool {
    match contract {
        Some("pass") => actual == Rule::Pass,
        Some("convert") => matches!(actual, Rule::Convert(_)),
        Some("drop") => actual == Rule::Drop,
        Some("refuse") => matches!(actual, Rule::Refuse | Rule::Stop),
        None => actual == Rule::Stop,
        _ => false,
    }
}

#[test]
#[ignore = "needs XPLAY_CONTRACTS pointing to the contracts folder"]
fn rules_match_the_contract() {
    let dir = contracts_dir();
    let s2c_text = fs::read_to_string(dir.join("PACKETS.md")).expect("read PACKETS.md");
    let c2s_text = fs::read_to_string(dir.join("PACKETS-C2S.md")).expect("read PACKETS-C2S.md");
    let s2c = parse_table(&s2c_text, "## Master S2C Packet Table", "### Unassigned S2C Opcode Gaps");
    let c2s = parse_table(&c2s_text, "## Master C2S Packet Table", "\n## ");

    let mut mismatches = Vec::new();
    for id in 0..=u8::MAX {
        let actual = server_rule(id);
        let contract = s2c.get(&id).map(|r| r.rule.as_str());
        // 0xEC arrives as ServerMessage::Mod after net demultiplexes channels, never as a raw Packet.
        let ok = if id == 0xEC { contract == Some("convert") && actual == Rule::Stop } else { rule_matches(contract, actual) };
        if !ok {
            mismatches.push(format!("S2C 0x{id:02X}: contract={contract:?}, rules.rs={actual:?}"));
        }
    }
    for id in 0..=u8::MAX {
        let actual = client_rule(id);
        let contract = c2s.get(&id).map(|r| r.rule.as_str());
        // 0xEA, 0xEC and 0xED are produced by net/pages rather than World::engine_message.
        let ok = if matches!(id, 0xEA | 0xEC | 0xED) {
            contract == Some("convert") && actual == Rule::Stop
        } else {
            rule_matches(contract, actual)
        };
        if !ok {
            mismatches.push(format!("C2S 0x{id:02X}: contract={contract:?}, rules.rs={actual:?}"));
        }
    }
    assert!(mismatches.is_empty(), "contract vs rules.rs mismatches:\n{}", mismatches.join("\n"));
}

fn scan_hex_ids(text: &str, out: &mut BTreeSet<u8>) {
    let bytes = text.as_bytes();
    let mut i = 0;
    while i + 4 <= bytes.len() {
        if bytes[i] == b'0' && matches!(bytes[i + 1], b'x' | b'X') {
            let prev_ok = i == 0 || !(bytes[i - 1].is_ascii_alphanumeric() || bytes[i - 1] == b'_');
            let next_ok = i + 4 == bytes.len() || !bytes[i + 4].is_ascii_hexdigit();
            if prev_ok && next_ok && bytes[i + 2].is_ascii_hexdigit() && bytes[i + 3].is_ascii_hexdigit() {
                if let Ok(hex) = std::str::from_utf8(&bytes[i + 2..i + 4])
                    && let Ok(id) = u8::from_str_radix(hex, 16)
                {
                    out.insert(id);
                }
                i += 4;
                continue;
            }
        }
        i += 1;
    }
}

fn collect_test_ids(tests_dir: &Path) -> BTreeSet<u8> {
    let mut found = BTreeSet::new();
    for entry in fs::read_dir(tests_dir).expect("read tests/") {
        let path = entry.expect("dir entry").path();
        if path.extension().and_then(|e| e.to_str()) != Some("rs") {
            continue;
        }
        if path.file_name().and_then(|n| n.to_str()) == Some("contract.rs") {
            continue;
        }
        let text = fs::read_to_string(&path).expect("read test file");
        scan_hex_ids(&text, &mut found);
    }
    found
}

#[test]
#[ignore = "needs XPLAY_CONTRACTS pointing to the contracts folder"]
fn every_pass_or_convert_row_has_a_test() {
    let dir = contracts_dir();
    let s2c_text = fs::read_to_string(dir.join("PACKETS.md")).expect("read PACKETS.md");
    let c2s_text = fs::read_to_string(dir.join("PACKETS-C2S.md")).expect("read PACKETS-C2S.md");
    let s2c = parse_table(&s2c_text, "## Master S2C Packet Table", "### Unassigned S2C Opcode Gaps");
    let c2s = parse_table(&c2s_text, "## Master C2S Packet Table", "\n## ");

    let tests_dir = Path::new(env!("CARGO_MANIFEST_DIR")).join("tests");
    let tested = collect_test_ids(&tests_dir);

    let mut missing = Vec::new();
    for (&id, row) in &s2c {
        if matches!(row.rule.as_str(), "pass" | "convert") && !tested.contains(&id) {
            missing.push(format!("S2C 0x{id:02X} ({})", row.rule));
        }
    }
    for (&id, row) in &c2s {
        // Skip rows with no 1.14d form (0xEA, 0xEC, 0xED), which belong to net/pages rather than world.
        if matches!(row.rule.as_str(), "pass" | "convert") && !row.classic_form.starts_with("`N/A") && !tested.contains(&id) {
            missing.push(format!("C2S 0x{id:02X} ({})", row.rule));
        }
    }
    assert!(missing.is_empty(), "pass/convert rows with no 0xNN test in tests/*.rs ({}):\n{}", missing.len(), missing.join("\n"));
}
