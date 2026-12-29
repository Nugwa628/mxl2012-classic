<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->
# xplay-items

Items between the D2R realm's form ("native") and the 1.14d form ("legacy"), both ways. The realm stays the only
owner of an item: the client gets a translated picture of it, and nothing the client sends carries item contents.

| Module | What it does |
| --- | --- |
| `game` | `Items`: the realm library's `ItemTranslator`, with the wait limit and the counts for the log |
| `stream` | item messages 0x9C and 0x9D from realm to client; runeword names; the record of what the realm sent |
| `reverse` | the client's item packets and what each carries; it changes none |
| `save` | items in the save form |
| `codec`, `convert` | one record; one record in the other side's numbers |
| `tables`, `rows` | the 1.14d tables, handed over as rows or packed; the table says which engine field each value is |
| `maps` | what the shared id maps of `core` lack: item codes, and how stats are stored |

Row numbers come from `core::maps::MapBundle` only. Where it shows something else instead (a stand-in), an item drops the
stat with an event or is refused; only an ear shows the other class, with `class_replaced`. `src/maps_data.rs` holds what
the bundle lacks and is made by `tools/gen_maps.py`, which also checks that both table sets agree with the bundle.

## Use

The realm library makes the tables from what `xp_set_tables` brought, `LegacyTables::from_row_tables(maps, &rows)`, which
also does `check_realm`. It uses `Items::new(tables)` as `core::translate::ItemTranslator`:

- `may_pass` is always true. What is held goes into the same `Output` first, whole or not, so the wire order stays.
- `idle` releases a runeword whose runes did not come after 3 s without a message (`game::LONGEST_WAIT_MS` says why).
- `skipped` counts what was left out or is shown differently, by message id and fixed text, without values from the wire.
  `reset` keeps the counts.
- Only an item message of a wrong length is a `Fault`. An item that can't be shown never ends the game.

The translator below it, as the tools and tests use it:

```rust,ignore
let tables = LegacyTables::from_rows(Arc::new(MapBundle::median()?), &stats, &items, &runes, sizes)?;
tables.check_realm()?;
let mut translator = Translator::new(tables);

let mut out = Vec::new();
translator.push(packet_from_realm, &mut out); // every packet, item message or not
for output in out.drain(..) {
    match output {
        Output::Item { packet, .. } => send(&packet),
        Output::Refused { stand_in, reason, .. } => { log(reason); if let Some(p) = stand_in { send(&p) } }
        Output::Foreign => send_translated_elsewhere(packet_from_realm),
    }
}
```

`flush` when the connection ends, `forget(guid)` when the unit is gone, `reset` when the game ends.

## What this crate changes, and what it leaves to `world`

This crate changes bytes only in 0x9C and 0x9D and in item save records. No client packet carries item contents or an
item code, so none is changed here. Client packets 0x3C and 0x51 carry a skill number; `reverse::check` reports them as
`Carries::Skill`, and `world` converts them. The item stat update 0x3E from the realm is `world`'s too: it takes the stat
id and parameter from `convert::stat_and_param`, the function item stats go through here, and leaves the value as it is
(only item records have the Save Add bias).

## xlate

    xlate --tables T wire           IN OUT
    xlate --tables T save-to-native IN OUT
    xlate --tables T save-to-legacy IN OUT
    xlate dump-maps

`IN` and `OUT` are files with one JSON object per line; `-` is stdin or stdout. There is one output line per input line,
in the same order. Unknown fields are ignored. A failed case has `error` set and never stops the run.

| Command | In | Out |
| --- | --- | --- |
| `wire` | `case_id`, `packets`: whole messages in hex, opcode first | `case_id`, `packets`, `native_kept`, `push_packets`, `push_events`, `client_packets`, `events`, `error` |
| `save-to-native`, `save-to-legacy` | `case_id`, `records_hex`: one item and its socketed records, each filled to a byte | `case_id`, `records_hex`, `events`, `error` |

- `wire` handles each line as a connection of its own and flushes at its end. Packets come out in the order they went in.
- A packet that could not be translated adds a `refused` event (`guid`, `reason`, `stand_in`) and sets `error`. If
  `stand_in` is true, its place in `packets` holds the stand-in; if false, the packet is missing.
- `push_packets` and `push_events` are the same case through `Translator::push` alone, `client_packets` through
  `ItemTranslator` as the realm library calls it (a text instead of a list if the game would have ended). All must equal
  `packets` and `events`.
- `native_kept` has one entry per packet that went in: the native packet the translator holds for its item right after the
  packet's own output, or null if it holds none.
- A server 0x0A for an item (unit type 4) passes in its place, and the item is forgotten.
- Other events: `stat_dropped` and `parameter_dropped` (`stat`, `param`, `raw`), `value_clamped` (`stat`, `raw`, `shown`),
  `class_replaced` (`class`, `shown`), `unique_row_unknown` (`row`), `runeword_unresolved`, `shadow_evicted` (`evicted`). Stat ids are native, `raw` and
  `shown` are stored values. In `wire` they also have the `guid` of the item.

`T` has tab separated rows, numbers in decimal unless named hex; lines that start with `#` are skipped:

    stat  id        save_bits  save_add    save_param_bits  val_shift       encode
    item  class_id  code_hex   component   flags_hex        types_csv
    rune  row       string_id  itypes_csv  etypes_csv       rune_codes_csv  complete
    size  setitems     rows
    size  uniqueitems  rows
    size  books        rows

`dump-maps` prints the maps, tab separated:

    map               table        legacy         native
    native_only_stat  id           save_bits      save_param_bits
    save_add          legacy_stat  legacy         native
    code              legacy_hex   native_hex

## The stand-in

An item that can't be translated is shown as a stand-in: 1.14d's short form with the item's place, id, base and size.
1.14d reads it as an unidentified low quality item of level 1. Nothing in 1.14d stops or reads out of range for it,
whatever row the item had before:

- The name of an unidentified item is the base's name (`GetItemName`); the monster, set and unique rows are not looked up.
  A body part therefore shows no monster.
- The price looks up a monster row with the item's row number, 0 for a new item, and checks that it is there
  (`CalcTransactionCost`). The server sets the real price.
- Sockets sit in an inventory that the base's table row gives it, so runes that follow a refused parent still go in.
- The size comes from the base's table row, so it takes the same cells.
- With an action that only moves an item, the stand-in has the reload flag, so 1.14d has it and not a mix of it and the
  item from before. The first good packet after it has the flag too (`stream`). A socketed item then shows empty sockets
  until the realm sends what is in them again.
- A place that the client ends the game on (a shared stash page, mode 7, no such body slot, a place on the ground for an
  action that puts the item elsewhere) has no stand-in; 1.14d keeps what it had.

A skill that 1.14d can't hold is left out and not sent as another number, also because the price code reads the skill's row
without a check.

## Tests

    cargo test
    XPLAY_TABLES=tables.tsv cargo test --release --test real_tables -- --ignored --nocapture
    cargo run --example fuzz_seeds DIR           # makes DIR/wire, DIR/stream and DIR/save
    cargo +nightly fuzz run wire DIR/wire        # also: stream, save

The first uses made-up tables. The second takes a table file in the format above, which is not in the repository, and goes
through every base, stat and runeword. The seeds are generated, so keep fuzz corpora outside the repository.
