//! Checks that rules.rs agrees with contracts/PACKETS.md and contracts/PACKETS-C2S.md; that each of their rows does what
//! it says is the work of properties.rs, which goes through all of them. Run with XPLAY_CONTRACTS pointing to the contracts folder.
// SPDX-License-Identifier: AGPL-3.0-or-later
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::panic, clippy::indexing_slicing)]

use std::collections::BTreeMap;
use std::fs;
use std::path::PathBuf;

use xplay_world::rules::{Rule, client_rule, server_rule};

fn contracts_dir() -> PathBuf {
    PathBuf::from(std::env::var("XPLAY_CONTRACTS").expect("set XPLAY_CONTRACTS to the contracts folder"))
}

fn parse_table(text: &str, heading: &str, end_marker: &str) -> BTreeMap<u8, String> {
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
        let prev = rows.insert(id, rule);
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
        let contract = s2c.get(&id).map(String::as_str);
        // 0xEC arrives as ServerMessage::Mod after net demultiplexes channels, never as a raw Packet.
        let ok = if id == 0xEC { contract == Some("convert") && actual == Rule::Stop } else { rule_matches(contract, actual) };
        if !ok {
            mismatches.push(format!("S2C 0x{id:02X}: contract={contract:?}, rules.rs={actual:?}"));
        }
    }
    for id in 0..=u8::MAX {
        let actual = client_rule(id);
        let contract = c2s.get(&id).map(String::as_str);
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
