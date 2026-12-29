//! States with their stats: 0xA7 to 0xAA, and the wide form for the realm's states from 255 up.
// SPDX-License-Identifier: AGPL-3.0-or-later
//!
//! The two sides' states map one to one, so nothing has to be remembered about a unit.

use d2_gs::d2r::{WIDE_STATES_CHANNEL, encode_mod_message};
use d2_gs::unit_states::{StateMessage, StateStat, decode_state_message_for_profile};
use d2_tables::DataProfile;
use xplay_core::maps::Table;
use xplay_core::translate::Fault;

use crate::units::{ITEM, MONSTER, PLAYER};
use crate::world::Cx;

pub(crate) fn server(cx: &mut Cx<'_>, p: &[u8]) -> Result<(), Fault> {
    let id = p.first().copied().unwrap_or(0);
    let message = decode(cx, p)?;
    hand_on(cx, id, message)
}

/// A message of `core-wide-states`: opcode, unit type, unit, state as u16, and for 0xA8 the stats.
pub(crate) fn wide(cx: &mut Cx<'_>, payload: &[u8]) -> Result<(), Fault> {
    let id = payload.first().copied().unwrap_or(0);
    let frame = encode_mod_message(WIDE_STATES_CHANNEL, payload).map_err(|_| Fault::protocol("a wide state too long"))?;
    let message = decode(cx, &frame)?;
    hand_on(cx, id, message)
}

fn decode(cx: &Cx<'_>, p: &[u8]) -> Result<StateMessage, Fault> {
    decode_state_message_for_profile(p, DataProfile::D2r34Extended, |stat| cx.tables.native_width(stat))
        .map(|(message, _)| message)
        .map_err(|_| Fault::protocol("states that can't be read"))
}

fn hand_on(cx: &mut Cx<'_>, id: u8, message: StateMessage) -> Result<(), Fault> {
    let (unit_type, unit_id) = message.unit();
    let has_states = match message {
        StateMessage::All { .. } => matches!(unit_type, PLAYER | MONSTER),
        _ => matches!(unit_type, PLAYER | MONSTER | ITEM),
    };
    if !has_states {
        cx.skip(id, "a state of a unit that has none in 1.14d");
        return Ok(());
    }
    let new = match message {
        StateMessage::On { state, .. } => {
            let Some(state) = classic_state(cx, id, unit_type, state) else { return Ok(()) };
            StateMessage::On { unit_type, unit_id, state }
        }
        StateMessage::Off { state, .. } => {
            let Some(state) = classic_state(cx, id, unit_type, state) else { return Ok(()) };
            StateMessage::Off { unit_type, unit_id, state }
        }
        StateMessage::Set { state, stats, .. } => {
            let Some(state) = classic_state(cx, id, unit_type, state) else { return Ok(()) };
            let stats = classic_stats(cx, id, stats);
            if stats.is_empty() {
                StateMessage::On { unit_type, unit_id, state }
            } else {
                StateMessage::Set { unit_type, unit_id, state, stats }
            }
        }
        // Goes out without any state too: it takes the old ones away.
        StateMessage::All { states, .. } => {
            let mut new = Vec::new();
            for (state, stats) in states {
                if let Some(state) = classic_state(cx, id, unit_type, state) {
                    let stats = stats.map(|stats| classic_stats(cx, id, stats)).filter(|stats| !stats.is_empty());
                    new.push((state, stats));
                }
            }
            StateMessage::All { unit_type, unit_id, states: new }
        }
    };
    let tables = cx.tables;
    match new.to_server_message_for_profile(DataProfile::Legacy114d, |stat| tables.width(stat)) {
        Ok(message) => cx.to_engine(&message.encode()),
        Err(_) => {
            cx.skip(id, "too many states for one message");
            Ok(())
        }
    }
}

fn classic_state(cx: &mut Cx<'_>, id: u8, unit_type: u8, native: u16) -> Option<u16> {
    let state = cx.tables.exact(Table::States, native.into()).map_err(|why| cx.skip(id, why)).ok()?;
    if unit_type == ITEM && cx.tables.engine().item_states.get(usize::from(state)) != Some(&true) {
        cx.skip(id, "a state that no 1.14d item has");
        return None;
    }
    Some(state)
}

/// The stats that 1.14d has, each counted under `id` if it is left out or cut.
pub(crate) fn classic_stats(cx: &mut Cx<'_>, id: u8, stats: Vec<StateStat>) -> Vec<StateStat> {
    let mut out = Vec::new();
    for stat in stats {
        match cx.tables.sent(stat) {
            Ok((stat, cut)) => {
                if cut {
                    cx.skip(id, "a stat's value cut to the 1.14d width");
                }
                out.push(stat);
            }
            Err(why) => cx.skip(id, why),
        }
    }
    out
}
