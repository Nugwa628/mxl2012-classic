//! The last look at a message for the engine. The engine ends the game on some values (contracts/PACKETS.md, "Wrong-Value
//! Behavior"; Source/D2Client/Game/HostMessages.cpp has its checks), and an id without a length stalls its stream without
//! a word. What can be known without the engine's own world is looked at here, so nothing of it leaves the library.
// SPDX-License-Identifier: AGPL-3.0-or-later

use d2_gs::d2gs_messages::{FrameLen, s2c_frame_len};

use crate::tables::Tables;
use crate::units::Units;

/// Why the engine must not get this 1.14d message.
pub(crate) fn wrong(p: &[u8], _tables: &Tables, _units: &Units) -> Option<&'static str> {
    if s2c_frame_len(p) != FrameLen::Complete(p.len()) {
        return Some("a wrong length for 1.14d");
    }
    None
}
