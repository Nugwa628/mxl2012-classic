# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reads the game's pictures: what screen it is, and whether a message came, stayed and went at a click or key."""

from __future__ import annotations

import pathlib
import time

from PIL import Image, ImageChops

# Where the words of a message stand on the 800x600 screens.
SIGNIN_WORDS = (40, 115, 760, 520)
LIST_WORDS = (40, 175, 560, 270)
LOBBY_WORDS = (430, 130, 780, 300)
SMALL_BOX = (272, 184, 524, 340)
GAME_BOX = (146, 174, 648, 418)
# The buttons and the hero, which every picture of the lobby has.
LOBBY_FOOT = (0, 450, 800, 600)

CHANGED_PIXELS = 1000
STILL_PIXELS = 300
WORDS_PIXELS = 300
LIST_PIXELS = 550  # "CONNECTING..." on the empty list has 363, the messages have 750 and more


def _image_sig(path: pathlib.Path) -> bytes:
    with Image.open(path) as im:
        return im.convert("RGB").resize((64, 48)).tobytes()


def _signature_diff(a: bytes, b: bytes) -> float:
    return sum(1 for x, y in zip(a, b) if abs(x - y) > 12) / len(a)


def image_diff_ratio(path_a: pathlib.Path, path_b: pathlib.Path) -> float:
    return _signature_diff(_image_sig(path_a), _image_sig(path_b))


def _region(path: pathlib.Path, box: tuple[int, int, int, int]) -> Image.Image:
    with Image.open(path) as im:
        rgb = im.convert("RGB")
    return (rgb if rgb.size == (800, 600) else rgb.resize((800, 600))).crop(box)


def changed_pixels(path_a: pathlib.Path, path_b: pathlib.Path, box: tuple[int, int, int, int]) -> int:
    diff = ImageChops.difference(_region(path_a, box), _region(path_b, box)).convert("L")
    return sum(diff.histogram()[16:])


def lit_pixels(path: pathlib.Path, box: tuple[int, int, int, int]) -> int:
    return sum(_region(path, box).convert("L").histogram()[60:])


def is_ingame_hud(path: pathlib.Path) -> bool:
    """Detects live in-game HUD from red life orb and blue mana orb."""
    with Image.open(path) as im:
        rgb = im.convert("RGB")
        w, h = rgb.size
        if w < 640 or h < 480:
            return False
        lr, _, lb = rgb.getpixel((int(w * 68 / 800), int(h * 530 / 600)))
        mr, _, mb = rgb.getpixel((int(w * 732 / 800), int(h * 530 / 600)))
        return (lr >= 55 and lr > lb + 30) and (mb >= 55 and mb > mr + 30)


def is_esc_menu(path: pathlib.Path) -> bool:
    with Image.open(path) as im:
        rgb = im.convert("RGB")
        w, h = rgb.size
        line = rgb.crop((w * 200 // 800, h * 285 // 600, w * 600 // 800, h * 335 // 600))
        px = line.tobytes()
        gold = sum(1 for r, g, b in zip(px[0::3], px[1::3], px[2::3]) if r > 110 and g > 85 and r > b + 30)
        return gold / (line.width * line.height) > 0.025


def message_faults(
    sess,
    before: pathlib.Path,
    picture: pathlib.Path,
    box: tuple[int, int, int, int],
    dismiss: tuple[int, int] | str,
    *,
    stay_s: float = 1.2,
    after_s: float = 0.9,
    min_words: int = WORDS_PIXELS,
) -> list[str]:
    """Wants words in box that were not there in before, stay while nothing is pressed, and go at the click or key."""
    held, after = (picture.with_name(f"_{which}.bmp") for which in ("held", "after"))
    if not isinstance(dismiss, str):
        sess.say(f"+0 move {dismiss[0]} {dismiss[1]}")
        time.sleep(0.2)
    shown = sess.shot(picture)
    time.sleep(stay_s)
    sess.shot(held, as_png=False)
    if isinstance(dismiss, str):
        sess.say(f"+0 key {dismiss}")
        time.sleep(after_s)
    else:
        sess.click(dismiss, after_s, delay_ms=0)
    sess.shot(after, as_png=False)

    faults: list[str] = []
    came, moved, went = (changed_pixels(a, b, box) for a, b in ((before, shown), (shown, held), (held, after)))
    words = lit_pixels(shown, box)
    if came < CHANGED_PIXELS:
        faults.append(f"no message came: {came} pixels differ from the screen before")
    if words < min_words:
        faults.append(f"no words on the screen: {words} bright pixels")
    if moved > STILL_PIXELS:
        faults.append(f"the message did not stay: {moved} pixels changed without a key or click")
    if went < CHANGED_PIXELS:
        faults.append(f"the message did not go at {dismiss}: {went} pixels changed")
    return faults
