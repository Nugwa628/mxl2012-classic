// SPDX-License-Identifier: AGPL-3.0-or-later
//! One item record, bit for bit, in the packet form and the save form of either side.
//!
//! [`Item`] holds the raw stored values. One description of the format ([`walk`]) serves reading and writing, so a
//! record that was read is written back to the same bits, padding included.
//!
//! What the sender does beyond the plain format, and how it is kept:
//! - An unidentified item in a packet hides its SOCKETED flag but still stores the socket count behind the last
//!   field: [`Full::hidden_sockets`]. A count of 0 that falls into the last byte can't be told from padding and
//!   stays in [`Item::pad`].
//! - A quality of 0 or above 9 is stored with the fields of a normal item and empty stat lists.
//! - A shop packet of an unidentified magic or better item ends after the code: [`Body::Short`].

use d2_bits::{Reader, Writer};

use crate::error::Error;
use crate::tables::{ItemRow, Side, View, followers, item_flag};

pub mod flag {
    /// 1.14d makes the item anew from this packet instead of moving the one it has.
    pub const RELOAD: u32 = 0x1;
    pub const BOUGHT: u32 = 0x2;
    pub const IDENTIFIED: u32 = 0x10;
    pub const REMOVED: u32 = 0x20;
    pub const SOCKETED: u32 = 0x800;
    pub const EAR: u32 = 0x1_0000;
    pub const COMPACT: u32 = 0x20_0000;
    pub const NAMED: u32 = 0x100_0000;
    /// The record ends after the item code.
    pub const SHORT: u32 = 0x200_0000;
    pub const RUNEWORD: u32 = 0x400_0000;
}

pub mod quality {
    pub const LOW: u32 = 1;
    pub const NORMAL: u32 = 2;
    pub const SUPERIOR: u32 = 3;
    pub const MAGIC: u32 = 4;
    pub const SET: u32 = 5;
    pub const RARE: u32 = 6;
    pub const UNIQUE: u32 = 7;
    pub const CRAFTED: u32 = 8;
    pub const TEMPERED: u32 = 9;
}

/// The code an ear has; its record holds none.
pub const EAR_CODE: [u8; 4] = *b"ear ";
/// The longest name the 1.14d loader has room for, without the final 0.
pub const LONGEST_NAME: usize = 15;
/// More stats than either table has rows, so that a list always ends.
const MOST_STATS: usize = 1024;

const ARMOR_CLASS: u32 = 31;
const DURABILITY: u32 = 72;
const MAX_DURABILITY: u32 = 73;
const SOCKETS: u32 = 194;
const QUEST_DIFFICULTY: u32 = 356;
/// Written as an id without a value.
const POISON_COUNT: u32 = 326;

/// Whether a record is the packet form or the save form.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Form {
    Wire,
    Save,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Item {
    pub flags: u32,
    /// The item version (10 bits): 101 of the expansion, 2 of the classic game, on both sides.
    pub version: u32,
    pub mode: u32,
    pub place: Place,
    pub body: Body,
    /// The unread bits of the last byte.
    pub pad: u8,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Place {
    Ground {
        x: u32,
        y: u32,
    },
    /// `page` is the store page plus one, 0 for none.
    Stored {
        body_loc: u32,
        x: u32,
        y: u32,
        page: u32,
    },
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Body {
    Short { code: [u8; 4] },
    Compact(Compact),
    Full(Box<Full>),
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Compact {
    /// [`EAR_CODE`] for an ear, whose record holds no code.
    pub code: [u8; 4],
    pub ear: Option<Ear>,
    pub gold: Option<Gold>,
    pub quest_difficulty: Option<u32>,
    pub realm: Option<[u32; 3]>,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Full {
    pub code: [u8; 4],
    /// How many socketed records follow.
    pub n_socketed: u32,
    pub seed: Option<u32>,
    pub level: u32,
    pub quality: u32,
    pub picture: Option<u32>,
    pub auto_affix: Option<u32>,
    pub details: Details,
    pub runeword: Option<u32>,
    pub ear: Option<Ear>,
    pub name: Option<Vec<u8>>,
    pub realm: Option<[u32; 3]>,
    pub armor_class: Option<u32>,
    pub max_durability: Option<u32>,
    pub durability: Option<u32>,
    pub gold: Option<Gold>,
    pub quantity: Option<u32>,
    pub sockets: Option<u32>,
    pub hidden_sockets: Option<u32>,
    pub lists: Option<Lists>,
}

/// What the quality adds. `None` where an unidentified item keeps it back.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Details {
    /// Low and superior quality: the row (3 bits).
    pub grade: Option<u32>,
    /// A normal charm: whether the affix is a prefix, and its number.
    pub charm: Option<(bool, u32)>,
    /// A monster's body part: the monster (10 bits).
    pub monster: Option<u32>,
    /// A scroll or book: its row (5 bits).
    pub book: Option<u32>,
    /// Magic: prefix and suffix.
    pub magic: Option<(u32, u32)>,
    /// Set and unique: the row; a unique item can have none (4095).
    pub row: Option<u32>,
    /// Rare, crafted and tempered: the two name parts.
    pub names: Option<(u32, u32)>,
    /// Rare and crafted: prefix, suffix, prefix, suffix, prefix, suffix.
    pub affixes: Option<[Option<u32>; 6]>,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Ear {
    pub class: u32,
    pub level: u32,
    pub name: Vec<u8>,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Gold {
    /// 32 bits instead of 12.
    pub wide: bool,
    pub amount: u32,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Lists {
    pub own: Vec<Stat>,
    /// The partial set lists; the stored mask is which of them are there.
    pub set: [Option<Vec<Stat>>; 5],
    pub runeword: Option<Vec<Stat>>,
}

impl Lists {
    pub fn iter_mut(&mut self) -> impl Iterator<Item = &mut Vec<Stat>> {
        std::iter::once(&mut self.own).chain(self.set.iter_mut().flatten()).chain(self.runeword.as_mut())
    }

    pub fn iter(&self) -> impl Iterator<Item = &Vec<Stat>> {
        std::iter::once(&self.own).chain(self.set.iter().flatten()).chain(self.runeword.as_ref())
    }
}

/// One stat as stored: the value plus Save Add, and the values of the stats that follow a damage leader without ids.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Stat {
    pub id: u32,
    /// 0 when the stat stores none.
    pub param: u32,
    pub raw: u32,
    pub follow: [u32; 2],
}

impl Item {
    pub fn code(&self) -> [u8; 4] {
        match &self.body {
            Body::Short { code } => *code,
            Body::Compact(c) => c.code,
            Body::Full(f) => f.code,
        }
    }

    pub fn full(&self) -> Option<&Full> {
        match &self.body {
            Body::Full(f) => Some(f),
            _ => None,
        }
    }

    /// How many socketed records follow this one.
    pub fn n_socketed(&self) -> u32 {
        self.full().map_or(0, |f| f.n_socketed)
    }

    fn blank(flags: u32, mode: u32, form: Form) -> Self {
        let place = match mode {
            3 | 5 => Place::Ground { x: 0, y: 0 },
            _ => Place::Stored { body_loc: 0, x: 0, y: 0, page: 0 },
        };
        let body = if flags & flag::COMPACT != 0 {
            Body::Compact(Compact::default())
        } else if flags & flag::SHORT != 0 && form == Form::Wire {
            Body::Short { code: [0; 4] }
        } else {
            Body::Full(Box::default())
        };
        Self { flags, version: 0, mode, place, body, pad: 0 }
    }
}

/// Reads or writes one field; the format is written once for both.
trait Bits {
    const READS: bool;
    fn bits(&mut self, v: &mut u32, n: u32, field: &'static str) -> Result<(), Error>;

    fn code(&mut self, v: &mut [u8; 4]) -> Result<(), Error> {
        let mut n = u32::from_le_bytes(*v);
        self.bits(&mut n, 32, "code")?;
        *v = n.to_le_bytes();
        Ok(())
    }

    fn flag(&mut self, v: &mut bool) -> Result<(), Error> {
        let mut n = u32::from(*v);
        self.bits(&mut n, 1, "flag")?;
        *v = n != 0;
        Ok(())
    }

    /// The value of a field that is stored if and only if `there`.
    fn when<'v, T: Default>(
        &mut self,
        there: bool,
        v: &'v mut Option<T>,
        field: &'static str,
    ) -> Result<Option<&'v mut T>, Error> {
        if Self::READS {
            *v = there.then(T::default);
        } else if v.is_some() != there {
            return Err(Error::Field(field));
        }
        Ok(v.as_mut())
    }

    fn field(&mut self, there: bool, v: &mut Option<u32>, n: u32, field: &'static str) -> Result<(), Error> {
        match self.when(there, v, field)? {
            Some(v) => self.bits(v, n, field),
            None => Ok(()),
        }
    }

    /// A field behind a bit that says whether it is there.
    fn marked<'v, T: Default>(&mut self, v: &'v mut Option<T>, field: &'static str) -> Result<Option<&'v mut T>, Error> {
        let mut there = v.is_some();
        self.flag(&mut there)?;
        self.when(there, v, field)
    }

    fn pair(&mut self, there: bool, v: &mut Option<(u32, u32)>, n: u32, field: &'static str) -> Result<(), Error> {
        if let Some((a, b)) = self.when(there, v, field)? {
            self.bits(a, n, field)?;
            self.bits(b, n, field)?;
        }
        Ok(())
    }

    /// 7-bit characters up to a 0.
    fn name(&mut self, name: &mut Vec<u8>) -> Result<(), Error> {
        if !Self::READS && (name.len() > LONGEST_NAME || name.contains(&0)) {
            return Err(Error::NameTooLong);
        }
        for at in 0..=LONGEST_NAME {
            let mut c = name.get(at).copied().map_or(0, u32::from);
            self.bits(&mut c, 7, "name")?;
            if c == 0 {
                return Ok(());
            }
            if Self::READS {
                name.push(c as u8);
            }
        }
        Err(Error::NameTooLong)
    }

    fn ear(&mut self, ear: &mut Ear) -> Result<(), Error> {
        self.bits(&mut ear.class, 3, "ear class")?;
        self.bits(&mut ear.level, 7, "ear level")?;
        self.name(&mut ear.name)
    }

    fn gold(&mut self, gold: &mut Gold) -> Result<(), Error> {
        self.flag(&mut gold.wide)?;
        self.bits(&mut gold.amount, if gold.wide { 32 } else { 12 }, "gold")
    }

    fn realm(&mut self, realm: &mut Option<[u32; 3]>) -> Result<(), Error> {
        if let Some(words) = self.marked(realm, "realm data")? {
            for word in words {
                self.bits(word, 32, "realm data")?;
            }
        }
        Ok(())
    }
}

struct In<'a>(Reader<'a>);
struct Out(Writer);

impl Bits for In<'_> {
    const READS: bool = true;
    fn bits(&mut self, v: &mut u32, n: u32, _: &'static str) -> Result<(), Error> {
        let at = self.0.bit_pos();
        *v = self.0.bits(n).map_err(|_| Error::Truncated { bit: at })? as u32;
        Ok(())
    }
}

impl Bits for Out {
    const READS: bool = false;
    fn bits(&mut self, v: &mut u32, n: u32, field: &'static str) -> Result<(), Error> {
        self.0.bits_checked(u64::from(*v), n, field).map_err(|_| Error::Field(field))
    }
}

fn width(view: View, stat: u32) -> Result<u32, Error> {
    view.stat(stat).map(|s| s.save_bits).ok_or(Error::UnknownStat(stat))
}

/// Version, mode and place, which follow the flags in every form.
fn head<B: Bits>(b: &mut B, item: &mut Item) -> Result<(), Error> {
    match &mut item.place {
        Place::Ground { x, y } => {
            b.bits(x, 16, "x")?;
            b.bits(y, 16, "y")
        }
        Place::Stored { body_loc, x, y, page } => {
            b.bits(body_loc, 4, "body location")?;
            b.bits(x, 4, "x")?;
            b.bits(y, 4, "y")?;
            b.bits(page, 3, "page")
        }
    }
}

/// The record from the place on.
fn walk<B: Bits>(b: &mut B, item: &mut Item, form: Form, view: View) -> Result<(), Error> {
    head(b, item)?;
    let flags = item.flags;
    match &mut item.body {
        Body::Short { code } => {
            b.code(code)?;
            row(view, *code).map(|_| ())
        }
        Body::Compact(c) => {
            if let Some(ear) = b.when(flags & flag::EAR != 0, &mut c.ear, "ear")? {
                b.ear(ear)?;
                c.code = EAR_CODE;
            } else {
                b.code(&mut c.code)?;
            }
            let row = row(view, c.code)?;
            if let Some(gold) = b.when(c.ear.is_none() && row.is(item_flag::GOLD), &mut c.gold, "gold")? {
                b.gold(gold)?;
            }
            if let Some(v) = b.when(row.is(item_flag::QUEST_DIFFICULTY), &mut c.quest_difficulty, "quest difficulty")? {
                b.bits(v, width(view, QUEST_DIFFICULTY)?, "quest difficulty")?;
            }
            if form == Form::Save { b.realm(&mut c.realm) } else { Ok(()) }
        }
        Body::Full(f) => full(b, f, flags, form, view),
    }
}

fn row(view: View<'_>, code: [u8; 4]) -> Result<&ItemRow, Error> {
    view.item(code).ok_or(Error::UnknownCode(code))
}

fn full<B: Bits>(b: &mut B, f: &mut Full, flags: u32, form: Form, view: View) -> Result<(), Error> {
    let save = form == Form::Save;
    let known = save || flags & flag::IDENTIFIED != 0;
    b.code(&mut f.code)?;
    let row = row(view, f.code)?;
    b.bits(&mut f.n_socketed, 3, "socketed items")?;
    b.field(save, &mut f.seed, 32, "seed")?;
    b.bits(&mut f.level, 7, "level")?;
    b.bits(&mut f.quality, 4, "quality")?;
    if let Some(v) = b.marked(&mut f.picture, "picture")? {
        b.bits(v, 3, "picture")?;
    }
    if let Some(v) = b.marked(&mut f.auto_affix, "auto affix")? {
        b.bits(v, 11, "auto affix")?;
    }
    details(b, &mut f.details, f.quality, known, row)?;
    b.field(flags & flag::RUNEWORD != 0, &mut f.runeword, 16, "runeword")?;
    let ear = flags & flag::EAR != 0;
    if let Some(ear) = b.when(ear, &mut f.ear, "ear")? {
        b.ear(ear)?;
    }
    if let Some(name) = b.when(!ear && flags & flag::NAMED != 0, &mut f.name, "name")? {
        b.name(name)?;
    }
    if save {
        b.realm(&mut f.realm)?;
    }
    let armor = row.is(item_flag::ARMOR);
    let wears = armor || row.is(item_flag::WEAPON);
    if armor {
        b.field(true, &mut f.armor_class, width(view, ARMOR_CLASS)?, "armor class")?;
    }
    if wears {
        b.field(true, &mut f.max_durability, width(view, MAX_DURABILITY)?, "maximum durability")?;
        let none = view.stat(MAX_DURABILITY).map(|s| i64::from(s.save_add));
        let there = f.max_durability.map(i64::from) != none;
        b.field(there, &mut f.durability, width(view, DURABILITY)?, "durability")?;
    }
    if let Some(gold) = b.when(!wears && row.is(item_flag::GOLD), &mut f.gold, "gold")? {
        b.gold(gold)?;
    }
    b.field(row.is(item_flag::STACKABLE), &mut f.quantity, 9, "quantity")?;
    if let Some(v) = b.when(flags & flag::SOCKETED != 0, &mut f.sockets, "sockets")? {
        b.bits(v, width(view, SOCKETS)?, "sockets")?;
    }
    let Some(lists) = b.when(known, &mut f.lists, "stat lists")? else { return Ok(()) };
    let mut mask = lists.set.iter().rev().fold(0, |mask, list| mask << 1 | u32::from(list.is_some()));
    if f.quality == quality::SET {
        b.bits(&mut mask, 5, "set lists")?;
    } else if mask != 0 {
        return Err(Error::Field("set lists"));
    }
    stat_list(b, &mut lists.own, view)?;
    for (k, list) in lists.set.iter_mut().enumerate() {
        if let Some(list) = b.when(mask >> k & 1 != 0, list, "set list")? {
            stat_list(b, list, view)?;
        }
    }
    if let Some(list) = b.when(flags & flag::RUNEWORD != 0, &mut lists.runeword, "runeword list")? {
        stat_list(b, list, view)?;
    }
    Ok(())
}

fn details<B: Bits>(b: &mut B, d: &mut Details, quality: u32, known: bool, row: &ItemRow) -> Result<(), Error> {
    use crate::codec::quality as q;
    let graded = matches!(quality, q::LOW | q::SUPERIOR);
    let rare = matches!(quality, q::RARE | q::CRAFTED);
    let plain = quality == q::NORMAL || !(q::LOW..=q::TEMPERED).contains(&quality);
    b.field(graded, &mut d.grade, 3, "grade")?;
    if let Some((prefix, id)) = b.when(plain && known && row.is(item_flag::CHARM), &mut d.charm, "charm affix")? {
        b.flag(prefix)?;
        b.bits(id, 11, "charm affix")?;
    }
    let part = row.is(item_flag::BODY_PART) && !row.is(item_flag::PLAYER_BODY_PART);
    b.field(plain && part, &mut d.monster, 10, "monster")?;
    b.field(plain && row.is(item_flag::SCROLL | item_flag::BOOK), &mut d.book, 5, "book")?;
    b.pair(known && quality == q::MAGIC, &mut d.magic, 11, "magic affixes")?;
    b.field(known && matches!(quality, q::SET | q::UNIQUE), &mut d.row, 12, "set or unique row")?;
    b.pair(known && (rare || quality == q::TEMPERED), &mut d.names, 8, "rare names")?;
    if let Some(affixes) = b.when(rare, &mut d.affixes, "rare affixes")? {
        for affix in affixes {
            if let Some(v) = b.marked(affix, "rare affix")? {
                b.bits(v, 11, "rare affix")?;
            }
        }
    }
    Ok(())
}

fn stat_list<B: Bits>(b: &mut B, list: &mut Vec<Stat>, view: View) -> Result<(), Error> {
    let profile = view.side().profile();
    let end = u32::from(profile.stat_id_terminator());
    for at in 0..=MOST_STATS {
        let mut id = list.get(at).map_or(end, |s| s.id);
        if !B::READS && at < list.len() && id == end {
            return Err(Error::Field("stat id"));
        }
        b.bits(&mut id, profile.stat_id_bits().into(), "stat id")?;
        if id == end {
            return Ok(());
        }
        let layout = view.stat(id).ok_or(Error::UnknownStat(id))?;
        if B::READS {
            list.push(Stat { id, ..Stat::default() });
        }
        let Some(stat) = list.get_mut(at) else { return Err(Error::TooManyStats) };
        if id == POISON_COUNT {
            continue;
        }
        b.bits(&mut stat.param, layout.save_param_bits, "stat parameter")?;
        b.bits(&mut stat.raw, layout.save_bits, "stat value")?;
        for (value, follower) in stat.follow.iter_mut().zip(id + 1..=id + followers(id)) {
            b.bits(value, width(view, follower)?, "stat value")?;
        }
    }
    Err(Error::TooManyStats)
}

fn read_start(b: &mut In, form: Form) -> Result<Item, Error> {
    let (mut flags, mut version, mut mode) = (0, 0, 0);
    b.bits(&mut flags, 32, "flags")?;
    b.bits(&mut version, 10, "version")?;
    b.bits(&mut mode, 3, "mode")?;
    if form == Form::Save && flags & flag::SHORT != 0 && flags & flag::COMPACT == 0 {
        return Err(Error::ShortFormInSave);
    }
    Ok(Item { version, ..Item::blank(flags, mode, form) })
}

fn write(item: &Item, form: Form, view: View) -> Result<Out, Error> {
    let mut item = item.clone();
    let shape = Item::blank(item.flags, item.mode, form);
    if std::mem::discriminant(&shape.place) != std::mem::discriminant(&item.place)
        || std::mem::discriminant(&shape.body) != std::mem::discriminant(&item.body)
    {
        return Err(Error::Field("form"));
    }
    let mut b = Out(Writer::default());
    b.bits(&mut item.flags, 32, "flags")?;
    b.bits(&mut item.version, 10, "version")?;
    b.bits(&mut item.mode, 3, "mode")?;
    walk(&mut b, &mut item, form, view)?;
    Ok(b)
}

fn finish(mut b: Out, pad: u8) -> Result<Vec<u8>, Error> {
    let room = (8 - b.0.bit_pos() % 8) % 8;
    if u32::from(pad) >> room != 0 {
        return Err(Error::Field("padding"));
    }
    b.0.pad_bits(pad);
    Ok(b.0.finish())
}

/// Whether the sender may have stored a socket count it does not announce.
fn may_hide_sockets(item: &Item) -> bool {
    item.flags & (flag::IDENTIFIED | flag::SOCKETED) == 0
}

/// Reads the item bits of a packet: exactly one record, with less than a byte behind the last field.
pub fn read_wire(bytes: &[u8], view: View) -> Result<Item, Error> {
    let mut b = In(Reader::new(bytes));
    let mut item = read_start(&mut b, Form::Wire)?;
    walk(&mut b, &mut item, Form::Wire, view)?;
    let hides = may_hide_sockets(&item);
    let mut left = bytes.len() * 8 - b.0.bit_pos();
    if let (true, Body::Full(f)) = (hides, &mut item.body) {
        let n = width(view, SOCKETS)?;
        let rest = b.0.clone().bits(left.min(64) as u32).unwrap_or(0);
        if left >= n as usize && (left >= 8 || rest != 0) {
            let mut count = 0;
            b.bits(&mut count, n, "sockets")?;
            f.hidden_sockets = Some(count);
            left -= n as usize;
        }
    }
    if left >= 8 {
        return Err(Error::Trailing { bits: left });
    }
    item.pad = b.0.pad_bits();
    Ok(item)
}

/// The item bits of a packet; the inverse of [`read_wire`].
pub fn write_wire(item: &Item, view: View) -> Result<Vec<u8>, Error> {
    let mut b = write(item, Form::Wire, view)?;
    if let Some(Some(mut count)) = item.full().map(|f| f.hidden_sockets) {
        if !may_hide_sockets(item) {
            return Err(Error::Field("hidden sockets"));
        }
        b.bits(&mut count, width(view, SOCKETS)?, "hidden sockets")?;
    }
    finish(b, item.pad)
}

const SAVE_MARKER: &[u8] = b"JM";

/// Reads one save record at `*at` and moves `*at` behind it. Socketed records follow as records of their own.
pub fn read_save(bytes: &[u8], at: &mut usize, view: View) -> Result<Item, Error> {
    let start = *at;
    let record = bytes.get(start..).and_then(|b| b.strip_prefix(SAVE_MARKER)).ok_or(Error::NoSaveMarker { at: start })?;
    let mut b = In(Reader::new(record));
    let mut item = read_start(&mut b, Form::Save)?;
    walk(&mut b, &mut item, Form::Save, view)?;
    item.pad = b.0.pad_bits();
    *at = start + SAVE_MARKER.len() + b.0.pos();
    Ok(item)
}

/// One save record; the inverse of [`read_save`].
pub fn write_save(item: &Item, view: View) -> Result<Vec<u8>, Error> {
    if item.full().is_some_and(|f| f.hidden_sockets.is_some()) {
        return Err(Error::Field("hidden sockets"));
    }
    let mut out = SAVE_MARKER.to_vec();
    out.extend(finish(write(item, Form::Save, view)?, item.pad)?);
    Ok(out)
}

/// The record in the short form that 1.14d has for shop items: flags, place and code. It holds the item's place and
/// id when the rest can't be translated. The 1.14d loader makes it an unidentified low quality base of item level 1.
pub(crate) fn stand_in(bytes: &[u8], from: View, to: View) -> Option<Vec<u8>> {
    let mut b = In(Reader::new(bytes));
    let mut item = read_start(&mut b, Form::Wire).ok()?;
    head(&mut b, &mut item).ok()?;
    let mut code = EAR_CODE;
    if item.flags & (flag::COMPACT | flag::EAR) != flag::COMPACT | flag::EAR {
        b.code(&mut code).ok()?;
    }
    let code = from.item(code)?.code;
    item.flags &= !(flag::COMPACT | flag::RUNEWORD | flag::SOCKETED | flag::EAR | flag::NAMED | flag::IDENTIFIED | flag::BOUGHT);
    item.flags |= flag::SHORT;
    item.body = Body::Short { code };
    item.pad = 0;
    debug_assert_eq!(to.side(), Side::Legacy);
    write_wire(&item, to).ok()
}
