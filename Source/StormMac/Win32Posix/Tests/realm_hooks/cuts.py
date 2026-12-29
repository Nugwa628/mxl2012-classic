# SPDX-License-Identifier: AGPL-3.0-or-later
"""Ends, refuses or silences a channel in every phase of a realm visit, and wants the right reason and its message each time."""

from __future__ import annotations

import pathlib
import re
import time

import phases as phases_mod
import runner
from screens import GAME_BOX, LIST_PIXELS, LIST_WORDS, LOBBY_WORDS, SIGNIN_WORDS, SMALL_BOX, STILL_PIXELS, WORDS_PIXELS, changed_pixels, message_faults

BASE = "delay=20 seconds=60"
# Longer than the way from a channel's opening to the button that sends the question.
QUESTION_DROP_MS = 16000
SMALL_BOX_OK = runner.BOX_OK_XY
# The game's lobby writes its news over every text once in 15 seconds.
NEWS_S = 15.0


def ended_reasons(channel: str, text: str) -> list[int]:
    return [int(n) for n in re.findall(rf"stub: {channel} ended, reason (\d+)", text)]


def reason_faults(channel: str, reasons: list[int], expected: int) -> list[str]:
    if reasons and set(reasons) == {expected}:
        return []
    return [f"{channel}: expected the end with reason {expected}, got {reasons or 'no end'}"]


class StubLog:
    """What the library logs from now on. The engine takes lines into its own log, the control command takes the others."""

    def __init__(self, sess: runner.RealmSession) -> None:
        self.sess = sess
        sess.ctl("logs")
        self.start = sess.log_size()
        self.taken = ""

    def reasons(self, channel: str) -> list[int]:
        self.taken += self.sess.ctl("logs") + "\n"
        return ended_reasons(channel, self.sess.read_log(self.start) + self.taken)

    def wait_end(self, channel: str, expected: int, timeout: float) -> list[str]:
        deadline = time.monotonic() + timeout
        while not (got := self.reasons(channel)) and time.monotonic() < deadline:
            time.sleep(0.05)
        return reason_faults(channel, got, expected)


class CutRun:
    """One process that goes through the cases one after the other."""

    def __init__(self, sess: runner.RealmSession, out_dir: pathlib.Path, strict: bool) -> None:
        self.sess = sess
        self.out = out_dir
        self.play = runner._with_strict(BASE, strict)
        self.strict = strict
        self.in_lobby = False
        self.games = 0
        self.faults: list[str] = []
        self.before = out_dir / "_before.bmp"
        self.picture = out_dir / "none.png"

    # ---- ways through the menus ----

    def to_title(self) -> None:
        if self.in_lobby:
            self.in_lobby = False
            runner._lobby_exit_to_title(self.sess)
        elif self.sess.active() and not ensure_at_title(self.sess):
            raise RuntimeError("no way back to the title")

    def sign_in(self, script: str = BASE) -> None:
        self.to_title()
        for f in self.sess.xplay_dir.glob("*"):
            if f.is_file():
                f.unlink()
        self.sess.script(BASE)
        self.sess.click(runner.TITLE_ONLINE_REALM_XY, 0.5)
        if not self.sess.active():
            raise RuntimeError("ONLINE REALM did not open")
        self.sess.script(script)
        self.sess.click(runner.REALM_CHOOSER_LINK_XY, 0.8)
        self.sess.say("+0 type K7M4P2W9")
        time.sleep(0.4)
        self.shoot_before()
        self.sess.click(runner.REALM_NEXT_XY, 0.2)

    def to_chars(self, script: str = BASE) -> None:
        self.sign_in(script)
        self.sess.wait_channel_state("bnet", 2)
        self.sess.wait_channel_state("realm", 2)
        time.sleep(0.8)

    def to_lobby(self, script: str = BASE, *, fresh: bool = False) -> None:
        if self.in_lobby and not fresh:
            self.sess.wait_channel_state("realm", 2, timeout=5.0)
            return
        self.to_chars(script)
        runner._chars_to_lobby(self.sess)
        self.in_lobby = True

    def ask_for_game(self, how: str) -> None:
        """Everything up to the button that sends CREATE or JOIN."""
        self.games += 1
        if how == "create_game":
            self.sess.click(runner.LOBBY_CREATE_XY, 0.4)
            self.sess.click(runner.LOBBY_GAMENAME_XY, 0.1)
            self.sess.say(f"+0 type cut{self.games}")
            time.sleep(0.3)
        else:
            self.sess.click(runner.LOBBY_JOIN_XY, 1.0)
            self.sess.click(runner.LOBBY_FIRSTGAME_XY, 0.6)

    def play_game(self, script: str) -> None:
        self.to_lobby()
        self.sess.script(runner._with_strict(script, self.strict))
        self.games += 1
        runner._lobby_enter_game(self.sess, mode="create", game_name=f"cut{self.games}")
        self.before = runner.wait_game_hud(self.sess, self.out / "_before.bmp")

    # ---- what a case wants ----

    def shoot_before(self) -> None:
        self.before = self.sess.shot(self.out / "_before.bmp", as_png=False)

    def message(self, box: tuple[int, int, int, int], dismiss: tuple[int, int] | str) -> None:
        least = LIST_PIXELS if box == LIST_WORDS else WORDS_PIXELS
        self.faults += message_faults(self.sess, self.before, self.picture, box, dismiss, min_words=least)

    def refusal(self) -> None:
        self.message(LOBBY_WORDS, runner.LOBBY_CREATE_XY)
        if changed_pixels(self.out / "_news.bmp", self.picture, LOBBY_WORDS) <= STILL_PIXELS:
            self.faults.append("the lobby's news stands where the refusal belongs")

    def opened(self, channel: str) -> int:
        return self.sess.info(channel)["opened"]

    def wait_sent(self, channel: str, message: str, before: int, timeout: float = 6.0) -> None:
        deadline = time.monotonic() + timeout
        while self.sess.sent(channel, message) <= before:
            if time.monotonic() > deadline:
                raise TimeoutError(f"message {message} was never sent on {channel}")
            time.sleep(0.03)

    def title_from_chars(self) -> None:
        self.sess.wait_channel_state("realm", 2, timeout=15.0)
        time.sleep(0.8)
        self.sess.click(runner.CHAR_EXIT_XY, 0.8)
        self.want_title()

    def want_title(self) -> None:
        if not self.sess.wait_inactive(timeout=8.0):
            self.faults.append("the title was not reached")

    def ask(self, how: str) -> None:
        """Presses the button and wants CREATE or JOIN to be sent."""
        question = "03" if how == "create_game" else "04"
        asked = self.sess.sent("realm", question)
        self.sess.click(runner.LOBBY_GO_XY, 0.1)
        self.wait_sent("realm", question, asked)

    def refusal_until_news(self, how: str) -> None:
        """A first refusal, until the news takes its place: the next one then has the whole time for itself."""
        self.ask_for_game(how)
        self.ask(how)
        time.sleep(1.0)
        first = self.sess.shot(self.out / "_first.bmp", as_png=False)
        deadline = time.monotonic() + NEWS_S + 3.0
        while changed_pixels(first, self.sess.shot(self.out / "_news.bmp", as_png=False), LOBBY_WORDS) <= STILL_PIXELS:
            if time.monotonic() > deadline:
                raise TimeoutError("the lobby's news never came")
            time.sleep(0.2)

    def good_game(self) -> None:
        self.play_game(BASE)
        runner._leave_game_to_lobby(self.sess)

    # ---- the phases ----

    def signing_in(self, case: phases_mod.CutCase, code: int, log: StubLog) -> None:
        self.sign_in(case.stub_script)
        self.faults += log.wait_end(case.channel, code, case.timeout_s)
        time.sleep(1.2)
        if case.channel == "realm":
            self.message(LIST_WORDS, runner.CHAR_EXIT_XY)
        elif self.sess.active():
            self.message(SIGNIN_WORDS, runner.REALM_BACK_XY)
            return_to_title(self.sess)
        else:
            self.message(SMALL_BOX, SMALL_BOX_OK)
        self.want_title()

    def at_characters(self, case: phases_mod.CutCase, code: int, log: StubLog) -> None:
        self.to_chars(case.stub_script)
        self.shoot_before()
        if self.sess.info(case.channel).get("state") != 2:
            self.faults.append(f"{case.channel} ended before the characters were there")
        if case.kind == "drop":
            self.faults += log.wait_end(case.channel, code, case.timeout_s)
            self.sess.script(BASE)
            time.sleep(0.5)
        asked, opened = self.sess.sent("realm", "07"), self.opened("realm")
        self.sess.click(runner.CHAR_STUBBY_XY, 0.2)
        self.sess.click(runner.CHAR_OK_XY, 1.5)
        if case.kind == "drop" and case.channel == "realm":
            self.realm_opens_again(opened)
            return
        if case.kind == "refusal":
            self.wait_sent("realm", "07", asked)
            if (got := log.reasons("realm")) or self.sess.info("realm").get("state") != 2:
                self.faults.append(f"REALM ended at a refusal: {got}")
        self.sess.script(BASE)
        self.message(SMALL_BOX, SMALL_BOX_OK)
        if case.channel == "bnet":
            self.want_title()
        else:
            self.title_from_chars()

    def realm_opens_again(self, opened: int) -> None:
        """The game opens REALM anew when a hero is chosen, without a message, and then everything must work."""
        self.sess.wait_channel_state("realm", 2, timeout=9.0)
        if self.opened("realm") != opened + 1:
            self.faults.append(f"REALM was opened {self.opened('realm') - opened} times for the hero")
        self.sess.shot(self.picture)
        self.in_lobby = True
        self.good_game()

    def asking_for_game(self, case: phases_mod.CutCase, code: int, log: StubLog) -> None:
        drop = case.kind == "drop"
        self.to_lobby(case.stub_script if drop else BASE, fresh=drop)
        games = self.opened("game")
        if not drop:
            self.sess.script(case.stub_script)
            self.refusal_until_news(case.phase)
        self.ask_for_game(case.phase)
        self.shoot_before()
        self.sess.script(case.stub_script + (" stall=1" if drop else ""))
        self.ask(case.phase)
        if self.sess.info(case.channel).get("state") != 2 or (drop and log.reasons(case.channel)):
            self.faults.append(f"{case.channel} was not open while the question waited")
        if drop:
            self.in_lobby = False
            self.faults += log.wait_end(case.channel, code, case.timeout_s)
        time.sleep(1.0)
        if self.opened("game") != games:
            self.faults.append("a game channel was opened")
        if not drop and (got := log.reasons("realm")):
            self.faults.append(f"REALM ended at a refusal: {got}")
        self.sess.script(BASE)
        if not drop:
            self.refusal()
            return
        self.message(SMALL_BOX, SMALL_BOX_OK)
        if case.channel == "bnet":
            self.want_title()
        else:
            self.title_from_chars()

    def entering_game(self, case: phases_mod.CutCase, code: int, _log: StubLog) -> None:
        self.to_lobby()
        self.ask_for_game("create_game")
        self.shoot_before()
        self.sess.script(runner._with_strict(case.stub_script, self.strict))
        self.sess.click(runner.LOBBY_GO_XY, 0.1)
        self.game_ended(case, code)

    def playing(self, case: phases_mod.CutCase, code: int, _log: StubLog) -> None:
        self.play_game(case.stub_script)
        if case.phase == "game_background" and self.sess.ctl("notify bg") != "OK rc=0":
            self.faults.append("the library did not take the background event")
        if case.id == "game_playing_stall_full":
            self.sess.script(self.play + " stall=1")
            reply = self.sess.ctl("fill")
            if not reply.startswith("FILLED "):
                self.faults.append(f"the queue did not get full: {reply}")
            if "Realm: the connection ends: net.client.send_full" not in self.sess.read_log(self.case_log):
                self.faults.append("the engine did not tell of the full queue")
        self.game_ended(case, code)

    def game_ended(self, case: phases_mod.CutCase, code: int) -> None:
        deadline = time.monotonic() + case.timeout_s
        while "Realm: the game ends, reason " not in self.sess.read_log(self.case_log) and time.monotonic() < deadline:
            if not self.sess.alive():
                raise RuntimeError("the process died")
            time.sleep(0.05)
        if case.phase == "game_background":
            self.sess.ctl("notify fg")
        time.sleep(0.8)
        self.faults += runner.game_end_faults(self.sess.read_log(self.case_log), code)
        self.sess.script(self.play)
        self.in_lobby = False
        self.message(GAME_BOX, "Return")
        self.sess.wait_channel_state("realm", 2, timeout=15.0)
        time.sleep(0.8)
        self.in_lobby = True

    def bnet_drops_in_game(self, case: phases_mod.CutCase, code: int, log: StubLog) -> None:
        self.to_lobby(case.stub_script, fresh=True)
        self.play_game(case.stub_script)
        if self.sess.info("bnet").get("state") != 2:
            self.faults.append("BNET ended before the game was visible")
        self.in_lobby = False
        self.faults += log.wait_end("bnet", code, case.timeout_s)
        time.sleep(1.5)
        runner.wait_game_hud(self.sess, self.picture, timeout=5.0)
        if self.sess.info("game").get("state") != 2:
            self.faults.append("the game did not survive the end of BNET")
        self.picture = self.picture.with_name(self.picture.stem + "_title.png")
        self.sess.say("+0 key Escape")
        time.sleep(0.7)
        self.sess.click(runner.ESC_SAVE_EXIT_XY, 1.6)
        self.want_title()
        self.message(SMALL_BOX, SMALL_BOX_OK)

    def leaving(self, case: phases_mod.CutCase, code: int, log: StubLog) -> None:
        self.play_game(case.stub_script)
        self.sess.say("+0 key Escape")
        time.sleep(0.7)
        if case.kind == "drop":
            self.shoot_before()
            if self.sess.info("game").get("state") != 2:
                self.faults.append("the game's channel ended before the menu was open")
            self.game_ended(case, code)
            return
        self.sess.script(self.play + " stall=1")
        left = self.sess.sent("game", "69")
        pressed = time.monotonic()
        self.sess.click(runner.ESC_SAVE_EXIT_XY, 0.0, delay_ms=50)
        self.wait_sent("game", "69", left)
        self.sess.wait_channel_state("game", 0, timeout=5.0)
        self.sess.script(self.play)
        self.sess.wait_channel_state("realm", 2, timeout=9.0)
        if (took := time.monotonic() - pressed) > 5.0:
            self.faults.append(f"the lobby came {took:.1f}s after the button")
        if got := log.reasons("game"):
            self.faults.append(f"the game ended with a reason instead of the player's own exit: {got}")
        time.sleep(0.8)
        self.sess.shot(self.picture)
        self.good_game()

    def run(self, case: phases_mod.CutCase, number: int) -> dict:
        t0 = time.monotonic()
        self.faults = []
        self.picture = self.out / f"cut_{number:02d}_{case.id}.png"
        code = phases_mod.XP_REASONS[case.expected_reason] if case.expected_reason != "NONE" else 0
        steps = {
            "bnet_open": self.signing_in, "realm_open": self.signing_in, "char_list": self.at_characters,
            "create_game": self.asking_for_game, "join_game": self.asking_for_game,
            "game_open": self.entering_game, "game_wait_af00": self.entering_game, "game_loading": self.entering_game,
            "game_playing": self.bnet_drops_in_game if case.channel == "bnet" else self.playing,
            "game_background": self.playing, "game_leaving": self.leaving,
        }
        try:
            opened = self.opened(case.channel)
            log = StubLog(self.sess)
            self.case_log = log.start
            steps[case.phase](case, code, log)
            if case.expected_reason != "NONE" and self.opened(case.channel) <= opened:
                self.faults.append(f"{case.channel} was never opened")
        except Exception as exc:
            self.faults.append(repr(exc)[:300])
            self.in_lobby = False
            if self.sess.alive() and not ensure_at_title(self.sess):
                self.faults.append("no way back to the title")
        return {
            "id": case.id,
            "phase": case.phase,
            "channel": case.channel,
            "kind": case.kind,
            "expected_reason": case.expected_reason,
            "expected_code": code,
            "ok": not self.faults,
            "faults": self.faults,
            "elapsed_s": round(time.monotonic() - t0, 2),
            "picture": str(self.picture),
        }

    def recover(self) -> list[str]:
        """After all the cases the same process must still play a good game."""
        try:
            self.good_game()
            runner._lobby_exit_to_title(self.sess)
        except Exception as exc:
            return [f"no good game after the cases: {exc!r}"[:300]]
        return []


def return_to_title(sess: runner.RealmSession) -> bool:
    """Goes back over our own screens or the characters, without pressing Escape on the title."""
    for _ in range(5):
        if not sess.active():
            return True
        sess.click(runner.CHAR_EXIT_XY if sess.info("realm").get("state") == 2 else runner.REALM_BACK_XY, 0.5)
        if sess.wait_inactive(timeout=1.5):
            return True
    return not sess.active()


def ensure_at_title(sess: runner.RealmSession) -> bool:
    """From wherever a failed case stopped."""
    try:
        sess.script(BASE)
        for _ in range(6):
            if not sess.active():
                return True
            game, realm = sess.info("game").get("state"), sess.info("realm").get("state")
            if game == 2:
                sess.say("+0 key Escape")
                time.sleep(0.7)
                sess.click(runner.ESC_SAVE_EXIT_XY, 1.6)
            elif game == 3:
                sess.say("+0 key Return")
                time.sleep(1.2)
            elif realm == 2:
                sess.click(runner.CHAR_EXIT_XY, 0.8)
                if sess.active():
                    sess.click(runner.LOBBY_QUIT_XY, 1.0)
            else:
                sess.click(SMALL_BOX_OK, 0.4)
                sess.click(runner.REALM_BACK_XY, 0.5)
            if sess.wait_inactive(timeout=1.5):
                return True
        return not sess.active()
    except (RuntimeError, TimeoutError):
        return False


def run_cuts(
    ctl_binary: pathlib.Path,
    mpq_dir: pathlib.Path,
    out_dir: pathlib.Path,
    cases: list[phases_mod.CutCase],
    info: runner.RunInfo,
) -> dict:
    t0 = time.monotonic()
    results: list[dict] = []
    with runner.RealmSession(binary=ctl_binary, mpq_dir=mpq_dir, run_dir=out_dir / "proc", use_ctl=True, stub_script=BASE) as sess:
        sess.start()
        sess.reach_title_menu(out_dir / "cuts_00_title.png")
        run = CutRun(sess, out_dir, info.strict)
        for number, case in enumerate(cases, 1):
            results.append(run.run(case, number))
            print("ok  " if results[-1]["ok"] else "FAIL", case.id, *results[-1]["faults"], flush=True)
            if not sess.alive():
                break
        faults = run.recover()
        res = info.finish(sess)
    passed = sum(1 for r in results if r["ok"])
    return {
        "ok": res.pop("clean") and not faults and passed == len(cases),
        **res,
        "faults": faults,
        "total": len(cases),
        "passed": passed,
        "failed": len(cases) - passed,
        "elapsed_s": round(time.monotonic() - t0, 2),
        "cases": results,
    }
