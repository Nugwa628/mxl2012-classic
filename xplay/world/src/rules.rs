//! The rule of each message id: the column "Rule" of contracts/PACKETS.md and contracts/PACKETS-C2S.md.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// Which module translates a message.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Family {
    /// 0x9C and 0x9D: the `ItemTranslator`.
    Items,
    /// 0xAF: net takes the compression away, the engine gets `AF 00`.
    Connection,
    States,
    Monsters,
    Skills,
    Stats,
    Plain,
    Warlock,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Rule {
    /// The bytes stay. Values that the engine would end the game on are still looked at.
    Pass,
    Convert(Family),
    /// Known, and of no use on the other side.
    Drop,
    /// Known, and never allowed to the other side.
    Refuse,
    /// Has no length on a game connection: from the server it means that the stream is broken.
    Stop,
}

pub fn server_rule(id: u8) -> Rule {
    use Family::*;
    match id {
        0x9C | 0x9D => Rule::Convert(Items),
        0xAF => Rule::Convert(Connection),
        0xA7..=0xAA => Rule::Convert(States),
        0x7A | 0x81 | 0x98 | 0xA4 | 0xAC => Rule::Convert(Monsters),
        0x21..=0x23 | 0x4C | 0x4D | 0x73 | 0x7B | 0x94 | 0x99 | 0x9A | 0xA3 | 0xA5 => Rule::Convert(Skills),
        0x1D..=0x20 | 0x3E | 0x9E..=0xA2 => Rule::Convert(Stats),
        0x11 | 0x3F | 0x51 | 0x59..=0x5B | 0x5D | 0x60 | 0x7F => Rule::Convert(Plain),
        0x12..=0x14 | 0x24 | 0x25 | 0x45 | 0x54 | 0x66 | 0xAE | 0xB2 => Rule::Drop,
        0xE1 | 0xE2 => Rule::Convert(Warlock),
        // Known server events and handshake messages without a 1.14d form.
        0xE0 | 0xE3 | 0xE7..=0xE9 | 0xEB | 0xED => Rule::Drop,
        0x40 | 0x6E..=0x72 | 0x93 | 0xA6 | 0xB3 => Rule::Refuse,
        0x17 | 0x2B | 0x2D..=0x3D | 0x41 | 0x43 | 0x44 | 0x46 | 0x49..=0x4B | 0x55 | 0x56 | 0x64 => Rule::Stop,
        0x80 | 0x83..=0x88 | 0xAD | 0xB1 | 0xB5..=0xFF => Rule::Stop,
        _ => Rule::Pass,
    }
}

pub fn client_rule(id: u8) -> Rule {
    use Family::*;
    match id {
        0x3B | 0x3C | 0x51 => Rule::Convert(Skills),
        0x4D => Rule::Convert(Monsters),
        0x68 => Rule::Convert(Connection),
        0x0B | 0x22 | 0x2D | 0x2E | 0x39 | 0x42 | 0x43 | 0x45 | 0x52 | 0x66 | 0x6A | 0x6E => Rule::Drop,
        0x67 | 0x6C | 0x70 | 0xFF => Rule::Refuse,
        0x00 | 0x2B | 0x2C | 0x4A | 0x4E | 0x55..=0x57 | 0x5A..=0x5C | 0x64 | 0x65 | 0x6F | 0x71..=0xFE => Rule::Stop,
        _ => Rule::Pass,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use d2_gs::d2gs_messages::{CLIENT_WIDTHS, SERVER_WIDTHS};

    #[test]
    fn exactly_the_ids_without_a_length_stop() {
        for id in 0..=u8::MAX {
            let known = |widths: &[i16]| widths.get(usize::from(id)).is_some_and(|&w| w != 0);
            if id < 0xE0 {
                assert_eq!(server_rule(id) != Rule::Stop, known(&SERVER_WIDTHS), "server 0x{id:02X}");
            }
            assert_eq!(client_rule(id) != Rule::Stop, known(&CLIENT_WIDTHS) || id == 0xFF, "client 0x{id:02X}");
        }
    }
}
