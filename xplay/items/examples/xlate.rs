// SPDX-License-Identifier: AGPL-3.0-or-later
//! Runs the crate over files of cases; the README has the formats.
#![allow(clippy::indexing_slicing)]

mod tsv;

use std::fs::File;
use std::io::{self, BufRead, BufReader, BufWriter, Write};

use serde_json::{Value, json};
use tsv::{Res, unhex};
use xplay_items::{Error, Event, LegacyTables, Output, Translator, maps, save};

const USAGE: &str = "xlate --tables T wire|save-to-native|save-to-legacy IN OUT\nxlate dump-maps";

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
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
            run(command, &tsv::read(tables)?.load()?, input, output)
        }
        _ => Err(USAGE.into()),
    }
}
