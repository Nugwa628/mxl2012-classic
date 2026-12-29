#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Headless realm walks against the stub: 31 standard menu/channel walks plus 3 extra edge cases (34 total)."""

from __future__ import annotations

import argparse
import concurrent.futures as cf
import json
import os
import pathlib
import sys
import time

from PIL import Image, ImageChops, ImageStat

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import runner

SPLASH, SINGLE, MULTI, REALM = (465, 307), (400, 307), (400, 355), (400, 396)
LINK, SAVED, NEXT, BACK = (400, 185), (330, 112), (644, 557), (84, 557)
STUBBY, HEXER, OK, EXIT, NEWCHAR, BOXOK = (170, 150), (350, 220), (690, 555), (98, 555), (117, 490), (400, 322)
CREATE, JOIN, QUIT, GAMENAME, GO, FIRSTGAME, LEAVE = (592, 460), (711, 460), (733, 480), (520, 151), (680, 419), (480, 230), (400, 260)
LOBBYOK, REFUSEDOK = (400, 322), (400, 322)
OWNER = (400, 398)
BROKEN = {"bnet": "ff0a050061", "realm": "0e" + "00" * 5}
PHONE = {"D2_PHONE_MENU": "1"}
REG_640 = "[HKEY_CURRENT_USER\\Software\\Blizzard Entertainment\\Diablo II]\nResolution=dword:00000000\n"


class Walk:
    def __init__(
        self,
        name: str,
        *,
        binary: pathlib.Path,
        mpq_dir: pathlib.Path,
        out_dir: pathlib.Path,
        stub: str = "delay=20 seconds=60",
        env: dict[str, str] | None = None,
        strict: bool = False,
        slow: float = 1.0,
    ) -> None:
        self.name = name
        self.d = out_dir / name
        self.n = 0
        self.bad: list[str] = []
        self.t0 = time.monotonic()
        self.strict = strict
        self.slow = slow
        reg_text = REG_640 if name.endswith("_640") else None
        self.s = runner.RealmSession(
            binary=binary,
            mpq_dir=mpq_dir,
            run_dir=self.d,
            use_ctl=True,
            stub_script=runner._with_strict(stub, strict),
            registry_text=reg_text,
            extra_env=dict(env or {}),
        )
        self.s.start()
        try:
            self.s.reach_title_menu(self.d / "00title.png")
        except BaseException:
            self.s.stop(clean_exit=False)
            raise

    def check(self, good: bool, what: str) -> None:
        if not good:
            self.bad.append(what)

    def click(self, xy: tuple[int, int], wait: float = 1.0) -> None:
        self.s.say(self.s.click_steps(*xy, delay_ms=450))
        time.sleep(0.65 + wait * self.slow)

    def type(self, text: str) -> None:
        self.s.say("+0 type " + text)
        time.sleep(0.3 * self.slow)

    def key(self, k: str, wait: float = 0.7) -> None:
        self.s.say("+0 key " + k)
        time.sleep(wait * self.slow)

    def shot(self, name: str) -> pathlib.Path:
        self.n += 1
        return self.s.shot(self.d / f"{self.n:02d}{name}.png")

    def info(self, ch: str) -> dict[str, int]:
        return self.s.info(ch)

    def active(self) -> bool:
        return self.s.active()

    def script(self, words: str) -> None:
        full = runner._with_strict(words, self.strict)
        self.check(self.s.ctl("script " + full).startswith("OK"), "script " + full)

    def cut(self, ch: str) -> None:
        self.check(self.s.ctl(f"recv {ch} {BROKEN[ch]}").startswith("OK"), "cut " + ch)
        time.sleep(0.5)

    def until(self, fn, what: str, sec: float = 20.0) -> bool:
        end = time.monotonic() + sec * self.slow
        while time.monotonic() < end:
            if fn():
                return True
            time.sleep(0.05)
        self.check(False, "never: " + what)
        return False

    def state(self, ch: str, want: int, what: str, sec: float = 20.0) -> bool:
        return self.until(lambda: self.info(ch).get("state") == want, f"{what}: {ch} state {want}", sec)

    def signin(self, saved: bool = False) -> None:
        self.click(getattr(self, "realm", REALM), 0.5)
        if saved:
            self.click(SAVED, 0.2)
        else:
            self.click(LINK, 0.4)
            time.sleep(0.4)
            self.type("K7M4P2W9")
            self.click(NEXT, 0.2)
        self.state("bnet", 2, "sign-in")

    def chars(self, saved: bool = False) -> None:
        self.signin(saved)
        self.state("realm", 2, "characters")
        time.sleep(0.8 * self.slow)

    def lobby(self, saved: bool = False) -> None:
        self.chars(saved)
        self.click(STUBBY, 0.2)
        self.click(OK, 1.8)

    def create(self, game_name: str = "walk") -> None:
        self.click(CREATE, 0.4)
        self.click(GAMENAME, 0.1)
        self.type(game_name)
        self.click(GO, 0.2)
        self.state("game", 2, "create")
        time.sleep(1.2 * self.slow)

    def leave(self) -> None:
        self.key("Escape")
        self.click(LEAVE, 1.6)

    def title(self, what: str = "title", sec: float = 8.0) -> None:
        self.until(lambda: not self.active(), what + ": the flag is off", sec)
        for ch in ("bnet", "realm", "game"):
            self.check(self.info(ch).get("state") == 0, f"{what}: {ch} closed")

    def again(self) -> None:
        self.script("delay=20 seconds=60")
        self.chars(saved=True)
        self.shot("again")
        self.click(EXIT, 0.8)
        self.title("again")

    def lit(self, box: tuple[int, int, int, int]) -> int:
        im = Image.open(sorted(self.d.glob("[0-9][0-9]*.png"))[-1]).convert("L").resize((800, 600)).crop(box)
        return sum(im.histogram()[60:])

    def mean(self, name: str, box: tuple[int, int, int, int]) -> float:
        im = Image.open(sorted(self.d.glob("[0-9][0-9]" + name + ".png"))[-1]).convert("L").resize((800, 600)).crop(box)
        return ImageStat.Stat(im).mean[0]

    def end(self) -> None:
        self.shot("end")
        rc = self.s.stop()
        self.check(rc == 0, f"exit code {rc}")
        self.bad += self.s.check_clean_log()[:6]


def same(w: Walk, a: str, b: str, box: tuple[int, int, int, int]) -> bool:
    A, B = (Image.open(sorted(w.d.glob("[0-9][0-9]" + n + ".png"))[-1]).convert("RGB").crop(box) for n in (a, b))
    return ImageChops.difference(A, B).getbbox() is None


def offline(w: Walk) -> None:
    before = [w.info(c).get("opened") for c in ("bnet", "realm", "game")]
    w.click(SINGLE, 0.5)
    w.s.say(["+200 move 100 340", "+350 click 100 340", "+800 type Alone", "+1200 click 690 570"])
    w.until(lambda: bool(list(w.d.glob("data/**/Alone.d2s"))), "a single player game", 15)
    time.sleep(1.5 * w.slow)
    w.shot("single")
    w.check(not w.active(), "single player: the flag is off")
    w.leave()
    w.shot("titleagain")
    w.click(MULTI, 0.5)
    w.click(NEXT, 0.5)
    w.shot("wifi")
    w.click(NEXT, 0.8)
    w.shot("wifihost")
    w.check(not w.active(), "Wi-Fi play: the flag is off")
    w.check([w.info(c).get("opened") for c in ("bnet", "realm", "game")] == before, "no channel was opened")
    for c in ("bnet", "realm", "game"):
        w.check(w.info(c).get("state") == 0, f"offline: {c} is closed")


def boxed(w: Walk, what: str, xy: tuple[int, int] | None = None) -> None:
    w.shot(what)
    w.title(what)
    w.click(xy or BOXOK, 0.4)
    w.shot("closed")
    w.again()


def said_at_chars(w: Walk, what: str) -> None:
    w.shot(what)
    w.check(w.lit((40, 180, 560, 270)) > 300, "words in the list")
    w.check(w.lit((40, 225, 560, 290)) < 400, "the engine's long text about ports")
    w.click(EXIT, 0.8)
    w.shot("title")
    w.title(what)
    w.again()


def to_lobby_again(w: Walk) -> None:
    w.state("realm", 2, "the characters again")
    time.sleep(0.8 * w.slow)
    w.shot("chars")
    w.click(STUBBY, 0.2)
    w.click(OK, 1.8)
    w.shot("lobbyagain")
    w.create()
    w.shot("game")
    w.leave()
    w.state("realm", 2, "the lobby after the game")
    w.click(QUIT, 1.2)
    w.click(EXIT, 0.8)
    w.title()


def press_go(w: Walk, how: str) -> None:
    if how == "create":
        w.click(CREATE, 0.4)
        w.click(GAMENAME, 0.1)
        w.type("walk")
        w.click(GO, 1.0)
    else:
        w.click(JOIN, 1.0)
        w.click(FIRSTGAME, 0.6)
        w.click(GO, 1.0)


def refused(w: Walk, how: str, answer: str) -> None:
    w.lobby()
    w.script("delay=20 seconds=60 " + answer)
    press_go(w, how)
    w.shot("refused")
    w.check(w.info("game").get("state") == 0, "no game")
    w.script("delay=20 seconds=60")
    w.click(REFUSEDOK, 0.5)
    w.shot("closed")
    w.create()
    w.shot("game")
    w.leave()
    w.state("realm", 2, "the lobby")
    w.click(QUIT, 1.2)
    w.click(EXIT, 0.8)
    w.title()


def unanswered(w: Walk, how: str) -> None:
    w.lobby()
    if how == "join":
        w.click(JOIN, 1.0)
        w.click(FIRSTGAME, 0.6)
        w.script("delay=20 seconds=60 stall=1")
        w.click(GO, 1.0)
    else:
        w.script("delay=20 seconds=60 stall=1")
        press_go(w, how)
    w.shot("waiting")
    w.cut("realm")
    w.script("delay=20 seconds=60")
    time.sleep(1.0)
    w.shot("after")
    w.click(LOBBYOK, 1.5)
    to_lobby_again(w)


# ---- 31 standard menu and channel walk cases ----

def exit_offline(w: Walk) -> None:
    w.chars()
    w.click(EXIT, 0.8)
    w.shot("title")
    w.title()
    offline(w)


def chooser_back(w: Walk) -> None:
    w.click(REALM, 0.5)
    w.check(w.active(), "the flag is on")
    w.click(BACK, 0.5)
    w.title()
    offline(w)


def round_trip(w: Walk) -> None:
    w.lobby()
    w.shot("lobby")
    w.create()
    w.shot("game")
    w.check(w.info("realm").get("state") == 0, "REALM is closed in the game")
    w.leave()
    w.state("realm", 2, "back in the lobby")
    w.shot("lobby")
    w.click(JOIN, 1.0)
    w.click(FIRSTGAME, 0.6)
    w.click(GO, 0.2)
    w.state("game", 2, "join")
    time.sleep(1.2 * w.slow)
    w.shot("joined")
    w.leave()
    w.state("realm", 2, "back again")
    w.click(QUIT, 1.2)
    w.shot("chars")
    w.click(EXIT, 0.8)
    w.shot("title")
    w.title()
    w.again()


def bnet_ends_in_game(w: Walk) -> None:
    w.lobby()
    w.create()
    w.cut("bnet")
    w.check(w.info("game").get("state") == 2, "the game goes on")
    w.shot("game")
    w.leave()
    w.shot("title")
    w.title()
    w.click(BOXOK, 0.3)
    w.again()


def bnet_lost_in_game(w: Walk) -> None:
    w.script("delay=20 seconds=60 drop_bnet=14000:LOST")
    w.lobby()
    w.create()
    w.state("bnet", 3, "lost", 20)
    w.check(w.info("game").get("state") == 2, "the game goes on")
    w.leave()
    w.shot("title")
    w.title()
    w.click(BOXOK, 0.3)
    w.again()


def world_ends(w: Walk) -> None:
    w.script("delay=20 seconds=4")
    w.lobby()
    w.create()
    w.state("game", 3, "the end", 12)
    time.sleep(0.8)
    w.shot("box")
    w.key("Return", 2.0)
    w.shot("after")
    w.state("realm", 2, "the lobby")
    w.click(QUIT, 1.0)
    w.click(EXIT, 0.8)
    w.title()
    w.again()


def bnet_ends_at_chars(w: Walk) -> None:
    w.chars()
    w.cut("bnet")
    w.shot("chars")
    w.click(STUBBY, 0.2)
    w.click(OK, 1.2)
    w.shot("after")
    w.title()
    w.click(BOXOK, 0.3)
    w.again()


def realm_ends_at_chars(w: Walk) -> None:
    w.chars()
    w.cut("realm")
    w.shot("chars")
    w.click(STUBBY, 0.2)
    w.click(OK, 1.8)
    w.shot("after")
    w.check(w.lit((275, 215, 525, 280)) > 1000, "the realm's words")
    w.click(BOXOK, 1.0)
    to_lobby_again(w)


def bnet_ends_in_lobby(w: Walk) -> None:
    w.lobby()
    w.cut("bnet")
    time.sleep(1.0)
    boxed(w, "after")


def bnet_closed_in_lobby(w: Walk) -> None:
    w.script("delay=20 seconds=60 drop_bnet=9000:CLOSED")
    w.lobby()
    w.shot("lobby")
    w.state("bnet", 3, "closed")
    time.sleep(1.0)
    boxed(w, "after")


def bnet_lost_in_lobby(w: Walk) -> None:
    w.script("delay=20 seconds=60 drop_bnet=9000:LOST")
    w.lobby()
    w.shot("lobby")
    w.state("bnet", 3, "lost")
    time.sleep(1.0)
    boxed(w, "after")


def bnet_ends_before_list(w: Walk) -> None:
    w.script("delay=20 seconds=60 drop_bnet=800:LOST stall=1")
    w.signin()
    time.sleep(6.0)
    boxed(w, "after")


def realm_ends_in_lobby(w: Walk) -> None:
    w.lobby()
    w.cut("realm")
    time.sleep(1.0)
    w.shot("after")
    w.click(LOBBYOK, 1.5)
    to_lobby_again(w)


def create_refused(w: Walk) -> None:
    refused(w, "create", "mcp03=0x1f")


def join_refused(w: Walk) -> None:
    refused(w, "join", "mcp04=0x2b")


def create_unanswered(w: Walk) -> None:
    unanswered(w, "create")


def join_unanswered(w: Walk) -> None:
    unanswered(w, "join")


def join_timeout(w: Walk) -> None:
    w.lobby()
    w.click(JOIN, 1.0)
    w.click(FIRSTGAME, 0.6)
    w.script("delay=20 seconds=60 stall=1")
    w.click(GO, 1.0)
    w.shot("waiting")
    time.sleep(31.0)
    w.shot("after")
    w.check(w.info("realm").get("state") == 2, "REALM is still open")
    w.script("delay=20 seconds=60")
    w.click(REFUSEDOK, 0.5)
    w.shot("closed")
    w.create()
    w.shot("game")
    w.leave()
    w.state("realm", 2, "the lobby")
    w.click(QUIT, 1.2)
    w.click(EXIT, 0.8)
    w.title()


def bnet_ends_in_profile(w: Walk) -> None:
    w.lobby()
    w.click((75, 460), 1.5)
    w.shot("chat")
    w.script("delay=20 seconds=60 stall=1")
    w.s.say(["+0 move 70 540", "+450 down 70 540 right", "+100 up 70 540 right"])
    time.sleep(1.6)
    w.shot("waiting")
    w.check(not same(w, "chat", "waiting", (270, 170, 530, 330)), "the window of the profile waits")
    w.cut("bnet")
    w.script("delay=20 seconds=60")
    time.sleep(1.0)
    boxed(w, "after")


def realm_ends_loading(w: Walk) -> None:
    w.script("delay=1500 seconds=60")
    w.signin()
    w.state("realm", 1, "opening")
    w.script("delay=1500 seconds=60 stall=1")
    w.state("realm", 2, "open")
    time.sleep(0.3)
    w.check(w.s.ctl("recv realm 0100000000").startswith("OK"), "the start answer")
    time.sleep(1.0)
    w.shot("loading")
    w.check(w.active(), "the list loads")
    w.cut("realm")
    time.sleep(1.0)
    said_at_chars(w, "after")


def realm_refused(w: Walk) -> None:
    w.script("delay=20 realm=UNAVAILABLE")
    w.signin()
    time.sleep(1.5)
    said_at_chars(w, "after")


def realm_hangs(w: Walk) -> None:
    w.script("delay=20 hang=realm limit=3000")
    w.signin()
    time.sleep(4.5)
    said_at_chars(w, "after")


def hero_refused(w: Walk) -> None:
    w.script("delay=20 seconds=60 mcp07=0x46")
    w.chars()
    w.click(STUBBY, 0.2)
    w.click(OK, 1.8)
    w.shot("after")
    w.check(w.lit((275, 215, 525, 280)) > 1000, "the realm's words")
    w.script("delay=20 seconds=60")
    w.click(BOXOK, 1.0)
    to_lobby_again(w)


def panel_after_chars(w: Walk) -> None:
    w.lobby()
    w.shot("one")
    w.click(QUIT, 1.5)
    w.state("realm", 2, "characters")
    for n in range(3):
        w.check(w.s.ctl("recv realm 12%02x%s00" % (n + 1, b"Stray news".hex())).startswith("OK"), "news")
    time.sleep(1.0)
    w.shot("chars")
    w.click(STUBBY, 0.2)
    w.click(OK, 1.8)
    w.shot("two")
    w.check(same(w, "one", "two", (480, 80, 780, 240)), "the panel is the first one")
    w.click(QUIT, 1.2)
    w.click(EXIT, 0.8)
    w.title()


def owner_hint(w: Walk) -> None:
    w.click(REALM, 0.5)
    w.click((400, 350), 0.6)
    w.shot("owner")
    im = Image.open(sorted(w.d.glob("*owner.png"))[-1]).convert("L")
    W, H = im.size
    for x in (0, W * 46 // 800, W * 742 // 800):
        b = im.crop((x, H * 140 // 600, x + W * 12 // 800, H * 228 // 600))
        w.check(b.getextrema()[1] < 170, f"text beside the box at x {x}, {b.getextrema()}")
    w.click(BACK, 0.6)
    w.click(BACK, 0.6)
    w.title()


def owner_hint_640(w: Walk) -> None:
    w.check("Resolution=dword:00000000" in w.s.registry_path.read_text(encoding="ascii"), "the small resolution is kept")
    owner_hint(w)


def warlock(w: Walk) -> None:
    w.chars()
    w.click(HEXER, 0.3)
    w.click(OK, 1.0)
    w.shot("box")
    w.check(w.info("realm").get("state") == 2, "still at the characters")
    w.click(BOXOK, 0.4)
    w.shot("closed")
    w.s.say("+0 key Return")
    time.sleep(1.0)
    w.shot("return")
    w.click(BOXOK, 0.6)
    w.shot("one")
    w.check(
        abs(w.mean("closed", (600, 200, 790, 540)) - w.mean("one", (600, 200, 790, 540)))
        < 4
        < w.mean("closed", (600, 200, 790, 540)) - w.mean("return", (600, 200, 790, 540)),
        "one click closes the box",
    )
    w.click(EXIT, 0.8)
    w.title()


def phone_twice(w: Walk) -> None:
    for n in range(2):
        w.chars(saved=n > 0)
        w.shot("chars")
        w.click(EXIT, 0.8)
        w.title()
        w.click(REALM, 0.6)
        w.shot("chooser")
        w.check(w.active(), "the chooser once more")
        w.click(BACK, 0.6)
        w.title()


def unknown_device(w: Walk) -> None:
    w.chars()
    w.click(EXIT, 0.8)
    w.title()
    for r in ("UNKNOWN_DEVICE", "NO_SAVED_LOGIN"):
        w.script("delay=20 sign_in=" + r)
        w.click(REALM, 0.6)
        w.shot("chooser")
        w.click(SAVED, 1.0)
        w.shot("refused")
        n = w.info("bnet").get("opened")
        w.click(NEXT, 1.0)
        w.shot("after")
        w.check(w.info("bnet").get("opened") == n, r + ": the refused login is not sent again")
        w.check(same(w, "chooser", "after", (24, 160, 360, 350)), r + ": the chooser is shown")
        w.click(BACK, 0.6)
        w.title()


def old_reason(w: Walk) -> None:
    w.script("delay=20 sign_in=BAD_CODE")
    w.click(REALM, 0.5)
    w.click(LINK, 0.4)
    w.type("K7M4P2W9")
    w.click(NEXT, 1.0)
    w.shot("badcode")
    w.click(BACK, 0.6)
    w.click(BACK, 0.6)
    w.shot("chooser")
    w.click(OWNER, 0.6)
    w.shot("owner")
    w.click((225, 374), 0.8)
    w.shot("nofile")
    w.check(not same(w, "badcode", "nofile", (150, 250, 650, 340)), "the missing file is not reported as a bad code")
    w.click(BACK, 0.6)
    w.click(BACK, 0.6)
    w.click(BACK, 0.6)
    w.title()


def warlock_select(w: Walk) -> None:
    w.chars()
    w.shot("enter")
    for k in ("Right", "Down", "Up", "Left", "Right"):
        w.key(k, 0.5)
        w.shot(k)
    w.click(HEXER, 0.5)
    w.shot("click")
    w.click(OK, 0.8)
    w.shot("ok")
    w.click(BOXOK, 0.4)
    w.shot("closed")
    w.click(EXIT, 0.8)
    w.title()


# ---- 3 new cases added for runner2.md ----

def realm_silent_loading_exit(w: Walk) -> None:
    """REALM open but silent while the character list loads, then EXIT must lead to a working title."""
    w.script("delay=1500 seconds=60")
    w.signin()
    w.state("realm", 1, "opening")
    w.script("delay=1500 seconds=60 stall=1")
    w.state("realm", 2, "open")
    time.sleep(0.3)
    w.check(w.s.ctl("recv realm 0100000000").startswith("OK"), "the start answer")
    time.sleep(1.0)
    w.shot("loading")
    w.check(w.active(), "the list loads")
    w.check(w.info("realm").get("state") == 2, "REALM stays open and silent")
    w.click(EXIT, 0.8)
    w.shot("title")
    w.title("silent_loading_exit")
    w.again()


def game_ends_join_wait(w: Walk) -> None:
    """A game channel that ends during the 30-second join wait exits cleanly without waiting 30s."""
    w.lobby()
    w.script("delay=800 seconds=60")
    w.click(CREATE, 0.4)
    w.click(GAMENAME, 0.1)
    w.type("walk")
    w.s.say(w.s.click_steps(*GO, delay_ms=450))
    if w.state("game", 1, "game opening", 12):
        w.script("delay=20 seconds=60 stall=1 drop_game=1500:LOST")
    w.state("game", 2, "game open in join wait", 10)
    w.check(w.info("realm").get("state") == 0, "REALM closed while entering game")
    t_wait0 = time.monotonic()
    w.until(lambda: w.info("game").get("state") != 2, "game ends during 30s join wait", 12)
    dt = time.monotonic() - t_wait0
    w.check(dt < 12.0, f"ended in {dt:.1f}s (must not wait 30s)")
    w.script("delay=20 seconds=60")
    time.sleep(1.0)
    w.shot("after_join_wait_end")
    if w.info("realm").get("state") != 2:
        w.key("Return", 1.5)
        w.shot("after_return")
    w.state("realm", 2, "lobby after join-wait end", 15)
    w.check("Realm: the game ends, reason 4" in w.s.read_log(), "LOST reason logged")
    w.create("walk2")
    w.shot("good_game")
    w.leave()
    w.state("realm", 2, "lobby after good game")
    w.click(QUIT, 1.2)
    w.click(EXIT, 0.8)
    w.title("game_ends_join_wait")


def two_ends_then_game(w: Walk) -> None:
    """Two ends one after the other in one process, then a second sign-in and a good game."""
    w.lobby()
    w.cut("realm")
    time.sleep(1.0)
    w.shot("end1_realm_lobby")
    w.click(LOBBYOK, 1.5)
    w.state("realm", 2, "chars after end 1")
    time.sleep(0.8 * w.slow)
    w.cut("bnet")
    w.shot("end2_bnet_chars")
    w.click(STUBBY, 0.2)
    w.click(OK, 1.2)
    w.shot("end2_title_box")
    w.title("after_two_ends")
    w.click(BOXOK, 0.4)
    w.shot("end2_closed")
    w.lobby(saved=True)
    w.shot("second_signin_lobby")
    w.create()
    w.shot("good_game")
    w.check(w.info("game").get("state") == 2, "good game open after two ends")
    w.check(w.info("realm").get("state") == 0, "REALM closed in good game")
    w.leave()
    w.state("realm", 2, "lobby after good game")
    w.click(QUIT, 1.2)
    w.click(EXIT, 0.8)
    w.title("two_ends_then_game")


MORE: dict[str, dict] = {
    "phone_twice": {"env": PHONE},
    "old_reason": {"env": PHONE},
}

CASES = {
    f.__name__: f
    for f in (
        exit_offline, chooser_back, round_trip, bnet_ends_in_game, bnet_lost_in_game, world_ends,
        bnet_ends_at_chars, realm_ends_at_chars, bnet_ends_in_lobby, bnet_closed_in_lobby,
        bnet_lost_in_lobby, bnet_ends_before_list, realm_ends_in_lobby, create_refused, join_refused,
        create_unanswered, join_unanswered, join_timeout, bnet_ends_in_profile,
        realm_ends_loading, realm_refused, realm_hangs,
        hero_refused, panel_after_chars, owner_hint, owner_hint_640, warlock, phone_twice,
        unknown_device, old_reason, warlock_select,
        realm_silent_loading_exit, game_ends_join_wait, two_ends_then_game,
    )
}


def run_one(
    name: str,
    *,
    binary: pathlib.Path,
    mpq_dir: pathlib.Path,
    out_dir: pathlib.Path,
    strict: bool = False,
    slow: float = 1.0,
) -> dict:
    w: Walk | None = None
    t0 = time.monotonic()
    try:
        w = Walk(name, binary=binary, mpq_dir=mpq_dir, out_dir=out_dir, strict=strict, slow=slow, **MORE.get(name, {}))
        CASES[name](w)
        w.end()
    except Exception as exc:
        if w is None:
            return {"case": name, "ok": False, "elapsed_s": round(time.monotonic() - t0, 2), "faults": [repr(exc)[:300]]}
        w.bad.append(repr(exc)[:300])
        w.bad += w.s.check_clean_log()[:6]
        w.s.stop(clean_exit=False)
    elapsed = round(time.monotonic() - w.t0, 2)
    return {"case": name, "ok": not w.bad, "elapsed_s": elapsed, "faults": w.bad}


def run_walks(
    *,
    binary: pathlib.Path,
    mpq_dir: pathlib.Path,
    out_dir: pathlib.Path,
    names: list[str] | None = None,
    workers: int = 2,
    strict: bool = False,
    slow: float = 1.0,
    gate: bool = False,
    engine_sha: str = "",
) -> dict:
    runner._install_signal_cleanup()
    t0 = time.monotonic()
    selected = names or list(CASES)
    for n in selected:
        if n not in CASES:
            raise ValueError(f"Unknown walk case: {n}")
    j = runner.max_parallel_games(binary, workers)
    results: list[dict] = []
    bad = 0
    with cf.ThreadPoolExecutor(max_workers=j) as ex:
        futs = {
            ex.submit(run_one, n, binary=binary, mpq_dir=mpq_dir, out_dir=out_dir, strict=strict, slow=slow): n
            for n in selected
        }
        ordered: dict[str, dict] = {}
        for fut in cf.as_completed(futs):
            rec = fut.result()
            ordered[rec["case"]] = rec
            bad += not rec["ok"]
            print(
                "FAIL" if not rec["ok"] else "ok  ",
                rec["case"],
                f"{rec['elapsed_s']:.1f}s",
                *(["\n     " + x for x in rec["faults"]]),
                flush=True,
            )
    results = [ordered[n] for n in selected]
    print(f"{len(selected) - bad} of {len(selected)} walks good", flush=True)
    return {
        "ok": bad == 0,
        "gate": gate,
        "engine_sha": engine_sha,
        "strict": strict,
        "workers": j,
        "total": len(selected),
        "passed": len(selected) - bad,
        "failed": bad,
        "elapsed_s": round(time.monotonic() - t0, 2),
        "cases": results,
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Run realm hooks headless walk cases.")
    ap.add_argument("--bin", type=pathlib.Path, required=True)
    ap.add_argument("--mpq", type=pathlib.Path, required=True)
    ap.add_argument("--out", type=pathlib.Path, required=True)
    ap.add_argument("-j", "--workers", type=int, default=2)
    ap.add_argument("--strict", action="store_true")
    ap.add_argument("--slow", type=float, default=float(os.environ.get("SLOW", "1")))
    ap.add_argument("cases", nargs="*")
    ns = ap.parse_args(argv)
    ns.out.mkdir(parents=True, exist_ok=True)
    res = run_walks(
        binary=ns.bin,
        mpq_dir=ns.mpq,
        out_dir=ns.out,
        names=ns.cases or None,
        workers=ns.workers,
        strict=ns.strict,
        slow=ns.slow,
    )
    (ns.out / "result.json").write_text(json.dumps(res, indent=2), encoding="utf-8")
    return 0 if res["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
