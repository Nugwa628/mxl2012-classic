//! Row numbers between the D2R mod's tables ("native") and the 1.14d mod's ("classic"). The format is in contracts/ABI.md,
//! section 10.
// SPDX-License-Identifier: AGPL-3.0-or-later

use std::fmt;

const MEDIAN: &str = include_str!("../maps/median.map");
const MEDIAN_WARLOCK: &str = include_str!("../maps/median-warlock.map");

macro_rules! tables {
    ($($item:ident $name:literal,)*) => {
        #[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
        pub enum Table { $($item,)* }

        impl Table {
            pub const ALL: &'static [Self] = &[$(Self::$item,)*];

            pub const fn name(self) -> &'static str {
                match self { $(Self::$item => $name,)* }
            }

            const fn wrong_rows(self) -> &'static str {
                match self { $(Self::$item => concat!($name, ": not the number of rows that the id maps are for"),)* }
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

/// Which 1.14d tables a game has.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Edition {
    /// Median v005: `median.map`.
    V005,
    /// With the Warlock's rows: `median-warlock.map`.
    Warlock,
}

impl Edition {
    pub const ALL: [Self; 2] = [Self::V005, Self::Warlock];
}

/// The numbers of rows of the engine's 1.14d tables: every table of the maps that it hands over or counts.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Counts {
    pub charstats: usize,
    pub itemstatcost: usize,
    pub itemtypes: usize,
    pub missiles: usize,
    pub monstats: usize,
    pub monstats2: usize,
    pub objects: usize,
    pub overlay: usize,
    pub pettype: usize,
    pub skills: usize,
    pub sounds: usize,
    pub states: usize,
    pub superuniques: usize,
}

impl Counts {
    fn each(&self) -> [(Table, usize); 13] {
        [
            (Table::CharStats, self.charstats),
            (Table::ItemStatCost, self.itemstatcost),
            (Table::ItemTypes, self.itemtypes),
            (Table::Missiles, self.missiles),
            (Table::MonStats, self.monstats),
            (Table::MonStats2, self.monstats2),
            (Table::Objects, self.objects),
            (Table::Overlay, self.overlay),
            (Table::PetType, self.pettype),
            (Table::Skills, self.skills),
            (Table::Sounds, self.sounds),
            (Table::States, self.states),
            (Table::SuperUniques, self.superuniques),
        ]
    }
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
    /// The map of [`Edition::V005`] that this library was built with.
    pub fn median() -> Result<Self, MapError> {
        Self::parse(MEDIAN)
    }

    /// The map of [`Edition::Warlock`].
    pub fn median_warlock() -> Result<Self, MapError> {
        Self::parse(MEDIAN_WARLOCK)
    }

    pub fn of(edition: Edition) -> Result<Self, MapError> {
        match edition {
            Edition::V005 => Self::median(),
            Edition::Warlock => Self::median_warlock(),
        }
    }

    /// The edition whose every table has exactly these numbers of rows. The error names the first table that is off in
    /// the edition with the fewest such tables; no edition is ever taken for being close.
    pub fn for_counts(counts: &Counts) -> Result<(Edition, Self), MapError> {
        let mut fewest: Option<(usize, Table)> = None;
        for edition in Edition::ALL {
            let maps = Self::of(edition)?;
            let mut wrong = counts.each().into_iter().filter(|&(table, rows)| maps.classic_rows(table) != rows);
            let Some((first, _)) = wrong.next() else { return Ok((edition, maps)) };
            let off = 1 + wrong.count();
            if fewest.is_none_or(|(least, _)| off < least) {
                fewest = Some((off, first));
            }
        }
        let what = fewest.map_or("no edition of the id maps", |(_, table)| table.wrong_rows());
        Err(MapError { line: 0, what })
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

    #[test]
    fn median_warlock_leads_there_and_back() {
        let maps = MapBundle::median_warlock().unwrap();
        for &table in Table::ALL {
            for native in 0..maps.native_rows(table) as u32 {
                match maps.to_classic(table, native) {
                    Classic::Same(row) => assert_eq!(maps.to_native(table, row.into()), Some(native as u16)),
                    Classic::StandIn(row) => assert_ne!(maps.to_native(table, row.into()), Some(native as u16)),
                    Classic::Dropped => {}
                    Classic::Unknown => panic!("{} {native}", table.name()),
                }
            }
        }
    }

    /// The Warlock's rows are appended, and no row of v005 moves.
    #[test]
    fn median_warlock_only_appends() {
        let (old, new) = (MapBundle::median().unwrap(), MapBundle::median_warlock().unwrap());
        for &table in Table::ALL {
            if table == Table::ItemTypes {
                assert!(
                    new.native_rows(table) >= old.native_rows(table),
                    "{}: {} < {}",
                    table.name(),
                    new.native_rows(table),
                    old.native_rows(table)
                );
            } else {
                assert_eq!(old.native_rows(table), new.native_rows(table), "{}", table.name());
            }
            for classic in 0..old.classic_rows(table) as u32 {
                assert_eq!(old.to_native(table, classic), new.to_native(table, classic), "{} {classic}", table.name());
            }
        }
        let rows: Vec<_> =
            Table::ALL.iter().map(|&t| (t, new.classic_rows(t))).filter(|&(t, n)| n != old.classic_rows(t)).collect();
        use Table::*;
        let wanted = [
            (ItemStatCost, 511),
            (ItemTypes, 230),
            (Missiles, 2822),
            (MonStats, 1825),
            (MonStats2, 1213),
            (Overlay, 641),
            (PetType, 68),
            (Properties, 544),
            (Skills, 1078),
            (States, 314),
        ];
        assert_eq!(rows, wanted);
    }

    #[test]
    fn median_warlock_has_the_known_rows() {
        let maps = MapBundle::median_warlock().unwrap();
        let same = |table, native, classic: u16| {
            assert_eq!(maps.to_classic(table, native), Classic::Same(classic), "{} {native}", table.name());
            assert_eq!(maps.to_native(table, classic.into()), Some(native as u16));
        };
        for (native, classic) in [(67, 227), (106, 228), (274, 229)] {
            same(Table::ItemTypes, native, classic);
        }
        same(Table::Properties, 276, 543);
        (185..232).for_each(|state| same(Table::States, state, state as u16 + 70));
        (302..314).for_each(|state| same(Table::States, state, state as u16));
        same(Table::States, 232, 186);
        same(Table::States, 240, 185);
        for (native, classic) in [(203, 508), (361, 509), (362, 510)] {
            same(Table::ItemStatCost, native, classic);
        }
        for (native, classic) in [(373, 1038), (405, 1070), (416, 1071), (422, 1077)] {
            same(Table::Skills, native, classic);
        }
        for step in 0..3 {
            same(Table::MonStats, 742 + u32::from(step), 1822 + step);
            same(Table::MonStats2, 614 + u32::from(step), 1210 + step);
        }
        (293..334).for_each(|row| same(Table::Overlay, row, row as u16 + 231));
        same(Table::PetType, 20, 66);
        same(Table::PetType, 21, 67);
    }

    fn counts(maps: &MapBundle) -> Counts {
        let rows = |table| maps.classic_rows(table);
        Counts {
            charstats: rows(Table::CharStats),
            itemstatcost: rows(Table::ItemStatCost),
            itemtypes: rows(Table::ItemTypes),
            missiles: rows(Table::Missiles),
            monstats: rows(Table::MonStats),
            monstats2: rows(Table::MonStats2),
            objects: rows(Table::Objects),
            overlay: rows(Table::Overlay),
            pettype: rows(Table::PetType),
            skills: rows(Table::Skills),
            sounds: rows(Table::Sounds),
            states: rows(Table::States),
            superuniques: rows(Table::SuperUniques),
        }
    }

    #[test]
    fn the_counts_choose_the_edition() {
        for edition in Edition::ALL {
            let wanted = counts(&MapBundle::of(edition).unwrap());
            let (chosen, maps) = MapBundle::for_counts(&wanted).unwrap();
            assert_eq!((chosen, counts(&maps)), (edition, wanted));
        }
        let (old, new) = (counts(&MapBundle::median().unwrap()), counts(&MapBundle::median_warlock().unwrap()));
        let refused = |counts: Counts| MapBundle::for_counts(&counts).map(|_| ()).map_err(|e| e.what);
        let states = Err("states: not the number of rows that the id maps are for");
        assert_eq!(refused(Counts { states: new.states, ..old }), states);
        assert_eq!(refused(Counts { states: old.states, ..new }), states);
        assert_eq!(refused(Counts { states: 300, ..new }), states);
        let skills = Err("skills: not the number of rows that the id maps are for");
        assert_eq!(refused(Counts { skills: old.skills + 1, ..old }), skills);
        assert!(refused(Counts::default()).is_err());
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
