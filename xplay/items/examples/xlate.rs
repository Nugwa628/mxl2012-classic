// SPDX-License-Identifier: AGPL-3.0-or-later
//! Runs the crate over files of cases; the README has the formats.
#![allow(clippy::indexing_slicing)]

mod tsv;

use std::fs::File;
use std::io::{self, BufRead, BufReader, BufWriter, Write};

use serde_json::{Value, json};
use tsv::{Res, unhex};
use xplay_core::maps::{Edition, MapBundle, Table};
use xplay_core::translate::{ItemTranslator, Output as Out};
use xplay_items::packet::is_item;
use xplay_items::{Error, Event, Items, LegacyTables, Output, Translator, maps, save};

const USAGE: &str = "xlate --tables T wire|save-to-native|save-to-legacy IN OUT\nxlate dump-maps";

fn hex(bytes: impl AsRef<[u8]>) -> String {
    bytes.as_ref().iter().map(|b| format!("{b:02x}")).collect()
}

fn event(e: &Event) -> Value {
    match *e {
        Event::StatDropped { stat, param, raw } => json!({"kind": "stat_dropped", "stat": stat, "param": param, "raw": raw}),
        Event::ParameterDropped { stat, param, raw } => {
            json!({"kind": "parameter_dropped", "stat": stat, "param": param, "raw": raw})
        }
        Event::ValueClamped { stat, raw, shown } => json!({"kind": "value_clamped", "stat": stat, "raw": raw, "shown": shown}),
        Event::ClassReplaced { class, shown } => json!({"kind": "class_replaced", "class": class, "shown": shown}),
        Event::UniqueRowUnknown { row } => json!({"kind": "unique_row_unknown", "row": row}),
        Event::RunewordUnresolved => json!({"kind": "runeword_unresolved"}),
        Event::ShadowEvicted { guid } => json!({"kind": "shadow_evicted", "evicted": guid}),
        _ => json!({"kind": "other", "text": format!("{e:?}")}),
    }
}

/// What one case gives: its fields, its events, and the first error.
struct Answer {
    fields: Vec<(&'static str, Value)>,
    events: Vec<Value>,
    error: Option<String>,
}

/// The guid of a server 0x0A that removes an item (unit type 4).
fn removed_item(packet: &[u8]) -> Option<u32> {
    match *packet {
        [0x0A, 4, a, b, c, d] => Some(u32::from_le_bytes([a, b, c, d])),
        _ => None,
    }
}

/// One case on its way through: a translator and what came out of it.
struct Run<'a> {
    translator: Translator,
    packets: &'a [Vec<u8>],
    out: Vec<String>,
    kept: Vec<Value>,
    events: Vec<Value>,
    error: Option<String>,
}

impl Run<'_> {
    /// Takes the outputs of the next packets. Each packet has one output, in order, so `kept` counts along.
    fn take(&mut self, outputs: &mut Vec<Output>) {
        for output in outputs.drain(..) {
            let packet = &self.packets[self.kept.len()];
            let (guid, seen) = match output {
                Output::Foreign => {
                    self.out.push(hex(packet));
                    self.kept.push(Value::Null);
                    continue;
                }
                Output::Item { guid, packet, events } => {
                    self.out.push(hex(&packet));
                    (Some(guid), events)
                }
                Output::Refused { opcode: _, guid, reason, stand_in, events } => {
                    let reason = reason.to_string();
                    self.events.push(json!({"kind": "refused", "guid": guid, "reason": reason, "stand_in": stand_in.is_some()}));
                    self.error.get_or_insert(reason);
                    self.out.extend(stand_in.map(|p| hex(&p)));
                    (guid, events)
                }
            };
            self.kept.push(json!(guid.and_then(|g| self.translator.native_packet(g)).map(hex)));
            for e in &seen {
                let mut e = event(e);
                e["guid"] = json!(guid);
                self.events.push(e);
            }
        }
    }
}

/// The case through [`Translator`]. With `help`, what is held is released here, so that `kept` is read before the next
/// packet can replace a record; without it, `push` alone has to keep the order.
fn stream<'a>(packets: &'a [Vec<u8>], tables: &LegacyTables, help: bool) -> Run<'a> {
    let translator = Translator::new(tables.clone());
    let mut run = Run { translator, packets, out: Vec::new(), kept: Vec::new(), events: Vec::new(), error: None };
    let mut outputs = Vec::new();
    for packet in packets {
        if help && !run.translator.waits_for(packet) {
            run.translator.flush(&mut outputs);
            run.take(&mut outputs);
        }
        run.translator.push(packet, &mut outputs);
        run.take(&mut outputs);
        if let Some(guid) = removed_item(packet) {
            run.translator.forget(guid);
        }
    }
    run.translator.flush(&mut outputs);
    run.take(&mut outputs);
    run
}

/// The case as the realm library does it, through [`ItemTranslator`]: every 1.14d message in order, foreign ones included.
fn client(packets: &[Vec<u8>], tables: &LegacyTables) -> Res<Vec<String>> {
    let mut items: Box<dyn ItemTranslator> = Box::new(Items::new(tables.clone()));
    let mut out = Out::default();
    for packet in packets {
        if is_item(packet) {
            items.item_message(packet, &mut out)?;
            continue;
        }
        if !items.may_pass(&mut out)? {
            return Err("a message had to wait".into());
        }
        if let Some(guid) = removed_item(packet) {
            items.item_removed(guid);
        }
        out.to_engine.push(packet).map_err(|e| e.to_string())?;
    }
    items.idle(0, &mut out)?;
    items.idle(u64::MAX, &mut out)?;
    Ok(out.to_engine.iter().map(hex).collect())
}

fn wire(case: &Value, tables: &LegacyTables) -> Res<Answer> {
    let packets = case["packets"].as_array().ok_or("no packets")?;
    let packets = packets.iter().map(|p| unhex(p.as_str().ok_or("a packet is no text")?)).collect::<Res<Vec<_>>>()?;
    let run = stream(&packets, tables, true);
    let push = stream(&packets, tables, false);
    let fields = vec![
        ("packets", json!(run.out)),
        ("native_kept", json!(run.kept)),
        ("push_packets", json!(push.out)),
        ("push_events", json!(push.events)),
        ("client_packets", client(&packets, tables).map_or_else(|e| json!(e.to_string()), |c| json!(c))),
    ];
    Ok(Answer { fields, events: run.events, error: run.error })
}

fn records(case: &Value, change: impl Fn(&[u8]) -> Result<(Vec<u8>, Vec<Event>), Error>) -> Res<Answer> {
    let (bytes, events) = change(&unhex(case["records_hex"].as_str().ok_or("no records_hex")?)?)?;
    Ok(Answer { fields: vec![("records_hex", json!(hex(&bytes)))], events: events.iter().map(event).collect(), error: None })
}

fn run(command: &str, tables: &LegacyTables, input: &str, output: &str) -> Res<()> {
    let from: Box<dyn BufRead> =
        if input == "-" { Box::new(io::stdin().lock()) } else { Box::new(BufReader::new(File::open(input)?)) };
    let mut to: Box<dyn Write> = if output == "-" {
        Box::new(BufWriter::new(io::stdout().lock()))
    } else {
        Box::new(BufWriter::new(File::create(output)?))
    };
    let empty = if command == "wire" {
        ["packets", "native_kept", "push_packets", "push_events", "client_packets"].map(|field| (field, json!([]))).to_vec()
    } else {
        vec![("records_hex", json!(""))]
    };
    for line in from.lines() {
        let line = line?;
        let case: Result<Value, _> = serde_json::from_str(&line);
        let id = case.as_ref().map_or(Value::Null, |c| c["case_id"].clone());
        let answer = case.map_err(Into::into).and_then(|case| match command {
            "wire" => wire(&case, tables),
            "save-to-native" => records(&case, |b| Ok((save::to_native(b, tables)?, Vec::new()))),
            _ => records(&case, |b| save::to_legacy(b, tables)),
        });
        let a = answer.unwrap_or_else(|e| Answer { fields: empty.clone(), events: Vec::new(), error: Some(e.to_string()) });
        let mut line = json!({"case_id": id, "events": a.events, "error": a.error});
        for (field, value) in a.fields {
            line[field] = value;
        }
        writeln!(to, "{line}")?;
    }
    Ok(to.flush()?)
}

fn dump_maps() -> Res<()> {
    let mut out = BufWriter::new(io::stdout().lock());
    let bundle = MapBundle::median()?;
    for table in [Table::ItemStatCost, Table::Skills, Table::MonStats, Table::States] {
        let mut pairs: Vec<_> = maps::pairs(&bundle, table).collect();
        pairs.sort_unstable();
        for (legacy, native) in pairs {
            writeln!(out, "map\t{}\t{legacy}\t{native}", table.name())?;
        }
    }
    for (id, bits, param_bits) in maps::native_only_stats(Edition::V005) {
        writeln!(out, "native_only_stat\t{id}\t{bits}\t{param_bits}")?;
    }
    for (stat, legacy, native) in maps::save_adds() {
        writeln!(out, "save_add\t{stat}\t{legacy}\t{native}")?;
    }
    for (legacy, native) in maps::codes() {
        writeln!(out, "code\t{}\t{}", hex(legacy), hex(native))?;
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
