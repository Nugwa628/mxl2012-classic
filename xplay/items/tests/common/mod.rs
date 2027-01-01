// SPDX-License-Identifier: AGPL-3.0-or-later
//! Made-up tables, a generator of valid items, and packets around them.
#![allow(dead_code)]

use std::sync::{Arc, LazyLock};

use xplay_core::maps::{Edition, MapBundle, Table};
use xplay_items::codec::{Body, Compact, Details, EAR_CODE, Ear, Form, Full, Gold, Item, Lists, Place, Stat, flag};
use xplay_items::packet::Frame;
use xplay_items::tables::item_flag as f;
use xplay_items::{ItemRow, LegacyTables, RuneRow, Side, StatRow, TableSizes, codec, maps};

pub const SWORD: [u8; 4] = *b"swd ";
pub const ARMOR: [u8; 4] = *b"arm ";
pub const CHARM: [u8; 4] = *b"chm ";
pub const BODY: [u8; 4] = *b"bdy ";
pub const SCROLL: [u8; 4] = *b"scr ";
pub const BOOK: [u8; 4] = *b"bok ";
pub const COINS: [u8; 4] = *b"gld ";
pub const QUEST: [u8; 4] = *b"qst ";
pub const ARROWS: [u8; 4] = *b"arw ";
pub const RING: [u8; 4] = *b"rin ";
/// A code that is written differently on the two sides; this is the native one.
pub const MARKED: [u8; 4] = *b"^01 ";

/// The runeword types of the made-up tables.
pub const TYPE_SWORD: u16 = 30;
pub const TYPE_WEAPON: u16 = 45;
pub const TYPE_ARMOR: u16 = 50;

/// A rune that can hold a socketed item of its own.
pub const OPEN_RUNE: u8 = 9;

pub fn rune(n: u8) -> [u8; 4] {
    [b'r', b'0' + n / 10, b'0' + n % 10, b' ']
}

/// (save bits, save add, parameter bits, encode) of a legacy stat. The special ones have the widths the format needs,
/// the others any widths.
fn stat_row(id: u16) -> (u8, i32, u8, u8) {
    match id {
        7 => (11, 150, 0, 0),
        89 => (8, 5, 0, 0),
        0..=3 => (12, 100, 0, 0),
        31 => (11, 10, 0, 0),
        72 => (9, 0, 0, 0),
        73 => (8, 0, 0, 0),
        194 => (4, 0, 0, 0),
        326 => (0, 0, 0, 0),
        356 => (2, 0, 0, 0),
        83 => (4, 0, 3, 0),
        97 | 107 => (6, 1, 11, 1),
        98 => (1, 0, 8, 0),
        151 => (7, 1, 11, 0),
        155 => (7, 0, 11, 0),
        126 => (3, 0, 3, 0),
        179 | 180 => (10, 0, 10, 0),
        188 => (3, 0, 16, 0),
        195..=201 | 260 | 266 | 277 | 282 | 283 | 284 | 292 | 371 => (7, 0, 17, 2),
        204 => (16, 0, 16, 3),
        500 => (32, 0, 0, 0),
        // The Warlock's three stats are never saved.
        508..=510 => (0, 0, 0, 0),
        _ => ((id % 12) as u8, i32::from(id % 5) * 7, 0, 0),
    }
}

pub fn stat_rows() -> Vec<StatRow> {
    stat_rows_for(Edition::V005)
}

pub fn stat_rows_for(edition: Edition) -> Vec<StatRow> {
    let count = match edition {
        Edition::V005 => 508,
        Edition::Warlock => 511,
    };
    (0..count)
        .map(|id| {
            let (save_bits, save_add, save_param_bits, encode) = stat_row(id);
            StatRow { id, save_bits, save_add, save_param_bits, val_shift: 0, encode }
        })
        .collect()
}

pub fn item_rows() -> Vec<ItemRow> {
    let mut rows = vec![
        (SWORD, f::WEAPON | f::HAS_INVENTORY, vec![TYPE_SWORD, TYPE_WEAPON]),
        (*b"axe ", f::WEAPON | f::HAS_INVENTORY, vec![31, TYPE_WEAPON]),
        (ARMOR, f::ARMOR | f::HAS_INVENTORY, vec![3, TYPE_ARMOR]),
        (*b"jav ", f::WEAPON | f::STACKABLE, vec![44, TYPE_WEAPON]),
        (CHARM, f::CHARM | f::PICTURES, vec![13]),
        (BODY, f::BODY_PART, vec![7]),
        (EAR_CODE, f::BODY_PART | f::PLAYER_BODY_PART, vec![8]),
        (SCROLL, f::SCROLL, vec![22]),
        (BOOK, f::BOOK | f::STACKABLE, vec![18]),
        (COINS, f::GOLD | f::COMPACT, vec![4]),
        (QUEST, f::QUEST_DIFFICULTY | f::COMPACT, vec![39]),
        (ARROWS, f::STACKABLE, vec![5]),
        (RING, f::PICTURES, vec![10]),
    ];
    rows.extend(maps::codes().map(|(legacy, _)| (legacy, f::COMPACT, vec![9])));
    rows.extend((1..=12).map(|n| (rune(n), if n == OPEN_RUNE { f::HAS_INVENTORY } else { f::COMPACT }, vec![74])));
    let row = |(at, (code, flags, types)): (usize, (_, _, _))| ItemRow { class_id: at as u16, code, component: 5, flags, types, size: size(code) };
    rows.into_iter().enumerate().map(row).collect()
}

fn size(code: [u8; 4]) -> (u8, u8) {
    match code {
        SWORD => (1, 3),
        ARMOR => (2, 3),
        _ => (1, 1),
    }
}

/// The rows as `xp_set_tables` brings them.
pub fn pack_stat(row: &StatRow) -> Vec<u8> {
    let head = [21, 22, (row.id & 1) as u8, row.encode, row.save_bits, row.save_param_bits, row.val_shift, 0];
    head.into_iter().chain(row.save_add.to_le_bytes()).collect()
}

pub fn pack_item(row: &ItemRow) -> Vec<u8> {
    let mut types = [0; 32];
    row.types.iter().for_each(|&t| types[usize::from(t / 8)] |= 1 << (t % 8));
    let [low, high] = row.flags.to_le_bytes();
    row.code.into_iter().chain([low, high, row.component, row.size.0 | row.size.1 << 4]).chain(types).collect()
}

pub fn pack_rune(row: &RuneRow) -> Vec<u8> {
    let ids = [row.string_id, row.complete.into()].into_iter().chain(row.itypes).chain(row.etypes).chain([0]);
    ids.flat_map(u16::to_le_bytes).chain(row.runes.iter().flat_map(|r| r.unwrap_or_default())).collect()
}

/// (string, included, excluded, runes, complete)
pub type Recipe = (u16, &'static [u16], &'static [u16], &'static [u8], bool);

pub const RECIPES: [Recipe; 10] = [
    (100, &[TYPE_WEAPON], &[], &[1, 2], false),
    (101, &[TYPE_WEAPON], &[TYPE_SWORD], &[1, 2], true),
    (102, &[TYPE_SWORD], &[], &[1, 2], true),
    (103, &[TYPE_WEAPON], &[], &[1, 2], true),
    (104, &[TYPE_ARMOR], &[], &[1, 2], true),
    (105, &[TYPE_WEAPON], &[], &[2, 1], true),
    (106, &[TYPE_ARMOR, TYPE_WEAPON], &[], &[1, 2, 3, 4, 5, 6], true),
    (0, &[TYPE_WEAPON], &[], &[7], true),
    (108, &[TYPE_WEAPON], &[], &[8], true),
    (109, &[TYPE_WEAPON], &[], &[1, OPEN_RUNE], true),
];

fn fill<const N: usize>(ids: &[u16]) -> [u16; N] {
    std::array::from_fn(|at| ids.get(at).copied().unwrap_or(0))
}

pub fn rune_rows() -> Vec<RuneRow> {
    let row = |(row, (string_id, itypes, etypes, runes, complete)): (usize, Recipe)| RuneRow {
        row: row as u16,
        string_id,
        itypes: fill(itypes),
        etypes: fill(etypes),
        runes: std::array::from_fn(|at| runes.get(at).map(|r| rune(*r))),
        complete,
    };
    RECIPES.into_iter().enumerate().map(row).collect()
}

pub fn bundle() -> Arc<MapBundle> {
    static MAPS: LazyLock<Arc<MapBundle>> = LazyLock::new(|| Arc::new(MapBundle::median().unwrap()));
    Arc::clone(&MAPS)
}

/// (legacy, native) rows that are the same thing, by legacy row.
pub fn pairs(table: Table) -> impl Iterator<Item = (u32, u32)> {
    let maps = bundle();
    (0..maps.classic_rows(table) as u32).filter_map(move |legacy| Some((legacy, maps.to_native(table, legacy)?.into())))
}

pub fn native_id(table: Table, legacy: u32) -> Option<u32> {
    maps::exact(&bundle(), table, Side::Native, legacy)
}

pub fn legacy_id(table: Table, native: u32) -> Option<u32> {
    maps::exact(&bundle(), table, Side::Legacy, native)
}

pub const SIZES: TableSizes = TableSizes { set_items: 300, unique_items: 2000, books: 3 };

pub fn tables() -> LegacyTables {
    shared().clone()
}

pub fn shared() -> &'static LegacyTables {
    static TABLES: LazyLock<LegacyTables> =
        LazyLock::new(|| LegacyTables::from_rows(bundle(), &stat_rows(), &item_rows(), &rune_rows(), SIZES).unwrap());
    &TABLES
}

/// Choices from a string of bytes; 0 when they run out, so that a shorter string is a simpler item.
pub struct Choices<'a>(pub &'a [u8]);

impl Choices<'_> {
    fn byte(&mut self) -> u32 {
        let Some((first, rest)) = self.0.split_first() else { return 0 };
        self.0 = rest;
        (*first).into()
    }

    pub fn word(&mut self) -> u32 {
        (0..4).fold(0, |n, _| n << 8 | self.byte())
    }

    pub fn bits(&mut self, n: u32) -> u32 {
        if n == 0 { 0 } else { self.word() >> (32 - n) }
    }

    pub fn yes(&mut self) -> bool {
        self.byte() % 2 == 1
    }

    pub fn below(&mut self, n: usize) -> usize {
        self.word() as usize % n
    }

    fn maybe(&mut self, bits: u32) -> Option<u32> {
        self.yes().then(|| self.bits(bits))
    }
}

fn param(c: &mut Choices, legacy: u32, bits: u32, side: Side) -> u32 {
    // Any row of the table that the field can hold on both sides.
    let row = |c: &mut Choices, table: Table, most: u32| {
        let rows: Vec<_> = pairs(table).filter(|p| p.0 < most && p.1 < most).collect();
        let (legacy, native) = rows[c.below(rows.len())];
        if side == Side::Legacy { legacy } else { native }
    };
    match (stat_row(legacy as u16).3, legacy) {
        (1, _) | (_, 151) => row(c, Table::Skills, 1 << bits),
        (2 | 3, _) => row(c, Table::Skills, 1024) << 6 | c.bits(6),
        (_, 98) => row(c, Table::States, 1 << bits),
        (_, 155) => row(c, Table::MonStats, 1 << bits),
        (_, 83) => c.below(7) as u32,
        (_, 188) => (c.below(7) as u32) << 3 | c.below(3) as u32,
        _ => c.bits(bits),
    }
}

/// A stat both sides have, with a value both can hold.
pub fn stat(c: &mut Choices, side: Side, t: &LegacyTables, legacy: u32) -> Stat {
    let (bits, add, param_bits, _) = stat_row(legacy as u16);
    let id = if side == Side::Legacy { legacy } else { native_id(Table::ItemStatCost, legacy).unwrap() };
    if legacy == 326 {
        return Stat { id, ..Stat::default() };
    }
    let param = if param_bits > 0 { param(c, legacy, param_bits.into(), side) } else { 0 };
    let other = maps::save_adds().iter().find(|a| u32::from(a.0) == legacy);
    let raw = match other {
        Some(&(_, low, high)) => {
            let shift = (high - low) as u32;
            let small = c.below((1 << bits) - shift as usize) as u32;
            assert_eq!(add, low);
            if side == Side::Legacy { small } else { small + shift }
        }
        None => c.bits(bits.into()),
    };
    let followers = match legacy {
        17 | 48 | 50 | 52 => 1,
        54 | 57 => 2,
        _ => 0,
    };
    let follow =
        std::array::from_fn(
            |at| {
                if at < followers { c.bits(t.view(side).stat(id + 1 + at as u32).unwrap().save_bits) } else { 0 }
            },
        );
    Stat { id, param, raw, follow }
}

/// Ids that are stored behind a leader and never on their own.
fn is_follower(id: u32) -> bool {
    matches!(id, 18 | 49 | 51 | 53 | 55 | 56 | 58 | 59)
}

fn list(c: &mut Choices, side: Side, t: &LegacyTables) -> Vec<Stat> {
    let mut list: Vec<Stat> = Vec::new();
    for _ in 0..c.below(6) {
        let legacy = c.below(508) as u32;
        if !is_follower(legacy) && !(legacy == 0 && list.last().is_some_and(|s| s.id == 0)) {
            list.push(stat(c, side, t, legacy));
        }
    }
    list
}

fn name(c: &mut Choices) -> Vec<u8> {
    (0..c.below(16)).map(|_| 1 + c.below(127) as u8).collect()
}

fn ear(c: &mut Choices) -> Ear {
    Ear { class: c.below(7) as u32, level: c.bits(7), name: name(c) }
}

fn gold(c: &mut Choices) -> Gold {
    let wide = c.yes();
    Gold { wide, amount: c.bits(if wide { 32 } else { 12 }) }
}

fn realm(c: &mut Choices) -> Option<[u32; 3]> {
    c.yes().then(|| std::array::from_fn(|_| c.word()))
}

/// A valid item that both sides can hold. `n_socketed` is left at 0 unless the item is made for a socket tree.
pub fn item(c: &mut Choices, side: Side, form: Form, t: &LegacyTables) -> Item {
    let rows = item_rows();
    let row = &rows[c.below(rows.len())];
    let code = if side == Side::Legacy { row.code } else { maps::code_to_native(row.code) };
    let save = form == Form::Save;
    let mut flags = c.word();
    let compact = row.is(f::COMPACT);
    let ear_form = code == EAR_CODE;
    for (bit, on) in [(flag::COMPACT, compact || ear_form), (flag::EAR, ear_form)] {
        flags = if on { flags | bit } else { flags & !bit };
    }
    if save {
        flags &= !flag::SHORT;
        flags |= flag::IDENTIFIED;
    }
    let short = flags & flag::SHORT != 0 && flags & flag::COMPACT == 0;
    if short || flags & flag::COMPACT != 0 || !row.is(f::HAS_INVENTORY) {
        flags &= !(flag::RUNEWORD | flag::SOCKETED);
    }
    let mode = c.bits(3);
    let place = match mode {
        3 | 5 => Place::Ground { x: c.bits(16), y: c.bits(16) },
        _ => Place::Stored { body_loc: c.bits(4), x: c.bits(4), y: c.bits(4), page: c.bits(3) },
    };
    let body = if ear_form || compact {
        Body::Compact(Compact {
            code,
            ear: ear_form.then(|| ear(c)),
            gold: row.is(f::GOLD).then(|| gold(c)),
            quest_difficulty: row.is(f::QUEST_DIFFICULTY).then(|| c.bits(2)),
            realm: if save { realm(c) } else { None },
        })
    } else if short {
        Body::Short { code }
    } else {
        Body::Full(Box::new(full(c, side, form, t, row, code, flags)))
    };
    Item { flags, version: if c.yes() { 101 } else { 2 }, mode, place, body, pad: 0 }
}

fn full(c: &mut Choices, side: Side, form: Form, t: &LegacyTables, row: &ItemRow, code: [u8; 4], flags: u32) -> Full {
    let save = form == Form::Save;
    let has = |bit| flags & bit != 0;
    let known = save || has(flag::IDENTIFIED);
    let quality = 1 + c.below(9) as u32;
    let (armor, weapon) = (row.is(f::ARMOR), row.is(f::WEAPON));
    let rare = matches!(quality, 6 | 8);
    let monsters: Vec<_> = pairs(Table::MonStats).filter(|p| p.0 < 1024 && p.1 < 1024).collect();
    let details = Details {
        grade: matches!(quality, 1 | 3).then(|| c.bits(3)),
        charm: (quality == 2 && known && row.is(f::CHARM)).then(|| (c.yes(), c.bits(11))),
        monster: (quality == 2 && row.is(f::BODY_PART)).then(|| {
            let pair = monsters[c.below(monsters.len())];
            if side == Side::Legacy { pair.0 } else { pair.1 }
        }),
        book: (quality == 2 && row.is(f::SCROLL | f::BOOK)).then(|| c.bits(5)),
        magic: (quality == 4 && known).then(|| (c.bits(11), c.bits(11))),
        row: (matches!(quality, 5 | 7) && known)
            .then(|| c.below(if quality == 5 { SIZES.set_items } else { SIZES.unique_items } as usize) as u32),
        names: ((rare || quality == 9) && known).then(|| (c.bits(8), c.bits(8))),
        affixes: rare.then(|| std::array::from_fn(|_| c.maybe(11))),
    };
    let max_durability = (armor || weapon).then(|| c.bits(8));
    let lists = known.then(|| Lists {
        own: list(c, side, t),
        set: std::array::from_fn(|_| (quality == 5 && c.yes()).then(|| list(c, side, t))),
        runeword: has(flag::RUNEWORD).then(|| list(c, side, t)),
    });
    Full {
        code,
        n_socketed: 0,
        seed: save.then(|| c.word()),
        level: c.bits(7),
        quality,
        picture: c.maybe(3),
        auto_affix: c.maybe(11),
        details,
        runeword: has(flag::RUNEWORD).then(|| c.bits(16)),
        ear: has(flag::EAR).then(|| ear(c)),
        name: (has(flag::NAMED) && !has(flag::EAR)).then(|| name(c)),
        realm: if save { realm(c) } else { None },
        armor_class: armor.then(|| c.bits(11)),
        max_durability,
        durability: max_durability.filter(|d| *d != 0).map(|_| c.bits(9)),
        gold: None,
        quantity: row.is(f::STACKABLE).then(|| c.bits(9)),
        sockets: has(flag::SOCKETED).then(|| c.below(7) as u32),
        hidden_sockets: None,
        lists,
    }
}

/// An identified plain item in the inventory.
pub fn plain(code: [u8; 4]) -> Item {
    let rows = item_rows();
    let row = rows.iter().find(|r| r.code == maps::code_to_legacy(code)).unwrap();
    let place = Place::Stored { body_loc: 0, x: 3, y: 2, page: 1 };
    if row.is(f::COMPACT) {
        let flags = flag::IDENTIFIED | flag::COMPACT;
        return Item { flags, version: 101, mode: 0, place, body: Body::Compact(Compact { code, ..Compact::default() }), pad: 0 };
    }
    let full = Full {
        code,
        level: 40,
        quality: 2,
        armor_class: row.is(f::ARMOR).then_some(20),
        max_durability: row.is(f::ARMOR | f::WEAPON).then_some(30),
        durability: row.is(f::ARMOR | f::WEAPON).then_some(25),
        quantity: row.is(f::STACKABLE).then_some(9),
        lists: Some(Lists::default()),
        ..Full::default()
    };
    Item { flags: flag::IDENTIFIED, version: 101, mode: 0, place, body: Body::Full(Box::new(full)), pad: 0 }
}

pub fn full_mut(item: &mut Item) -> &mut Full {
    match &mut item.body {
        Body::Full(f) => f,
        _ => panic!("not a full record"),
    }
}

/// A plain item with these stats.
pub fn with_stats(code: [u8; 4], stats: &[Stat]) -> Item {
    let mut item = plain(code);
    full_mut(&mut item).lists.as_mut().unwrap().own = stats.to_vec();
    item
}

/// A runeword base as the realm sends it, with a text number that means nothing.
pub fn runeword(code: [u8; 4], runes: u32) -> Item {
    let mut item = plain(code);
    item.flags |= flag::RUNEWORD | flag::SOCKETED;
    let f = full_mut(&mut item);
    f.n_socketed = runes;
    f.sockets = Some(runes);
    f.runeword = Some(0xFFFF);
    f.lists.as_mut().unwrap().runeword = Some(vec![Stat { id: 39, raw: 1, ..Stat::default() }]);
    item
}

/// A native 0x9C packet that puts an item into a container.
pub fn world(guid: u32, item: &Item, t: &LegacyTables) -> Vec<u8> {
    let bits = codec::write_wire(item, t.view(Side::Native)).unwrap();
    Frame { opcode: 0x9C, action: 4, component: 5, guid, owner: None, bits: &bits }.encode().unwrap()
}

/// A native 0x9D packet with an item in a socket of `parent`.
pub fn child(guid: u32, parent: u32, item: &Item, t: &LegacyTables) -> Vec<u8> {
    let bits = codec::write_wire(item, t.view(Side::Native)).unwrap();
    Frame { opcode: 0x9D, action: 0x13, component: 5, guid, owner: Some((4, parent)), bits: &bits }.encode().unwrap()
}

/// A generated item with its socketed items in the save form. A legacy runeword's text number that the runes do not
/// explain would not come back, so these have none.
pub fn saved_tree(c: &mut Choices, side: Side, t: &LegacyTables) -> (Vec<u8>, usize) {
    let mut n = 0;
    let mut out = Vec::new();
    let mut at = 0;
    while at <= n {
        let mut one = item(c, side, Form::Save, t);
        if one.full().is_some() {
            one.flags &= !flag::RUNEWORD;
            if at == 0 {
                n = c.below(7);
            }
            let f = full_mut(&mut one);
            f.runeword = None;
            f.lists.as_mut().unwrap().runeword = None;
            f.n_socketed = if at == 0 { n as u32 } else { 0 };
        }
        out.extend(codec::write_save(&one, t.view(side)).unwrap());
        at += 1;
    }
    (out, n + 1)
}

/// Up to three wrong bits.
pub fn damage(c: &mut Choices, bytes: &mut [u8]) {
    for _ in 0..c.below(4) {
        if !bytes.is_empty() {
            let at = c.below(bytes.len());
            bytes[at] ^= 1 << c.below(8);
        }
    }
}
