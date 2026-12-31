//! States with their stats: 0xA7 to 0xAA, and the wide form for the realm's states from 255 up.
// SPDX-License-Identifier: AGPL-3.0-or-later
//!
//! The two sides' states map one to one, so nothing has to be remembered about a unit.

use d2_gs::d2r::{WIDE_STATES_CHANNEL, encode_mod_message};
use d2_gs::unit_states::{StateError, StateMessage, StateStat, decode_state_message_for_profile};
use d2_tables::DataProfile;
use xplay_core::abi::{PAGES_HEADER, Reason};
use xplay_core::maps::Table;
use xplay_core::translate::Fault;

use crate::units::{ITEM, MONSTER, PLAYER};
use crate::world::Cx;

const WIDE_STATE_MIN: u16 = 255;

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
    match message {
        StateMessage::On { state, .. } => {
            let Some(state) = classic_state(cx, id, unit_type, state) else { return Ok(()) };
            send_one(cx, id, state, StateMessage::On { unit_type, unit_id, state })
        }
        StateMessage::Off { state, .. } => {
            let Some(state) = classic_state(cx, id, unit_type, state) else { return Ok(()) };
            send_one(cx, id, state, StateMessage::Off { unit_type, unit_id, state })
        }
        StateMessage::Set { state, stats, .. } => {
            let Some(state) = classic_state(cx, id, unit_type, state) else { return Ok(()) };
            let stats = classic_stats(cx, id, Some(state), stats);
            let msg = if stats.is_empty() {
                StateMessage::On { unit_type, unit_id, state }
            } else {
                StateMessage::Set { unit_type, unit_id, state, stats }
            };
            send_one(cx, id, state, msg)
        }
        // Goes out without any state too, as the server sends it. The engine only adds what is in it.
        StateMessage::All { states, .. } => {
            let mut narrow = Vec::new();
            let mut wide = Vec::new();
            for (state, stats) in states {
                if let Some(state) = classic_state(cx, id, unit_type, state) {
                    let stats = stats.map(|stats| classic_stats(cx, id, Some(state), stats)).filter(|stats| !stats.is_empty());
                    if state < WIDE_STATE_MIN {
                        narrow.push((state, stats));
                    } else {
                        let msg = match stats {
                            Some(stats) => StateMessage::Set { unit_type, unit_id, state, stats },
                            None => StateMessage::On { unit_type, unit_id, state },
                        };
                        wide.push(msg);
                    }
                }
            }
            send_narrow(cx, id, StateMessage::All { unit_type, unit_id, states: narrow })?;
            for msg in wide {
                send_wide(cx, &msg)?;
            }
            Ok(())
        }
    }
}

fn send_one(cx: &mut Cx<'_>, id: u8, state: u16, message: StateMessage) -> Result<(), Fault> {
    if state < WIDE_STATE_MIN { send_narrow(cx, id, message) } else { send_wide(cx, &message) }
}

fn send_wide(cx: &mut Cx<'_>, message: &StateMessage) -> Result<(), Fault> {
    let tables = cx.tables;
    let frame = match message.encode_for_profile(DataProfile::Legacy114d, |stat| tables.width(stat)) {
        Ok(frame) => frame,
        Err(StateError::PacketTooLong) => return Err(Fault::protocol("a wide state with too many stats")),
        Err(_) => return Err(Fault { reason: Reason::Internal, what: "a wide state could not be encoded" }),
    };
    let Some((&op, rest)) = frame.get(PAGES_HEADER..).and_then(<[u8]>::split_first) else {
        return Err(Fault { reason: Reason::Internal, what: "a wide state frame was short" });
    };
    cx.to_engine_mod(op, rest)
}

fn send_narrow(cx: &mut Cx<'_>, id: u8, mut new: StateMessage) -> Result<(), Fault> {
    let tables = cx.tables;
    loop {
        if let Ok(message) = new.to_server_message_for_profile(DataProfile::Legacy114d, |stat| tables.width(stat)) {
            return cx.to_engine(&message.encode());
        }
        // The state has to arrive, or taking it away later would mean nothing.
        let shorter = match &mut new {
            StateMessage::Set { stats, .. } => stats.pop().is_some(),
            _ => false,
        };
        cx.skip(id, if shorter { "a stat too many for one message" } else { "too many states for one message" });
        if !shorter {
            return Ok(());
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

/// The stats of a state, or of a monster itself, that 1.14d has. Each one left out is counted under `id`.
pub(crate) fn classic_stats(cx: &mut Cx<'_>, id: u8, state: Option<u16>, stats: Vec<StateStat>) -> Vec<StateStat> {
    let tables = cx.tables;
    stats.into_iter().filter_map(|stat| tables.sent(state, stat).map_err(|why| cx.skip(id, why)).ok()).collect()
}
