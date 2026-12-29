// SPDX-License-Identifier: AGPL-3.0-or-later

use xplay_core::translate::Fault;

use crate::world::Cx;

pub(crate) fn server(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    cx.skip(p.first().copied().unwrap_or(0), "not written yet");
    Ok(())
}

/// A message of `core-wide-states`: opcode, unit type, unit, state as u16, and for 0xA8 the stats.
pub(crate) fn wide(cx: &mut Cx<'_>, payload: &[u8]) -> Result<(), Fault> {
    cx.skip(payload.first().copied().unwrap_or(0), "not written yet");
    Ok(())
}
