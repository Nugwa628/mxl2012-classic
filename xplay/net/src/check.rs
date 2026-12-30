//! What may pass between the realm and the engine (contracts/ABI.md sections 1 and 4). The engine's own handlers check
//! little, so each limit here is the size of one of its buffers. World checks the game's messages from the server.
// SPDX-License-Identifier: AGPL-3.0-or-later

use d2_gs::d2gs_messages::{FrameLen, c2s_frame_len};
use d2_mod::net::builtin_wire::{belt_refill, dev_menu, stash_send, vendor_refresh};
use xplay_core::abi::{CallError, Channel, PAGES_HEADER, PAGES_MAX_PAYLOAD};
use xplay_core::stash::{SHARED_PAGES, is_synthetic};
use xplay_core::translate::{Fault, ModChannel};

/// What to do with a frame of the realm that is not broken.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Pass {
    Hand,
    /// The engine has no handler for it, or no room.
    Drop,
}

const BNET_HEADER: usize = 4;
const LEAST_LOOKS: usize = 33;
const LOOKS_CLASS: usize = 13;

struct Reader<'a> {
    bytes: &'a [u8],
    at: usize,
}

impl<'a> Reader<'a> {
    fn skip(&mut self, n: usize) -> Option<&'a [u8]> {
        let end = self.at.checked_add(n)?;
        let part = self.bytes.get(self.at..end)?;
        self.at = end;
        Some(part)
    }

    fn u8(&mut self) -> Option<usize> {
        self.skip(1)?.first().map(|&b| usize::from(b))
    }

    fn u16(&mut self) -> Option<usize> {
        self.skip(2)?.first_chunk().map(|&b| usize::from(u16::from_le_bytes(b)))
    }

    fn u32(&mut self) -> Option<u32> {
        self.skip(4)?.first_chunk().map(|&b| u32::from_le_bytes(b))
    }

    /// A text that ends inside the frame, without its zero.
    fn text(&mut self) -> Option<&'a [u8]> {
        let rest = self.bytes.get(self.at..)?;
        let text = rest.get(..rest.iter().position(|&b| b == 0)?)?;
        self.at += text.len() + 1;
        Some(text)
    }

    fn text_up_to(&mut self, most: usize) -> Option<&'a [u8]> {
        self.text().filter(|text| text.len() <= most)
    }

    fn left(&self) -> usize {
        self.bytes.len() - self.at
    }
}

/// How much of `text` stays when `most` bytes fit: never half a UTF-8 character.
fn fitting(text: &[u8], most: usize) -> usize {
    if text.len() <= most {
        return text.len();
    }
    (0..=most).rev().find(|&n| text.get(n).is_some_and(|b| b & 0xC0 != 0x80)).unwrap_or(0)
}

/// A frame of the realm's stream for the engine, `id body`. It may get shorter. The gateway's own messages from 0xE0 on
/// must be used before this; here they are dropped.
pub fn realm_frame(frame: &mut Vec<u8>) -> Result<Pass, Fault> {
    const BROKEN: Fault = Fault::protocol("a realm message that the engine can't take");
    if frame.is_empty() || frame.len() > Channel::Realm.max_frame() {
        return Err(Fault::protocol("a realm message of a wrong length"));
    }
    let mut r = Reader { bytes: frame, at: 0 };
    let id = r.u8().ok_or(BROKEN)?;
    let good = match id {
        0x01 | 0x02 | 0x07 | 0x0B | 0x0C | 0x0D | 0x0F | 0x14 | 0x18 => r.skip(4).map(drop),
        0x03 => r.skip(10).map(drop),
        0x04 => r.skip(18).map(drop),
        0x05 => listed_game(&mut r),
        0x06 => {
            let cut = game_info(&mut r).ok_or(BROKEN)?;
            frame.drain(cut);
            Some(())
        }
        0x0A => r.skip(6).map(drop),
        0x10 => r.skip(16).map(drop),
        0x11 => ladder(&mut r),
        0x12 => r.skip(1).and_then(|_| r.text()).map(drop),
        0x17 | 0x19 => heroes(&mut r, id == 0x19),
        0x0E => None, // its name overflows a global of 4 bytes
        _ => return Ok(Pass::Drop),
    };
    good.map(|()| Pass::Hand).ok_or(BROKEN)
}

/// The tokens that end a game list or say that there is no such game: nothing follows them.
fn is_no_game(token: u32) -> bool {
    token >= 0xFFFF_FFFE
}

fn listed_game(r: &mut Reader<'_>) -> Option<()> {
    r.skip(7)?;
    if !is_no_game(r.u32()?) {
        r.text_up_to(31)?;
        r.text_up_to(32)?;
    }
    Some(())
}

/// The bytes to take out: the gateway's game text may have 32 bytes, the engine's buffer has room for 31.
fn game_info(r: &mut Reader<'_>) -> Option<std::ops::Range<usize>> {
    r.skip(2)?;
    let token = r.u32()?;
    r.skip(7)?;
    let players = r.u8()?;
    if is_no_game(token) {
        return Some(0..0);
    }
    if players > 16 {
        return None;
    }
    r.skip(32)?;
    let start = r.at;
    let text = r.text()?;
    let cut = start + fitting(text, 31)..start + text.len();
    for _ in 0..players {
        r.text_up_to(15)?;
    }
    Some(cut)
}

/// The engine's buffer is 8 bytes longer, but those hold a module's handle.
const LADDER_ROOM: usize = 28672;

fn ladder(r: &mut Reader<'_>) -> Option<()> {
    r.skip(1)?;
    let (total, part, offset) = (r.u16()?, r.u16()?, r.u16()?);
    (total <= LADDER_ROOM && part <= r.left() && offset + part <= total).then_some(())
}

/// Each word of the head must fit a byte, or the engine halts; the last one counts the heroes.
fn heroes(r: &mut Reader<'_>, with_time: bool) -> Option<()> {
    let mut count = 0;
    for _ in 0..4 {
        count = r.u16().filter(|&word| word < 256)?;
    }
    for _ in 0..count {
        if with_time {
            r.skip(4)?;
        }
        r.text_up_to(15).filter(|name| !name.is_empty())?;
        r.text().filter(|looks| looks.len() >= LEAST_LOOKS && looks.get(LOOKS_CLASS).is_some_and(|&class| class <= 8))?;
    }
    Some(())
}

/// A frame of the chat server for the engine, `FF id size body`. It may get shorter, with its size made right. Pings,
/// the sign-in and the gateway's own messages must be used before this; here they are dropped.
pub fn bnet_frame(frame: &mut Vec<u8>) -> Result<Pass, Fault> {
    const BROKEN: Fault = Fault::protocol("a chat message that the engine can't take");
    let id = bnet_id(frame).ok_or(Fault::protocol("a chat message of a wrong length"))?;
    let mut r = Reader { bytes: frame, at: BNET_HEADER };
    let good = match id {
        0x0A => (|| {
            r.text_up_to(49)?;
            r.text()?;
            r.text().map(drop)
        })(),
        0x0B => channels(&mut r),
        0x0F => return event(frame).ok_or(BROKEN),
        0x1C => r.skip(4).map(drop),
        0x26 => profile(&mut r),
        0x3E => realm_login(&mut r),
        0x40 => realms(&mut r),
        0x46 => return news(frame).ok_or(BROKEN),
        _ => return Ok(Pass::Drop),
    };
    good.map(|()| Pass::Hand).ok_or(BROKEN)
}

fn bnet_id(frame: &[u8]) -> Option<u8> {
    let &[0xFF, id, low, high, ..] = frame else { return None };
    (usize::from(u16::from_le_bytes([low, high])) == frame.len() && frame.len() <= Channel::Bnet.max_frame()).then_some(id)
}

/// Names, ended by an empty one.
fn channels(r: &mut Reader<'_>) -> Option<()> {
    while !r.text_up_to(255)?.is_empty() {}
    Some(())
}

fn profile(r: &mut Reader<'_>) -> Option<()> {
    let (accounts, keys) = (r.u32()?, r.u32()?);
    r.skip(4)?;
    let texts = u64::from(accounts) * u64::from(keys);
    if texts > 64 {
        return None;
    }
    for _ in 0..texts {
        r.text()?;
    }
    Some(())
}

/// Two numbers alone are a refusal.
fn realm_login(r: &mut Reader<'_>) -> Option<()> {
    match r.left() {
        8 => Some(()),
        0..=0x148 => {
            r.skip(0x48)?;
            r.text().map(drop)
        }
        _ => None,
    }
}

fn realms(r: &mut Reader<'_>) -> Option<()> {
    r.skip(4)?;
    let count = r.u32()?;
    if count > 0x1FF {
        return None;
    }
    for _ in 0..count {
        r.skip(4)?;
        r.text()?;
        r.text()?;
    }
    Some(())
}

fn event(frame: &mut Vec<u8>) -> Option<Pass> {
    const NUMBERS: usize = 24;
    const ROOM: usize = 0x120;
    let mut r = Reader { bytes: frame, at: BNET_HEADER };
    let kind = r.u32()?;
    r.skip(NUMBERS - 4)?;
    let name = r.text()?.len();
    let start = r.at;
    let text = r.text()?;
    if name > 49 {
        return Some(Pass::Drop);
    }
    let shows_hero = matches!(kind, 1 | 2 | 9);
    let text = if shows_hero && !hero_is_readable(text) { text.get(..4)? } else { text };
    // A channel's name goes into 32 bytes, all else into the engine's buffer for one event.
    let most = if kind == 7 { 31 } else { ROOM - NUMBERS - (name + 1) - 1 };
    let end = start + fitting(text, most);
    frame.truncate(end);
    frame.push(0);
    write_size(frame)?;
    Some(Pass::Hand)
}

/// Whether the engine can read what a user shows: another product, no hero, or `PRODrealm,name,looks`.
fn hero_is_readable(text: &[u8]) -> bool {
    let Some((product, hero)) = text.split_first_chunk::<4>() else { return true };
    if !matches!(product, b"VD2D" | b"PX2D" | b"TS2D") || hero.is_empty() {
        return true;
    }
    let mut parts = hero.splitn(3, |&b| b == b',');
    let (Some(realm), Some(name), Some(looks)) = (parts.next(), parts.next(), parts.next()) else { return false };
    realm.len() <= 31
        && name.len() <= 15
        && looks.len() >= LEAST_LOOKS
        && looks.get(LOOKS_CLASS).is_some_and(|class| (1..=7).contains(class))
}

fn news(frame: &mut Vec<u8>) -> Option<Pass> {
    let mut r = Reader { bytes: frame, at: BNET_HEADER };
    let count = r.u8()?;
    r.skip(12)?;
    let mut kept = r.bytes.get(..r.at)?.to_vec();
    for _ in 0..count {
        kept.extend_from_slice(r.skip(4)?);
        let text = r.text()?;
        kept.extend_from_slice(text.get(..fitting(text, 0x3FF))?);
        kept.push(0);
    }
    *frame = kept;
    write_size(frame)?;
    // The handler counts in a signed char.
    Some(if count <= 127 { Pass::Hand } else { Pass::Drop })
}

fn write_size(frame: &mut [u8]) -> Option<()> {
    let size = u16::try_from(frame.len()).ok()?;
    frame.get_mut(2..BNET_HEADER)?.copy_from_slice(&size.to_le_bytes());
    Some(())
}

/// Whether a frame of the engine may go out: `xp_send`'s refusals. `Argument`: not a whole frame of this channel.
/// `Refused`: a message that the library sends itself, or that nobody may send.
pub fn engine_frame(channel: Channel, frame: &[u8]) -> Result<(), CallError> {
    if frame.is_empty() || frame.len() > channel.max_frame() {
        return Err(CallError::Argument);
    }
    let allowed = match channel {
        Channel::Bnet => !matches!(
            bnet_id(frame).ok_or(CallError::Argument)?,
            0x02 | 0x1A | 0x25 | 0x29 | 0x2A | 0x31 | 0x3A | 0x3D | 0x50..=0x5B | 0xE0..
        ),
        Channel::Realm => frame.first().is_some_and(|&id| id < 0xE0),
        Channel::Game => return game_frame(frame),
    };
    if allowed { Ok(()) } else { Err(CallError::Refused) }
}

fn game_frame(frame: &[u8]) -> Result<(), CallError> {
    match frame {
        [0xEC, rest @ ..] => return mod_frame(rest),
        // An own game, a save from the client, an end past 0x69, the administration.
        [0x67 | 0x6C | 0x70 | 0xFF, ..] => return Err(CallError::Refused),
        _ => {}
    }
    match c2s_frame_len(frame) {
        FrameLen::Unsupported => Err(CallError::Refused),
        FrameLen::Complete(n) if n == frame.len() => Ok(()),
        _ => Err(CallError::Argument),
    }
}

/// Behind the id: channel, size, payload. Of the charm page the engine sends only Move (2), 13 bytes long.
fn mod_frame(rest: &[u8]) -> Result<(), CallError> {
    let Some((&[c0, c1, n0, n1], payload)) = rest.split_first_chunk::<{ PAGES_HEADER - 1 }>() else {
        return Err(CallError::Argument);
    };
    if payload.len() > PAGES_MAX_PAYLOAD || usize::from(u16::from_le_bytes([n0, n1])) != payload.len() {
        return Err(CallError::Argument);
    }
    let allowed = match ModChannel::from_local(u16::from_le_bytes([c0, c1])) {
        Some(ModChannel::PlayerPages) => movable(payload),
        Some(ModChannel::DevMenu) => matches!(
            dev_menu::decode_request(payload),
            Ok(req) if !matches!(req, dev_menu::Request::SetStat { .. })
        ),
        Some(ModChannel::VendorRefresh) => vendor_refresh::decode_request(payload).is_some(),
        Some(ModChannel::BeltRefill) => belt_refill::decode_request(payload).is_some(),
        Some(ModChannel::StashSend) => stash_send::parse_request(payload).is_some_and(sendable),
        _ => false,
    };
    if allowed { Ok(()) } else { Err(CallError::Refused) }
}

/// Move: id 2, sequence, the item's guid at byte 6, the target; a synthetic guid names nothing the server knows.
fn movable(payload: &[u8]) -> bool {
    let guid = payload.get(6..10).and_then(|bytes| bytes.try_into().ok()).map(u32::from_le_bytes);
    payload.len() == 13 && payload.starts_with(&[2, 0]) && guid.is_some_and(|guid| !is_synthetic(guid))
}

/// Tab 255 is the materials. A synthetic guid names an item that the server doesn't know.
fn sendable(request: stash_send::Request) -> bool {
    (usize::from(request.tab) < SHARED_PAGES || request.tab == u8::MAX) && !is_synthetic(request.guid)
}

/// Whether a server's message of an optional mod may reach the engine.
pub fn from_mod(channel: ModChannel, payload: &[u8]) -> bool {
    payload.len() <= PAGES_MAX_PAYLOAD
        && match channel {
            ModChannel::DevMenu => dev_menu::decode_reply(payload).is_some(),
            ModChannel::VendorRefresh => vendor_refresh::decode_reply(payload).is_some(),
            ModChannel::BeltRefill => belt_refill::decode_status(payload).is_some(),
            ModChannel::StashSend => stash_send::parse_reply(payload).is_some(),
            ModChannel::WideStates | ModChannel::PlayerPages => false,
        }
}

/// The optional mod that a frame of the engine is addressed to.
pub fn optional_mod(frame: &[u8]) -> Option<ModChannel> {
    let &[0xEC, low, high, ..] = frame else { return None };
    let channel = ModChannel::from_local(u16::from_le_bytes([low, high]))?;
    matches!(channel, ModChannel::DevMenu | ModChannel::VendorRefresh | ModChannel::BeltRefill | ModChannel::StashSend)
        .then_some(channel)
}

#[cfg(test)]
mod stash_tests;
#[cfg(test)]
mod tests;
