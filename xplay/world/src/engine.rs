//! Messages of the engine for the server.
// SPDX-License-Identifier: AGPL-3.0-or-later

use xplay_core::translate::Fault;

use crate::world::Cx;

pub(crate) fn message(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    cx.skip(p.first().copied().unwrap_or(0), "not written yet");
    Ok(())
}
