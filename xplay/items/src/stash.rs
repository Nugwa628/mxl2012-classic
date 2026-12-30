// SPDX-License-Identifier: AGPL-3.0-or-later
//! [`Items`] as the shared stash adapter's [`StashItems`]: the own items, the stash image of a snapshot and the frames
//! that show one of its items. A shown item goes through a translator of its own, so the realm's stream is not touched.

use d2_bits::{Reader, Writer};
use d2_items::d2r_item_codec::item_from_d2r;
use d2_items::item_codec::{TablesData, layout_from_item};
use d2_items::layout::d2r_item::D2rItem;
use d2_save::layout::d2r_item_lists::{Params, Record};
use d2_save::layout::d2r_stash::D2rStash;
use d2_save::stash::{
    EXTENDED_STASH_VERSION, GOLD_LIMIT, MATERIAL_LIMIT, Stash, TAB_KIND_ADVANCED, TAB_KIND_REGULAR, Tab, item_code,
    sections_any, stack_count,
};
use d2_tables::{BaseColumns, DataProfile, SaveTables, StatColumns};
use xplay_core::frames::Frames;
use xplay_core::stash::{
    Material, MaterialsClosed, OwnItem, PageClosed, Show, StashItem, StashItems, StashPage, StashView, Where,
};
use xplay_core::translate::Fault;

use crate::codec::{self, Body, Item, Place, flag};
use crate::game::Items;
use crate::maps::code_to_legacy;
use crate::packet::{Effect, Frame, IN_SOCKET, ITEM_OWNED, ITEM_WORLD, UNIT_ITEM, UNIT_MONSTER};
use crate::stream::Output;
use crate::tables::{ItemRow, LegacyTables, Side, View, item_flag};

/// Store pages as a record writes them: the page plus one.
const WIRE_BAG: u32 = 1;
const WIRE_PERSONAL: u32 = 5;
const WIRE_SHARED: u32 = 6;

const MODE_STORED: u32 = 0;
const MODE_EQUIPPED: u32 = 1;
const MODE_BELT: u32 = 2;
const MODE_CURSOR: u32 = 4;
const MODE_SOCKETED: u32 = 6;

const PUT_IN_CONTAINER: u8 = 4;
const TO_CURSOR: u8 = 0x12;
const REMOVE_UNIT: u8 = 0x0A;
const ADD_TO_SHOP: u8 = 0x0B;
const REMOVE_FROM_SHOP: u8 = 0x0C;

/// The ids the shown item and its fillers have inside the translator; the real ones replace them.
const PARENT: u32 = 1;

const TYPE_GEM: u16 = 20;
const TYPE_RUNE: u16 = 74;

/// The codes of the engine's Materials, Median and Orbs stacks (`StackLists.cpp`); gems and runes go by their type.
#[rustfmt::skip]
const STACK_CODES: &[[u8; 3]] = &[
    *b"pk1", *b"pk2", *b"pk3", *b"mbr", *b"bey", *b"dhn", *b"tes", *b"ceh", *b"bet", *b"fed", *b"toa", *b"rvs", *b"rvl",
    *b"6o\xB5", *b"2o\xB5", *b"4o\xB5", *b"5o\xB5", *b"1o\xB5", *b"7o\xB5", *b"8o\xB5", *b"0o\xB5", *b"3o\xB5", *b"9o\xB5",
    *b"qus", *b"qut", *b"qux", *b"quy", *b"qul", *b"qum",
    *b"2x5", *b"2x6", *b"2x7", *b"2x8", *b"2x9", *b"vic", *b"mec", *b"l@l", *b"m@m", *b"o@o", *b"p@p", *b"q@q", *b"u@v",
    *b"eo7", *b"eo8", *b"eo9", *b"ey1", *b"ey2", *b"ey3", *b"ey4", *b"ey5", *b"ey6", *b"ey7", *b"ey8", *b"ey9", *b"et1",
    *b"0g7", *b"0g8", *b"0g0", *b"0g1", *b"0g2", *b"0g3", *b"0g4", *b"0g5", *b"0g6", *b"b@b",
    *b"zkw", *b"zku", *b"zkq", *b"zkx", *b"zky", *b"zkr", *b"zka", *b"zkb", *b"zkc", *b"zkd", *b"zke", *b"zkf",
    *b"quz", *b"zog", *b"zoh", *b"c@c", *b"!@B", *b"dog",
    *b"\xB501", *b"\xB502", *b"\xB503", *b"\xB504", *b"\xB505", *b"\xB506", *b"\xB507",
    *b"\xB508", *b"\xB509", *b"\xB510", *b"\xB511", *b"\xB512", *b"\xB513", *b"\xB514",
    *b"A0+", *b"B0+", *b"C0+", *b"D0+", *b"E0+", *b"F0+", *b"G0+", *b"H0+", *b"I0+", *b"J0+",
    *b"K0+", *b"L0+", *b"M0+", *b"N0+", *b"O0+", *b"P0+", *b"Q0+", *b"R0+", *b"S0+", *b"T0+",
    *b"&01", *b"&02", *b"&03", *b"&04", *b"&45", *b"&11", *b"&17", *b"&18", *b"&19", *b"&20",
    *b"&05", *b"&06", *b"&07", *b"&08", *b"&09", *b"&10", *b"&12", *b"&13", *b"&14", *b"&15",
    *b"&16", *b"&41", *b"&42", *b"&43", *b"&44", *b"&21", *b"&22", *b"&23", *b"&24", *b"&25",
    *b"&26", *b"&27", *b"&28", *b"&29", *b"&30", *b"&46", *b"&47", *b"&48", *b"&49", *b"&50",
    *b"&51", *b"&52", *b"&53", *b"&54", *b"&55", *b"&31", *b"&32", *b"&33", *b"&34", *b"&35",
    *b"&36", *b"&37", *b"&38", *b"&39", *b"&40", *b"&56", *b"&57", *b"&58", *b"&59", *b"&60",
    *b"&61", *b"&62", *b"&63", *b"&64", *b"&65", *b"&66", *b"&67", *b"&68", *b"&69", *b"&70",
    *b"&71", *b"&72", *b"&73", *b"&74", *b"&75", *b"&76", *b"&77", *b"&78", *b"&79", *b"&80",
    *b"&81", *b"&82", *b"&83", *b"&84", *b"&85", *b"&a1", *b"&a2", *b"&a3", *b"&a4", *b"&a5",
    *b"&86", *b"&87", *b"&88", *b"&89", *b"&90", *b"&91", *b"&92", *b"&93", *b"&94", *b"&95",
];

/// The realm's tables as the protocol crates read a save with them.
struct Realm<'a>(View<'a>);

impl SaveTables for Realm<'_> {
    fn base(&self, code: [u8; 4]) -> Option<BaseColumns> {
        let row = self.0.item(code)?;
        Some(BaseColumns {
            armor: row.is(item_flag::ARMOR),
            weapon: row.is(item_flag::WEAPON),
            gold: row.is(item_flag::GOLD),
            stackable: row.is(item_flag::STACKABLE),
            quest: row.is(item_flag::QUEST_DIFFICULTY),
            quest_diff_check: row.is(item_flag::QUEST_DIFFICULTY),
            charm: row.is(item_flag::CHARM),
            body_part: row.is(item_flag::BODY_PART) && !row.is(item_flag::PLAYER_BODY_PART),
            scroll_or_book: row.is(item_flag::SCROLL | item_flag::BOOK),
            ..BaseColumns::default()
        })
    }

    fn stat(&self, id: u16) -> Option<StatColumns> {
        let stat = self.0.stat(id.into())?;
        Some(StatColumns {
            save_bits: stat.save_bits,
            save_add: stat.save_add.into(),
            save_param_bits: stat.save_param_bits,
            ..StatColumns::default()
        })
    }

    fn data_profile(&self) -> DataProfile {
        DataProfile::D2r34Extended
    }
}

/// What the item a message is about is to the player: `None` if it is not one of their own, or no longer is.
pub(crate) fn own_item(tables: &LegacyTables, packet: &[u8]) -> Option<OwnItem> {
    let frame = Frame::parse(packet).ok()?;
    let shop = frame.opcode == ITEM_WORLD && matches!(frame.action, ADD_TO_SHOP | REMOVE_FROM_SHOP);
    if shop || matches!(frame.owner, Some((UNIT_MONSTER, _))) {
        return None;
    }
    // The short form is read even where the rest of a record is not, so such an item still blocks its cells.
    let item = codec::stand_in(frame.bits, tables.view(Side::Native))?;
    let row = tables.view(Side::Legacy).item(item.code())?;
    let Place::Stored { x, y, page, .. } = item.place else { return None };
    if frame.effect(item.flags) == Effect::Removes {
        return None;
    }
    let (x, y) = (u8::try_from(x).ok()?, u8::try_from(y).ok()?);
    let at = match (item.mode, page) {
        (MODE_CURSOR, _) => Where::Cursor,
        (MODE_STORED, WIRE_BAG) => Where::Bag { x, y },
        (MODE_STORED, WIRE_PERSONAL) => Where::Personal { x, y },
        (MODE_STORED | MODE_EQUIPPED | MODE_BELT, _) => Where::Other,
        _ => return None,
    };
    Some(OwnItem { guid: frame.guid, class: row.class_id, code: row.code, size: row.size, at })
}

/// The image with only one section of its own, so that what is wrong with another does not matter.
fn alone(tables: &LegacyTables, kind: u8, part: &[u8]) -> Option<Stash> {
    let empty = Stash::empty_extended_bytes();
    let (mut parts, _) = sections_any(&empty).ok()?;
    let slot = parts.iter_mut().find(|p| D2rStash::decode(p).is_ok_and(|s| s.header.kind == kind))?;
    *slot = part;
    Stash::parse_native(&parts.concat(), &Realm(tables.view(Side::Native))).ok()
}

/// The image with every gold above the limit taken out, which the section reader would refuse as a whole, and what
/// was there by section. A section's gold is at byte 12, its own length at byte 16.
fn without_excess_gold(stash: &[u8]) -> (Vec<u8>, Vec<Option<u32>>) {
    let mut image = stash.to_vec();
    let mut excess = Vec::new();
    let mut at = 0;
    while let Some(&[a, b, c, d, low, high]) = image.get(at + 12..at + 18) {
        let gold = u32::from_le_bytes([a, b, c, d]);
        let over = (gold > GOLD_LIMIT).then_some(gold);
        if over.is_some() && let Some(field) = image.get_mut(at + 12..at + 16) {
            field.fill(0);
        }
        excess.push(over);
        let length = usize::from(u16::from_le_bytes([low, high]));
        if length == 0 {
            break;
        }
        at += length;
    }
    (image, excess)
}

fn row_of<'a>(tables: &'a LegacyTables, item: &D2rItem) -> Option<&'a ItemRow> {
    tables.view(Side::Native).item(item_code(item).ok()?)
}

fn stash_item(tables: &LegacyTables, record: &Record) -> Option<StashItem> {
    let at = record.item.stored.as_ref()?;
    let mut raw = Writer::default();
    record.write(&mut raw, &Realm(tables.view(Side::Native))).ok()?;
    Some(StashItem { x: at.x, y: at.y, size: row_of(tables, &record.item)?.size, raw: raw.finish() })
}

fn page(tables: &LegacyTables, part: &[u8], gold: u32) -> Result<StashPage, PageClosed> {
    let closed = PageClosed { gold: Some(gold) };
    let stash = alone(tables, TAB_KIND_REGULAR, part).ok_or(closed)?;
    let [tab, ..] = &stash.pages;
    let items = tab.items.iter().map(|r| stash_item(tables, r)).collect::<Option<_>>().ok_or(closed)?;
    Ok(StashPage { gold, items })
}

fn material(stacks: &Items, record: &Record) -> Option<Material> {
    let class = row_of(stacks.tables(), &record.item)?;
    // An item alone carries no count or 0.
    let count = stack_count(&record.item).ok()?.unwrap_or(1).max(1);
    let number = stacks.stacks(class.code).then_some(class.class_id);
    // The realm's tables list the same items in the same order, so the server's class is the 1.14d number.
    (count <= MATERIAL_LIMIT).then_some(Material { class: class.class_id, number, count })
}

fn materials(items: &Items, part: &[u8]) -> Result<Vec<Material>, MaterialsClosed> {
    let stash = alone(items.tables(), TAB_KIND_ADVANCED, part).ok_or(MaterialsClosed)?;
    let Tab { items: records, .. } = &stash.materials;
    records.iter().map(|r| material(items, r)).collect::<Option<_>>().ok_or(MaterialsClosed)
}

/// A record of a save in the packet form, or `None` if the packet form can't hold it.
fn wire_item(tables: &LegacyTables, item: &D2rItem) -> Option<Item> {
    let view = tables.view(Side::Native);
    let realm = Realm(view);
    let (model, _) = item_from_d2r(item, &realm).ok()?;
    let layout = layout_from_item(&model, &TablesData(&realm)).ok()?;
    let mut save = b"JM".to_vec();
    save.extend(layout.encode(&realm).ok()?);
    let mut item = codec::read_save(&save, &mut 0, view).ok()?;
    let identified = item.flags & flag::IDENTIFIED != 0;
    match &mut item.body {
        Body::Compact(compact) => compact.realm = None,
        Body::Full(full) => {
            (full.seed, full.realm) = (None, None);
            if !identified {
                full.lists = None;
                let details = &mut full.details;
                (details.charm, details.magic, details.row, details.names) = (None, None, None, None);
            }
        }
        Body::Short { .. } => {}
    }
    Some(item)
}

/// A packet as the realm would send it for `item`.
fn native_packet(tables: &LegacyTables, item: &Item, guid: u32, parent: Option<u32>) -> Option<Vec<u8>> {
    let view = tables.view(Side::Native);
    let bits = codec::write_wire(item, view).ok()?;
    let (opcode, action) = match parent {
        Some(_) => (ITEM_OWNED, IN_SOCKET),
        None => (ITEM_WORLD, PUT_IN_CONTAINER),
    };
    let component = view.item(item.code())?.component;
    let owner = parent.map(|guid| (UNIT_ITEM, guid));
    Frame { opcode, action, component, guid, owner, bits: &bits }.encode().ok()
}

/// What the translator made, at the place and under the ids the engine is to have it.
struct Shown {
    guid: u32,
    how: Show,
    x: u8,
    y: u8,
}

impl Shown {
    fn place(&self, tables: &LegacyTables, packet: &[u8]) -> Option<Vec<u8>> {
        let mut frame = Frame::parse(packet).ok()?;
        let legacy = tables.view(Side::Legacy);
        let mut item = codec::read_wire(frame.bits, legacy).ok()?;
        if frame.guid == PARENT {
            let (action, mode, x, y, page) = match self.how {
                Show::Hand => (TO_CURSOR, MODE_CURSOR, 0, 0, 0),
                _ => (PUT_IN_CONTAINER, MODE_STORED, self.x, self.y, WIRE_SHARED),
            };
            frame.action = action;
            frame.guid = self.guid;
            item.mode = mode;
            item.place = Place::Stored { body_loc: 0, x: x.into(), y: y.into(), page };
        } else {
            // A page's cells leave bits 4 to 7 of its synthetic ids free for the up to seven fillers.
            frame.guid = self.guid | (frame.guid - PARENT) << 4;
            frame.owner = Some((UNIT_ITEM, self.guid));
        }
        let bits = codec::write_wire(&item, legacy).ok()?;
        Frame { bits: &bits, ..frame }.encode().ok()
    }
}

impl Items {
    /// The item and its fillers as translated 1.14d packets with placeholder ids, the item first; `false` marks a stand-in.
    fn translated(&mut self, record: &Record) -> Vec<(u32, Vec<u8>, bool)> {
        let tables = self.shelf.tables();
        let mut packets = Vec::new();
        if let Some(mut item) = wire_item(tables, &record.item) {
            item.mode = MODE_STORED;
            item.place = Place::Stored { body_loc: 0, x: 0, y: 0, page: WIRE_BAG };
            packets.extend(native_packet(tables, &item, PARENT, None));
        }
        if !packets.is_empty() {
            for (at, filler) in (0..).zip(&record.socketed) {
                let Some(mut item) = wire_item(tables, &filler.item) else { continue };
                item.mode = MODE_SOCKETED;
                item.place = Place::Stored { body_loc: 0, x: at, y: 0, page: 0 };
                packets.extend(native_packet(tables, &item, PARENT + 1 + at, Some(PARENT)));
            }
        }
        let mut made = Vec::new();
        for packet in &packets {
            self.shelf.push(packet, &mut made);
        }
        self.shelf.flush(&mut made);
        self.shelf.reset();
        made.into_iter()
            .filter_map(|output| match output {
                Output::Item { guid, packet, .. } => Some((guid, packet, true)),
                Output::Refused { guid, stand_in, .. } => Some((guid?, stand_in?, false)),
                Output::Foreign => None,
            })
            .collect()
    }

    /// The short 1.14d form of an item whose record has no packet form at all.
    fn bare_stand_in(&self, record: &Record) -> Option<Vec<u8>> {
        let tables = self.tables();
        let code = code_to_legacy(item_code(&record.item).ok()?);
        let row = tables.view(Side::Legacy).item(code)?;
        let place = Place::Stored { body_loc: 0, x: 0, y: 0, page: WIRE_BAG };
        let body = Body::Short { code };
        let item = Item { flags: flag::SHORT, version: 101, mode: MODE_STORED, place, body, pad: 0 };
        let bits = codec::write_wire(&item, tables.view(Side::Legacy)).ok()?;
        let frame = Frame { opcode: ITEM_WORLD, action: PUT_IN_CONTAINER, component: row.component, guid: PARENT, owner: None, bits: &bits };
        frame.encode().ok()
    }
}

impl StashItems for Items {
    fn own(&self) -> Vec<OwnItem> {
        self.own.values().copied().collect()
    }

    fn read(&self, stash: &[u8]) -> Result<StashView, Fault> {
        let broken = || Fault::protocol("a broken shared stash image");
        let (image, excess) = without_excess_gold(stash);
        let (parts, _) = sections_any(&image).map_err(|_| broken())?;
        let mut view = StashView::default();
        let mut pages = view.pages.iter_mut();
        for (at, part) in parts.into_iter().enumerate() {
            let header = D2rStash::decode(part).map_err(|_| broken())?.header;
            match header.kind {
                TAB_KIND_REGULAR => {
                    *pages.next().ok_or_else(broken)? = match excess.get(at).copied().flatten() {
                        Some(gold) => Err(PageClosed { gold: Some(gold) }),
                        None => page(self.tables(), part, header.gold),
                    };
                }
                TAB_KIND_ADVANCED => view.materials = materials(self, part),
                _ => {}
            }
        }
        Ok(view)
    }

    fn show(&mut self, item: &StashItem, guid: u32, how: Show, out: &mut Frames) -> bool {
        if how == Show::Remove {
            let [a, b, c, d] = guid.to_le_bytes();
            return out.push(&[REMOVE_UNIT, UNIT_ITEM, a, b, c, d]).is_ok();
        }
        // Only the version reaches an item's record.
        let version = i64::from(EXTENDED_STASH_VERSION);
        let params = Params { version, mercenary: false, expansion: true, demon: false };
        let realm = Realm(self.tables().view(Side::Native));
        let Ok(record) = Record::read(&mut Reader::new(&item.raw), &params, &realm) else { return false };
        let mut made = self.translated(&record);
        let whole = made.first().is_some_and(|m| m.0 == PARENT && m.2);
        if !whole {
            self.count(ITEM_WORLD, "a stash item shown as a stand-in");
            // A stand-in has no sockets, so nothing may follow it.
            made.truncate(1);
            if made.first().is_none_or(|m| m.0 != PARENT) {
                made = self.bare_stand_in(&record).map(|packet| (PARENT, packet, false)).into_iter().collect();
            }
        }
        let shown = Shown { guid, how, x: item.x, y: item.y };
        let mut parent = false;
        for (placeholder, packet, _) in made {
            let sent = shown.place(self.tables(), &packet).is_some_and(|p| out.push(&p).is_ok());
            if placeholder == PARENT {
                parent = sent;
                if !sent {
                    break;
                }
            }
        }
        parent
    }

    fn stacks(&self, code: [u8; 4]) -> bool {
        let Some(row) = self.tables().view(Side::Legacy).item(code) else { return false };
        let by_type = row.is(item_flag::COMPACT) && (row.types.contains(&TYPE_GEM) || row.types.contains(&TYPE_RUNE));
        let [a, b, c, end] = code;
        by_type || end == b' ' && STACK_CODES.contains(&[a, b, c])
    }
}
