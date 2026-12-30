// SPDX-License-Identifier: AGPL-3.0-or-later
//! What can be wrong with an item, a packet or the tables.

use std::fmt;

/// Why an item or packet was refused.
#[derive(Clone, Debug, PartialEq, Eq)]
#[non_exhaustive]
pub enum Error {
    /// The data ends inside a field.
    Truncated {
        bit: usize,
    },
    /// Data follows the last field.
    Trailing {
        bits: usize,
    },
    /// A save record that does not start with its marker.
    NoSaveMarker {
        at: usize,
    },
    /// A save record in the short form that only shop packets have.
    ShortFormInSave,
    /// More socketed records than an item tree can have.
    TooManyRecords,
    UnknownCode([u8; 4]),
    /// The stat is in neither table of the side being read or written.
    UnknownStat(u32),
    /// A quality that 1.14d does not load.
    BadQuality(u32),
    /// A set item whose row is not in the 1.14d table: the loader rejects the item as a whole.
    NoSetRow,
    /// A unique item towards the realm whose row is not in the 1.14d table.
    NoUniqueRow,
    /// A scroll or book whose row is not in the 1.14d table: the client ends a realm's game on it.
    NoBookRow(u32),
    /// A name that does not fit the 16 bytes the 1.14d loader has for it.
    NameTooLong,
    TooManySockets(u32),
    TooManyStats,
    /// Strength twice in a row, which the 1.14d loader takes as the sign of a broken item.
    StrengthTwice,
    /// A runeword flag on a form that has no field for the name.
    RunewordWithoutField,
    /// The other side has no such monster, or its number does not fit the field.
    Monster(u32),
    /// The other side has no such skill.
    Skill(u32),
    /// The other side has no such player class.
    Class(u32),
    /// A stat parameter the other side has no number for, or that does not fit its field.
    Parameter {
        stat: u32,
        param: u32,
    },
    /// A stat value outside the other side's range.
    Value {
        stat: u32,
        raw: u32,
    },
    /// An item model whose field is missing, superfluous or too large for its width.
    Field(&'static str),
    BadOpcode(u8),
    /// The length byte does not match the packet.
    BadLength {
        said: usize,
        is: usize,
    },
    /// Above the 252 bytes of an item message.
    TooLong(usize),
    /// An action on which the 1.14d client stops the game.
    BadAction {
        opcode: u8,
        action: u8,
    },
    /// An owner the 1.14d client does not take: another unit type, or the item itself.
    BadOwner,
    BadGuid,
    /// A place that the 1.14d client does not take with this action.
    BadPlace,
}

impl Error {
    /// A fixed text without values from the wire, for logs.
    pub fn what(&self) -> &'static str {
        match self {
            Self::Truncated { .. } => "an item that ends too early",
            Self::Trailing { .. } => "an item with data behind its end",
            Self::NoSaveMarker { .. } => "no item record",
            Self::ShortFormInSave => "a save record in the short shop form",
            Self::TooManyRecords => "too many socketed records",
            Self::UnknownCode(_) => "an item of an unknown base",
            Self::UnknownStat(_) => "an item with an unknown stat",
            Self::BadQuality(_) => "an item of an unknown quality",
            Self::NoSetRow => "a set item without a 1.14d row",
            Self::NoUniqueRow => "a unique item without a 1.14d row",
            Self::NoBookRow(_) => "a scroll or book without a 1.14d row",
            Self::NameTooLong => "an item with a name that is too long",
            Self::TooManySockets(_) => "an item with too many sockets",
            Self::TooManyStats => "an item with too many stats",
            Self::StrengthTwice => "an item that 1.14d takes for a broken one",
            Self::RunewordWithoutField => "a runeword in a form without a name",
            Self::Monster(_) => "an item of a monster 1.14d lacks",
            Self::Skill(_) => "an item of a skill 1.14d lacks",
            Self::Class(_) => "an item of a class 1.14d lacks",
            Self::Parameter { .. } => "an item with a parameter that does not fit",
            Self::Value { .. } => "an item with a value that does not fit",
            Self::Field(_) => "an item with a field that does not fit",
            Self::BadOpcode(_) => "not an item message",
            Self::BadLength { .. } => "an item message of a wrong length",
            Self::TooLong(_) => "an item message that is too long",
            Self::BadAction { .. } => "an item action on which 1.14d stops",
            Self::BadOwner => "an item with an owner 1.14d does not take",
            Self::BadGuid => "an item without an id",
            Self::BadPlace => "an item at a place 1.14d does not take",
        }
    }
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Truncated { bit } => write!(f, "the data ends at bit {bit}"),
            Self::Trailing { bits } => write!(f, "{bits} bits after the last field"),
            Self::NoSaveMarker { at } => write!(f, "no item record at byte {at}"),
            Self::ShortFormInSave => f.write_str("a save record in the short shop form"),
            Self::TooManyRecords => f.write_str("too many socketed records"),
            Self::UnknownCode(c) => write!(f, "unknown item code {:02x}{:02x}{:02x}{:02x}", c[0], c[1], c[2], c[3]),
            Self::UnknownStat(id) => write!(f, "unknown stat {id}"),
            Self::BadQuality(q) => write!(f, "quality {q}"),
            Self::NoSetRow => f.write_str("a set item without a row"),
            Self::NoUniqueRow => f.write_str("a unique item with an unknown row"),
            Self::NoBookRow(row) => write!(f, "the 1.14d tables have no book {row}"),
            Self::NameTooLong => f.write_str("a name of 16 or more bytes"),
            Self::TooManySockets(n) => write!(f, "{n} sockets"),
            Self::TooManyStats => f.write_str("too many stats in a list"),
            Self::StrengthTwice => f.write_str("strength twice in a row"),
            Self::RunewordWithoutField => f.write_str("a runeword flag on a form without a name field"),
            Self::Monster(id) => write!(f, "monster {id} has no number on the other side"),
            Self::Skill(id) => write!(f, "skill {id} has no number on the other side"),
            Self::Class(id) => write!(f, "class {id} is not on the other side"),
            Self::Parameter { stat, param } => write!(f, "stat {stat}: parameter {param} has no place on the other side"),
            Self::Value { stat, raw } => write!(f, "stat {stat}: stored value {raw} is outside the other side's range"),
            Self::Field(name) => write!(f, "field {name} does not fit the item"),
            Self::BadOpcode(op) => write!(f, "message {op:#04x} is not an item message"),
            Self::BadLength { said, is } => write!(f, "the length byte says {said}, the packet has {is}"),
            Self::TooLong(n) => write!(f, "an item message of {n} bytes"),
            Self::BadAction { opcode, action } => write!(f, "message {opcode:#04x} with action {action:#04x}"),
            Self::BadOwner => f.write_str("an owner an item can't have"),
            Self::BadGuid => f.write_str("an item id that is none"),
            Self::BadPlace => f.write_str("a place that does not go with the action"),
        }
    }
}

impl std::error::Error for Error {}

/// Something of the native item that 1.14d shows differently. The item itself was translated.
#[derive(Clone, Debug, PartialEq, Eq)]
#[non_exhaustive]
pub enum Event {
    /// A stat that 1.14d does not have was left out. Native id, parameter and stored value.
    StatDropped { stat: u32, param: u32, raw: u32 },
    /// A stat was left out because its skill, monster, state or class has no number in 1.14d.
    ParameterDropped { stat: u32, param: u32, raw: u32 },
    /// The value is outside the 1.14d range and the nearest one was taken. Native stat, both stored values.
    ValueClamped { stat: u32, raw: u32, shown: u32 },
    /// An ear of a class 1.14d does not have shows the stand-in class.
    ClassReplaced { class: u32, shown: u32 },
    /// The unique item's row is not in the 1.14d table: it shows as a unique item without a name of its own.
    UniqueRowUnknown { row: u32 },
    /// No 1.14d name for the runeword; the blank text is shown.
    RunewordUnresolved,
    /// The oldest shadow record was let go to stay within the limit.
    ShadowEvicted { guid: u32 },
}

impl Event {
    /// A fixed text without values from the wire, for logs.
    pub fn what(&self) -> &'static str {
        match self {
            Self::StatDropped { .. } => "a stat 1.14d lacks",
            Self::ParameterDropped { .. } => "a stat of something 1.14d lacks",
            Self::ValueClamped { .. } => "a stat shown with the nearest value",
            Self::ClassReplaced { .. } => "an ear shown with another class",
            Self::UniqueRowUnknown { .. } => "a unique item shown without its name",
            Self::RunewordUnresolved => "a runeword shown without its name",
            Self::ShadowEvicted { .. } => "the oldest item record",
        }
    }
}

/// Why table rows were refused.
#[derive(Clone, Debug, PartialEq, Eq)]
#[non_exhaustive]
pub enum TableError {
    DuplicateStat(u16),
    DuplicateCode([u8; 4]),
    /// A width the record format cannot have.
    StatWidth(u16),
    /// The engine never handed this table over.
    Missing(&'static str),
    /// A number in a packed row that no engine table can hold.
    Value(&'static str),
    /// The rows are valid but not those of the mod the maps were made for.
    NotTheRealmsTables(&'static str),
}

impl fmt::Display for TableError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::DuplicateStat(id) => write!(f, "stat {id} twice"),
            Self::DuplicateCode(c) => write!(f, "item code {:02x}{:02x}{:02x}{:02x} twice", c[0], c[1], c[2], c[3]),
            Self::StatWidth(id) => write!(f, "stat {id} has impossible widths"),
            Self::Missing(table) => write!(f, "{table}: missing"),
            Self::Value(table) => write!(f, "{table}: a value out of range"),
            Self::NotTheRealmsTables(what) => write!(f, "not the realm's 1.14d tables: {what}"),
        }
    }
}

impl std::error::Error for TableError {}
