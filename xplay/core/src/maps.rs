//! Row numbers between the D2R mod's tables ("native") and the 1.14d mod's ("classic"). The format is in contracts/ABI.md,
//! section 10.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::fmt;

const MEDIAN: &str = include_str!("../maps/median.map");

macro_rules! tables {
    ($($item:ident $name:literal,)*) => {
        #[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
        pub enum Table { $($item,)* }

        impl Table {
            pub const ALL: &'static [Self] = &[$(Self::$item,)*];

            pub const fn name(self) -> &'static str {
                match self { $(Self::$item => $name,)* }
            }
        }
    };
}

tables! {
    CharStats "charstats",
    ItemStatCost "itemstatcost",
    ItemTypes "itemtypes",
    Missiles "missiles",
    MonStats "monstats",
    MonStats2 "monstats2",
    Objects "objects",
    Overlay "overlay",
    PetType "pettype",
    Properties "properties",
    Skills "skills",
    Sounds "sounds",
    States "states",
    SuperUniques "superuniques",
}

/// What a native row is on a 1.14d client.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Classic {
    /// The same thing.
    Same(u16),
    /// Something else that is shown instead. [`MapBundle::to_native`] does not lead back.
    StandIn(u16),
    /// Only in the D2R mod: leave it out.
    Dropped,
    /// Not a row of the native table. The message is broken or from another edition.
    Unknown,
}

impl Classic {
    /// The row to show, if there is one.
    pub const fn row(self) -> Option<u16> {
        match self {
            Self::Same(row) | Self::StandIn(row) => Some(row),
            Self::Dropped | Self::Unknown => None,
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct MapError {
    /// Line of the file, from 1; 0 for the file as a whole.
    pub line: usize,
    pub what: &'static str,
}

impl fmt::Display for MapError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "id map, line {}: {}", self.line, self.what)
    }
}

impl std::error::Error for MapError {}

/// A row while loading: `None` is a row that no line named yet.
struct Rows {
    line: usize,
    to_classic: Vec<Option<Classic>>,
    to_native: Vec<Option<u16>>,
}

#[derive(Debug)]
struct TableMap {
    to_classic: Vec<Classic>,
    to_native: Vec<Option<u16>>,
}

#[derive(Debug)]
pub struct MapBundle {
    native_tables: String,
    classic_tables: String,
    maps: Vec<TableMap>,
}

impl MapBundle {
    /// The map that this library was built with.
    pub fn median() -> Result<Self, MapError> {
        Self::parse(MEDIAN)
    }

    pub fn parse(text: &str) -> Result<Self, MapError> {
        let mut source = None;
        let mut schema = false;
        let mut tables: Vec<Option<Rows>> = Table::ALL.iter().map(|_| None).collect();
        let mut current = None;
        for (index, line) in text.lines().enumerate() {
            let number = index + 1;
            let fail = |what| MapError { line: number, what };
            let line = line.trim();
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let words: Vec<&str> = line.split_ascii_whitespace().collect();
            match *words.as_slice() {
                ["schema", "1"] if !schema => schema = true,
                _ if !schema => return Err(fail("not a map of schema 1")),
                ["source", native, classic] if source.is_none() && is_digest(native) && is_digest(classic) => {
                    source = Some((native.to_owned(), classic.to_owned()));
                }
                ["table", name, native, classic] => {
                    let index = Table::ALL.iter().position(|t| t.name() == name).ok_or(fail("a table nobody asks for"))?;
                    let slot = tables.get_mut(index).ok_or(fail("a table nobody asks for"))?;
                    if slot.is_some() {
                        return Err(fail("a table that was there before"));
                    }
                    let size = |word| parse_row(word).filter(|&rows| rows > 0).ok_or(fail("a bad number of rows"));
                    *slot = Some(Rows {
                        line: number,
                        to_classic: vec![None; usize::from(size(native)?)],
                        to_native: vec![None; usize::from(size(classic)?)],
                    });
                    current = Some(index);
                }
                [kind @ ("=" | "<" | ">" | "!"), ref numbers @ ..] => {
                    let rows = current.and_then(|i| tables.get_mut(i)).and_then(Option::as_mut);
                    let rows = rows.ok_or(fail("rows without a table"))?;
                    let numbers: Option<Vec<u16>> = numbers.iter().map(|word| parse_row(word)).collect();
                    let numbers = numbers.ok_or(fail("a bad number"))?;
                    let (native, classic, count) = match (kind, numbers.as_slice()) {
                        ("!", &[native, count]) => (native, 0, count),
                        ("=" | "<" | ">", &[native, classic, count]) => (native, classic, count),
                        _ => return Err(fail("too many or too few numbers")),
                    };
                    if count == 0 {
                        return Err(fail("no rows"));
                    }
                    for step in 0..count {
                        let next = |first: u16| first.checked_add(step).ok_or(fail("a row outside the table"));
                        rows.set(kind, next(native)?, next(classic)?).map_err(fail)?;
                    }
                }
                _ => return Err(fail("not a line of a map")),
            }
        }
        let (native_tables, classic_tables) = source.ok_or(MapError { line: 0, what: "no source" })?;
        let maps = tables.into_iter().map(|rows| rows.ok_or(MapError { line: 0, what: "a table is missing" })?.finish());
        Ok(Self { native_tables, classic_tables, maps: maps.collect::<Result<_, _>>()? })
    }

    /// SHA-256 of the two editions' tables, as `make_maps.py` counts it: native, classic.
    pub fn source(&self) -> (&str, &str) {
        (&self.native_tables, &self.classic_tables)
    }

    pub fn to_classic(&self, table: Table, native: u32) -> Classic {
        let rows = self.maps.get(table as usize).map(|map| map.to_classic.as_slice()).unwrap_or_default();
        usize::try_from(native).ok().and_then(|row| rows.get(row)).copied().unwrap_or(Classic::Unknown)
    }

    /// `None`: no such row, or one that the D2R mod does not have.
    pub fn to_native(&self, table: Table, classic: u32) -> Option<u16> {
        let rows = &self.maps.get(table as usize)?.to_native;
        rows.get(usize::try_from(classic).ok()?).copied().flatten()
    }

    pub fn native_rows(&self, table: Table) -> usize {
        self.maps.get(table as usize).map_or(0, |map| map.to_classic.len())
    }

    pub fn classic_rows(&self, table: Table) -> usize {
        self.maps.get(table as usize).map_or(0, |map| map.to_native.len())
    }
}

impl Rows {
    fn set(&mut self, kind: &str, native: u16, classic: u16) -> Result<(), &'static str> {
        const OUTSIDE: &str = "a row outside the table";
        if kind != "!" && usize::from(classic) >= self.to_native.len() {
            return Err(OUTSIDE);
        }
        let forward = self.to_classic.get_mut(usize::from(native)).ok_or(OUTSIDE)?;
        let shown = match kind {
            "=" => Some(Classic::Same(classic)),
            ">" => Some(Classic::StandIn(classic)),
            "!" => Some(Classic::Dropped),
            _ => None,
        };
        if shown.is_some() {
            if forward.is_some() {
                return Err("a native row that was there before");
            }
            *forward = shown;
        }
        if matches!(kind, "=" | "<") {
            let back = self.to_native.get_mut(usize::from(classic)).ok_or(OUTSIDE)?;
            if back.is_some() {
                return Err("a classic row that was there before");
            }
            *back = Some(native);
        }
        Ok(())
    }

    fn finish(self) -> Result<TableMap, MapError> {
        let to_classic: Option<Vec<Classic>> = self.to_classic.into_iter().collect();
        let to_classic = to_classic.ok_or(MapError { line: self.line, what: "a native row is missing" })?;
        Ok(TableMap { to_classic, to_native: self.to_native })
    }
}

fn parse_row(word: &str) -> Option<u16> {
    if word.bytes().all(|b| b.is_ascii_digit()) { word.parse().ok() } else { None }
}

fn is_digest(word: &str) -> bool {
    word.len() == 64 && word.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f'))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn tables_index_their_own_map() {
        for (index, table) in Table::ALL.iter().enumerate() {
            assert_eq!(*table as usize, index, "{}", table.name());
        }
    }

    #[test]
    fn median_leads_there_and_back() {
        let maps = MapBundle::median().unwrap();
        for &table in Table::ALL {
            for native in 0..maps.native_rows(table) as u32 {
                match maps.to_classic(table, native) {
                    Classic::Same(row) => assert_eq!(maps.to_native(table, row.into()), Some(native as u16)),
                    Classic::StandIn(row) => {
                        assert!(usize::from(row) < maps.classic_rows(table));
                        assert_ne!(maps.to_native(table, row.into()), Some(native as u16));
                    }
                    Classic::Dropped => {}
                    Classic::Unknown => panic!("{} {native}", table.name()),
                }
            }
            assert_eq!(maps.to_classic(table, maps.native_rows(table) as u32), Classic::Unknown);
            assert_eq!(maps.to_classic(table, u32::MAX), Classic::Unknown);
            assert_eq!(maps.to_native(table, maps.classic_rows(table) as u32), None);
        }
    }

    /// Sizes that the engine's own limits come from, the plan's stand-ins, and a few rows that moved.
    #[test]
    fn median_has_the_known_rows() {
        let maps = MapBundle::median().unwrap();
        let rows = |table| (maps.native_rows(table), maps.classic_rows(table));
        assert_eq!(rows(Table::Skills), (1111, 1038));
        assert_eq!(rows(Table::MonStats), (1839, 1822));
        assert_eq!(rows(Table::Missiles), (2727, 2665));
        assert_eq!(rows(Table::States), (314, 255));
        assert_eq!(rows(Table::Objects), (587, 573));
        assert_eq!(rows(Table::CharStats), (8, 8));
        assert_eq!(maps.to_classic(Table::CharStats, 7), Classic::Same(7));
        assert_eq!(maps.to_native(Table::CharStats, 7), Some(7));
        for (native, classic) in [(742, 53), (743, 11), (744, 546)] {
            assert_eq!(maps.to_classic(Table::MonStats, native), Classic::StandIn(classic));
        }
        assert_eq!(maps.to_classic(Table::PetType, 20), Classic::StandIn(20));
        assert_eq!(maps.to_classic(Table::PetType, 22), Classic::Same(20));
        assert_eq!(maps.to_classic(Table::ItemStatCost, 378), Classic::Same(200));
        assert_eq!(maps.to_classic(Table::ItemStatCost, 402), Classic::Same(371));
        assert_eq!(maps.to_classic(Table::Skills, 357), Classic::Dropped);
        assert_eq!((maps.to_native(Table::ItemTypes, 0), maps.to_native(Table::ItemTypes, 1)), (Some(0), Some(0)));
        assert_eq!(maps.to_native(Table::SuperUniques, 42), None);
    }

    fn small(rows: &str) -> Result<MapBundle, MapError> {
        let mut text = format!("schema 1\nsource {0} {0}\n", "0".repeat(64));
        for table in Table::ALL.iter().skip(1) {
            text += &format!("table {} 1 1\n= 0 0 1\n", table.name());
        }
        MapBundle::parse(&(text + "table charstats 4 3\n" + rows))
    }

    #[test]
    fn each_kind_of_line_does_its_part() {
        let maps = small("= 0 0 1\n> 1 0 1\n! 2 1\n= 3 1 1\n< 3 2 1\n").unwrap();
        let forward: Vec<_> = (0..5).map(|row| maps.to_classic(Table::CharStats, row)).collect();
        use Classic::*;
        assert_eq!(forward, [Same(0), StandIn(0), Dropped, Same(1), Unknown]);
        let back: Vec<_> = (0..4).map(|row| maps.to_native(Table::CharStats, row)).collect();
        assert_eq!(back, [Some(0), Some(3), Some(3), None]);
    }

    #[test]
    fn a_broken_map_is_refused() {
        for (rows, what) in [
            ("= 0 0 3\n", "a native row is missing"),
            ("= 0 0 3\n! 2 2\n", "a native row that was there before"),
            ("= 0 0 3\n= 3 2 1\n", "a classic row that was there before"),
            ("= 0 0 4\n", "a row outside the table"),
            ("= 0 0 3\n> 3 3 1\n", "a row outside the table"),
            ("! 0 5\n", "a row outside the table"),
            ("! 65535 2\n", "a row outside the table"),
            ("! 0 0\n", "no rows"),
            ("! 0 +4\n", "a bad number"),
            ("! 0 65536\n", "a bad number"),
            ("= 0 1\n", "too many or too few numbers"),
            ("! 0 4\ntable charstats 4 3\n", "a table that was there before"),
            ("! 0 4\ntable levels 1 1\n", "a table nobody asks for"),
            ("? 0 4\n", "not a line of a map"),
        ] {
            assert_eq!(small(rows).map(|_| ()).map_err(|e| e.what), Err(what), "{rows}");
        }
        assert_eq!(MapBundle::parse("schema 2\n").unwrap_err().what, "not a map of schema 1");
        assert_eq!(MapBundle::parse("schema 1\n").unwrap_err().what, "no source");
        let no_tables = format!("schema 1\nsource {0} {0}\n", "a".repeat(64));
        assert_eq!(MapBundle::parse(&no_tables).unwrap_err().what, "a table is missing");
    }
}
