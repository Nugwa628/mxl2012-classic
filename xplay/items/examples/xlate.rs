// SPDX-License-Identifier: AGPL-3.0-or-later
//! Runs the crate over files of cases; the README has the formats.
#![allow(clippy::indexing_slicing)]

use std::error::Error as StdError;
use std::fs::File;
use std::io::{self, BufRead, BufReader, BufWriter, Write};

use serde_json::{Value, json};
use xplay_items::{Error, Event, ItemRow, LegacyTables, Output, RuneRow, StatRow, Translator, maps, save};

type Res<T> = Result<T, Box<dyn StdError>>;

const USAGE: &str = "xlate --tables T wire|save-to-native|save-to-legacy IN OUT\nxlate dump-maps";

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

fn unhex(text: &str) -> Res<Vec<u8>> {
    if !text.is_ascii() || !text.len().is_multiple_of(2) {
        return Err("not hex".into());
    }
    (0..text.len()).step_by(2).map(|at| Ok(u8::from_str_radix(text.get(at..at + 2).unwrap_or(""), 16)?)).collect()
}

fn code(text: &str) -> Res<[u8; 4]> {
    unhex(text)?.try_into().map_err(|_| "a code has 4 bytes".into())
}

fn ids<const N: usize>(text: &str) -> Res<[u16; N]> {
    let all = text.split(',').map(|t| if t == "-" { Ok(0) } else { t.parse() }).collect::<Result<Vec<u16>, _>>()?;
    all.try_into().map_err(|_| format!("{N} ids wanted: {text}").into())
}

fn load(path: &str) -> Res<LegacyTables> {
    let (mut stats, mut items, mut runes) = (Vec::new(), Vec::new(), Vec::new());
    for line in BufReader::new(File::open(path)?).lines() {
        let line = line?;
        let row: Vec<&str> = line.split('\t').collect();
        match row[..] {
            _ if line.starts_with('#') || line.is_empty() => {}
            ["stat", id, bits, add, param_bits, shift, encode] => stats.push(StatRow {
                id: id.parse()?,
                save_bits: bits.parse()?,
                save_add: add.parse()?,
                save_param_bits: param_bits.parse()?,
                val_shift: shift.parse()?,
                encode: encode.parse()?,
            }),
            ["item", class_id, code_hex, component, flags, types] => items.push(ItemRow {
                class_id: class_id.parse()?,
                code: code(code_hex)?,
                component: component.parse()?,
                flags: u16::from_str_radix(flags, 16)?,
                types: types.split(',').filter(|t| *t != "-").map(str::parse).collect::<Result<_, _>>()?,
            }),
            ["rune", row, string_id, itypes, etypes, codes, complete] => {
                let codes: Vec<_> =
                    codes.split(',').map(|c| if c == "-" { Ok(None) } else { code(c).map(Some) }).collect::<Res<_>>()?;
                runes.push(RuneRow {
                    row: row.parse()?,
                    string_id: string_id.parse()?,
                    itypes: ids(itypes)?,
                    etypes: ids(etypes)?,
                    runes: codes.try_into().map_err(|_| "6 runes wanted")?,
                    complete: complete == "1",
                });
            }
            _ => return Err(format!("not a table row: {line}").into()),
        }
    }
    let tables = LegacyTables::from_rows(&stats, &items, &runes)?;
    tables.check_realm()?;
    Ok(tables)
}

fn event(e: &Event) -> Value {
    match *e {
        Event::StatDropped { stat, param, raw } => json!({"kind": "stat_dropped", "stat": stat, "param": param, "raw": raw}),
        Event::ParameterDropped { stat, param, raw } => {
            json!({"kind": "parameter_dropped", "stat": stat, "param": param, "raw": raw})
        }
        Event::ValueClamped { stat, raw, shown } => json!({"kind": "value_clamped", "stat": stat, "raw": raw, "shown": shown}),
        Event::ClassReplaced { class, shown } => json!({"kind": "class_replaced", "class": class, "shown": shown}),
        Event::RunewordUnresolved => json!({"kind": "runeword_unresolved"}),
        Event::ShadowEvicted { guid } => json!({"kind": "shadow_evicted", "evicted": guid}),
        _ => json!({"kind": "other", "text": format!("{e:?}")}),
    }
}

/// What one case gives: its packets or record, its events, and the first error.
struct Answer {
    field: &'static str,
    value: Value,
    events: Vec<Value>,
    error: Option<String>,
}

fn wire(case: &Value, tables: &LegacyTables) -> Res<Answer> {
    let packets = case["packets"].as_array().ok_or("no packets")?;
    let packets = packets.iter().map(|p| unhex(p.as_str().ok_or("a packet is no text")?)).collect::<Res<Vec<_>>>()?;
    let mut translator = Translator::new(tables.clone());
    let (mut out, mut events, mut error) = (Vec::new(), Vec::new(), None);
    let mut foreign = packets.iter().filter(|p| !xplay_items::packet::is_item(p));
    let mut outputs = Vec::new();
    for packet in &packets {
        translator.push(packet, &mut outputs);
    }
    translator.flush(&mut outputs);
    for output in outputs {
        let (guid, seen) = match output {
            Output::Foreign => {
                out.extend(foreign.next().map(|p| hex(p)));
                continue;
            }
            Output::Item { guid, packet, events } => {
                out.push(hex(&packet));
                (Some(guid), events)
            }
            Output::Refused { guid, reason, stand_in, events: seen } => {
                events.push(json!({"kind": "refused", "guid": guid, "reason": reason.to_string(), "stand_in": stand_in.is_some()}));
                error.get_or_insert(reason.to_string());
                out.extend(stand_in.map(|p| hex(&p)));
                (guid, seen)
            }
        };
        for e in &seen {
            let mut e = event(e);
            e["guid"] = json!(guid);
            events.push(e);
        }
    }
    Ok(Answer { field: "packets", value: json!(out), events, error })
}

fn records(case: &Value, change: impl Fn(&[u8]) -> Result<(Vec<u8>, Vec<Event>), Error>) -> Res<Answer> {
    let (bytes, events) = change(&unhex(case["records_hex"].as_str().ok_or("no records_hex")?)?)?;
    Ok(Answer { field: "records_hex", value: json!(hex(&bytes)), events: events.iter().map(event).collect(), error: None })
}

fn run(command: &str, tables: &LegacyTables, input: &str, output: &str) -> Res<()> {
    let from: Box<dyn BufRead> = if input == "-" { Box::new(io::stdin().lock()) } else { Box::new(BufReader::new(File::open(input)?)) };
    let mut to: Box<dyn Write> =
        if output == "-" { Box::new(BufWriter::new(io::stdout().lock())) } else { Box::new(BufWriter::new(File::create(output)?)) };
    let (field, empty) = if command == "wire" { ("packets", json!([])) } else { ("records_hex", json!("")) };
    for line in from.lines() {
        let line = line?;
        let case: Result<Value, _> = serde_json::from_str(&line);
        let id = case.as_ref().map_or(Value::Null, |c| c["case_id"].clone());
        let answer = case.map_err(Into::into).and_then(|case| match command {
            "wire" => wire(&case, tables),
            "save-to-native" => records(&case, |b| Ok((save::to_native(b, tables)?, Vec::new()))),
            _ => records(&case, |b| save::to_legacy(b, tables)),
        });
        let a = answer.unwrap_or_else(|e| Answer { field, value: empty.clone(), events: Vec::new(), error: Some(e.to_string()) });
        let mut line = json!({"case_id": id, "events": a.events, "error": a.error});
        line[a.field] = a.value;
        writeln!(to, "{line}")?;
    }
    Ok(to.flush()?)
}

fn dump_maps() -> Res<()> {
    let mut out = BufWriter::new(io::stdout().lock());
    for map in [maps::STATS, maps::SKILLS, maps::MONSTERS, maps::STATES] {
        for (legacy, native) in map.pairs() {
            writeln!(out, "map\t{}\t{legacy}\t{native}", map.name)?;
        }
    }
    for (id, bits, param_bits) in maps::native_only_stats() {
        writeln!(out, "native_only_stat\t{id}\t{bits}\t{param_bits}")?;
    }
    for (stat, legacy, native) in maps::save_adds() {
        writeln!(out, "save_add\t{stat}\t{legacy}\t{native}")?;
    }
    for (legacy, native) in maps::codes() {
        writeln!(out, "code\t{}\t{}", hex(&legacy), hex(&native))?;
    }
    Ok(out.flush()?)
}

fn main() -> Res<()> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    match args.iter().map(String::as_str).collect::<Vec<_>>()[..] {
        ["dump-maps"] => dump_maps(),
        ["--tables", tables, command @ ("wire" | "save-to-native" | "save-to-legacy"), input, output] => {
            run(command, &load(tables)?, input, output)
        }
        _ => Err(USAGE.into()),
    }
}
