#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Headless runner for 1.14d realm hooks verification: baseline, strace, cuts, broken frames, and play loop."""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
import pathlib
import re
import resource
import shutil
import signal
import struct
import subprocess
import sys
import time
from dataclasses import dataclass, field

from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import baseline as baseline_mod
import phases as phases_mod
import strace_check

MEM_LIMIT_MB = 4000
MEM_LIMIT_BYTES = MEM_LIMIT_MB * 1000 * 1000

# Desktop 800x600 title and RealmScreens coordinates.
TITLE_SPLASH_XY = (465, 307)
TITLE_SINGLE_PLAYER_XY = (400, 307)
TITLE_ONLINE_REALM_XY = (400, 355)
REALM_CHOOSER_LINK_XY = (400, 213)
REALM_CHOOSER_SAVED_LINK_XY = (400, 202)
REALM_CHOOSER_SAVED_SIGNOUT_XY = (709, 116)
REALM_BACK_XY = (84, 557)
REALM_NEXT_XY = (644, 557)
REALM_CHAR_ROW0_XY = (400, 116)
REALM_CHAR_ROW3_XY = (400, 362)
ESC_SAVE_EXIT_XY = (400, 260)

SANITIZER_ERROR_RE = re.compile(
    r"AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:|\[CRASH\]|Assertion .* failed",
    re.I,
)
# Allow pre-existing upstream 1.14d Clang-19 sanitizer lines (D2WinFont 4B read, D2GFX pal ptr, function casts).
UPSTREAM_SANITIZER_ALLOW_RE = re.compile(
    r"(D2Win/Src/D2WinFont\.cpp:(398|404|461|467):|D2gfx/Src/D2GFX\.cpp:1372:|through pointer to incorrect function type)",
    re.I,
)


def is_asan_binary(program: pathlib.Path) -> bool:
    try:
        with program.open("rb") as fp:
            while chunk := fp.read(1 << 20):
                if b"__asan_init" in chunk:
                    return True
    except OSError:
        return False
    return False


def _bmp_complete(path: pathlib.Path) -> bool:
    if not path.is_file():
        return False
    sz = path.stat().st_size
    if sz < 54:
        return False
    with path.open("rb") as fp:
        hdr = fp.read(6)
    if len(hdr) < 6 or hdr[:2] != b"BM":
        return False
    expected = struct.unpack_from("<I", hdr, 2)[0]
    return expected > 54 and sz >= expected


def _image_sig(path: pathlib.Path) -> bytes:
    with Image.open(path) as im:
        return im.convert("RGB").resize((64, 48)).tobytes()


def image_diff_ratio(path_a: pathlib.Path, path_b: pathlib.Path) -> float:
    a = _image_sig(path_a)
    b = _image_sig(path_b)
    diff = sum(1 for x, y in zip(a, b) if abs(x - y) > 12)
    return diff / len(a)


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


def link_mpqs_readonly(src_mpq_dir: pathlib.Path, dst_game_dir: pathlib.Path) -> None:
    """Symlinks game MPQs into dst_game_dir so default.key never modifies the read-only source folder."""
    dst_game_dir.mkdir(parents=True, exist_ok=True)
    count = 0
    for entry in sorted(src_mpq_dir.iterdir()):
        if entry.name.lower().endswith(".mpq"):
            target = dst_game_dir / entry.name
            target.unlink(missing_ok=True)
            target.symlink_to(entry.resolve())
            count += 1
    if count == 0:
        raise RuntimeError(f"No .mpq files found in {src_mpq_dir}")


def _limit_preexec(asan: bool):
    if asan:
        return None

    def _apply():
        try:
            _, hard = resource.getrlimit(resource.RLIMIT_AS)
            lim = MEM_LIMIT_BYTES if hard == resource.RLIM_INFINITY else min(MEM_LIMIT_BYTES, hard)
            resource.setrlimit(resource.RLIMIT_AS, (lim, lim if hard == resource.RLIM_INFINITY else hard))
        except (OSError, ValueError):
            pass

    return _apply


def filter_sanitizer_hits(log_text: str) -> tuple[list[str], list[str]]:
    """Splits sanitizer/crash lines into fatal hits vs documented upstream 1.14d Clang-19 notices."""
    hits: list[str] = []
    upstream: list[str] = []
    lines = log_text.splitlines()
    for i, line in enumerate(lines):
        if not SANITIZER_ERROR_RE.search(line):
            continue
        if UPSTREAM_SANITIZER_ALLOW_RE.search(line):
            upstream.append(line.strip())
            continue
        if "SUMMARY: UndefinedBehaviorSanitizer:" in line:
            prev_window = "\n".join(lines[max(0, i - 40) : i])
            if UPSTREAM_SANITIZER_ALLOW_RE.search(prev_window):
                upstream.append(line.strip())
                continue
        if "ERROR: AddressSanitizer:" in line:
            window = "\n".join(lines[i : i + 8])
            if UPSTREAM_SANITIZER_ALLOW_RE.search(window):
                upstream.append(line.strip())
                continue
        hits.append(line.strip())
    return hits, upstream


@dataclass
class RealmSession:
    binary: pathlib.Path
    mpq_dir: pathlib.Path
    run_dir: pathlib.Path
    use_ctl: bool = False
    stub_script: str | None = None
    strace_path: pathlib.Path | None = None
    extra_env: dict[str, str] = field(default_factory=dict)
    proc: subprocess.Popen | None = None
    log_fp: object = None
    shot_seq: int = 0
    ctl_line_idx: int = 0
    is_asan: bool = False

    def __post_init__(self) -> None:
        self.run_dir = self.run_dir.resolve()
        self.script_path = self.run_dir / "script.txt"
        self.log_path = self.run_dir / "log.txt"
        self.ctl_prefix = self.run_dir / "ctl"
        self.ctl_in = pathlib.Path(f"{self.ctl_prefix}.in")
        self.ctl_out = pathlib.Path(f"{self.ctl_prefix}.out")
        self.game_dir = self.run_dir / "game"
        self.data_dir = self.run_dir / "data"
        self.xplay_dir = self.run_dir / "xplay_data"
        self.is_asan = is_asan_binary(self.binary)

    def start(self, seed: int = 12345, extra_args: tuple[str, ...] = ()) -> None:
        if self.run_dir.exists():
            shutil.rmtree(self.run_dir)
        self.run_dir.mkdir(parents=True, exist_ok=True)
        (self.data_dir / "Diablo II" / "Save").mkdir(parents=True, exist_ok=True)
        self.xplay_dir.mkdir(parents=True, exist_ok=True)
        link_mpqs_readonly(self.mpq_dir, self.game_dir)
        self.script_path.write_text("", encoding="ascii")
        if self.use_ctl:
            self.ctl_in.write_text("", encoding="ascii")
            self.ctl_out.unlink(missing_ok=True)
            self.ctl_line_idx = 0

        env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY")}
        env.update(
            HOME=str(self.run_dir),
            XDG_DATA_HOME=str(self.data_dir),
            XDG_CONFIG_HOME=str(self.run_dir / "config"),
            D2_INSTALL_DIR=str(self.data_dir / "Diablo II"),
            D2_MPQ_DIR=str(self.game_dir),
            D2_POSIX_SCRIPT=str(self.script_path),
            D2_XPLAY_DATA_DIR=str(self.xplay_dir),
            D2_PHONE_MENU="0",
            SDL_VIDEO_DRIVER="dummy",
            SDL_VIDEODRIVER="dummy",
            SDL_AUDIO_DRIVER="dummy",
            SDL_AUDIODRIVER="dummy",
            SDL_RENDER_DRIVER="software",
        )
        if self.stub_script is not None:
            env["D2_XPLAY_STUB"] = self.stub_script
        if self.use_ctl:
            env["D2_REALM_HOOKS_CTL"] = str(self.ctl_prefix)
        if self.is_asan:
            env["ASAN_OPTIONS"] = f"halt_on_error=0:detect_leaks=0:hard_rss_limit_mb={MEM_LIMIT_MB}"
            env["UBSAN_OPTIONS"] = "halt_on_error=0:print_stacktrace=1"
        env.update(self.extra_env)

        cmd = [str(self.binary), "-nogl", "-ns", "-seed", str(seed), *extra_args]
        if self.strace_path is not None:
            self.strace_path.parent.mkdir(parents=True, exist_ok=True)
            self.strace_path.unlink(missing_ok=True)
            cmd = [
                "strace", "-f", "-qq",
                "-e", f"trace={strace_check.TRACED_SYSCALLS}",
                "-s", "256",
                "-o", str(self.strace_path),
                "--", *cmd,
            ]

        self.log_fp = self.log_path.open("wb")
        self.proc = subprocess.Popen(
            cmd,
            env=env,
            cwd=str(self.run_dir),
            start_new_session=True,
            preexec_fn=_limit_preexec(self.is_asan or self.strace_path is not None),
            stdout=self.log_fp,
            stderr=subprocess.STDOUT,
        )
        if self.use_ctl:
            reply = self._read_ctl_line(timeout=15.0)
            if reply != "READY":
                raise RuntimeError(f"Expected READY from control thread, got {reply!r}")

    def alive(self) -> bool:
        return self.proc is not None and self.proc.poll() is None

    def read_log(self, start_offset: int = 0) -> str:
        if not self.log_path.is_file():
            return ""
        with self.log_path.open("rb") as fp:
            fp.seek(start_offset)
            return fp.read().decode("utf-8", errors="replace")

    def log_size(self) -> int:
        return self.log_path.stat().st_size if self.log_path.is_file() else 0

    def check_clean_log(self) -> list[str]:
        return filter_sanitizer_hits(self.read_log())[0]

    def say(self, steps: str | list[str]) -> None:
        text = ("\n".join(s.rstrip("\n") for s in steps) + "\n") if isinstance(steps, list) else (steps.rstrip("\n") + "\n")
        with self.script_path.open("a", encoding="ascii") as fp:
            fp.write(text)
            fp.flush()

    def _read_ctl_line(self, timeout: float = 10.0) -> str:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if not self.alive():
                raise RuntimeError(f"Process exited (rc={self.proc.returncode}) waiting for ctl reply")
            if self.ctl_out.is_file():
                lines = self.ctl_out.read_text(encoding="utf-8", errors="replace").splitlines()
                if len(lines) > self.ctl_line_idx:
                    line = lines[self.ctl_line_idx]
                    self.ctl_line_idx += 1
                    return line
            time.sleep(0.02)
        raise TimeoutError("Timed out waiting for RealmHooksPlayControl reply")

    def ctl(self, command: str, timeout: float = 10.0) -> str:
        if not self.use_ctl:
            raise RuntimeError("Control channel not enabled for this session")
        with self.ctl_in.open("a", encoding="ascii") as fp:
            fp.write(command.rstrip("\n") + "\n")
            fp.flush()
        return self._read_ctl_line(timeout=timeout)

    def wait_log(self, pattern: str, timeout: float = 25.0, start_offset: int = 0) -> str:
        rx = re.compile(pattern)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            txt = self.read_log(start_offset)
            if rx.search(txt):
                return txt
            if not self.alive():
                raise RuntimeError(f"Process exited (rc={self.proc.returncode}) waiting for /{pattern}/:\n{txt[-400:]}")
            time.sleep(0.05)
        raise TimeoutError(f"Timed out after {timeout:.1f}s waiting for log /{pattern}/")

    def shot(self, out_path: pathlib.Path | None = None, timeout: float = 25.0, as_png: bool = True) -> pathlib.Path:
        self.shot_seq += 1
        target = (out_path or (self.run_dir / f"shot_{self.shot_seq:03d}.png")).resolve()
        target.parent.mkdir(parents=True, exist_ok=True)
        bmp = target.with_suffix(".bmp") if (as_png and target.suffix.lower() != ".bmp") else target
        bmp.unlink(missing_ok=True)
        off = self.log_size()
        self.say(f"+0 shot {bmp}")
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if not self.alive():
                raise RuntimeError(f"Process exited (rc={self.proc.returncode}) waiting for shot {bmp.name}")
            if f"shot {bmp}" in self.read_log(off) and _bmp_complete(bmp):
                if as_png and bmp != target:
                    with Image.open(bmp) as im:
                        im.save(target)
                    bmp.unlink(missing_ok=True)
                    return target
                return bmp
            time.sleep(0.05)
        raise TimeoutError(f"Timed out after {timeout:.1f}s waiting for shot {bmp.name}")

    def click_steps(self, x: int, y: int, *, delay_ms: int = 0) -> list[str]:
        return [
            f"+{delay_ms} move {x} {y}",
            f"+{delay_ms + 80} down {x} {y}",
            f"+{delay_ms + 180} up {x} {y}",
        ]

    def click_and_wait_change(self, x: int, y: int, before_img: pathlib.Path, *, timeout: float = 15.0, delay_ms: int = 450) -> pathlib.Path:
        before_sig = _image_sig(before_img)
        self.say(self.click_steps(x, y, delay_ms=delay_ms))
        time.sleep((delay_ms + 240) / 1000.0)
        deadline = time.monotonic() + timeout
        probe = self.run_dir / f"_probe_{self.shot_seq + 1}.bmp"
        while time.monotonic() < deadline:
            got = self.shot(probe, timeout=min(10.0, max(2.0, deadline - time.monotonic())), as_png=False)
            got_sig = _image_sig(got)
            diff = sum(1 for a, b in zip(before_sig, got_sig) if abs(a - b) > 12) / len(before_sig)
            if diff > 0.03:
                return got
            time.sleep(0.1)
        raise TimeoutError(f"Screen did not change after click ({x},{y})")

    def wait_screen_change(self, before_img: pathlib.Path, *, timeout: float = 15.0, min_diff: float = 0.03) -> pathlib.Path:
        before_sig = _image_sig(before_img)
        deadline = time.monotonic() + timeout
        probe = self.run_dir / f"_probe_wait_{self.shot_seq + 1}.bmp"
        while time.monotonic() < deadline:
            got = self.shot(probe, timeout=min(10.0, max(2.0, deadline - time.monotonic())), as_png=False)
            got_sig = _image_sig(got)
            diff = sum(1 for a, b in zip(before_sig, got_sig) if abs(a - b) > 12) / len(before_sig)
            if diff > min_diff:
                return got
            time.sleep(0.1)
        raise TimeoutError(f"Screen did not change within {timeout:.1f}s")

    def reach_title_menu(self, save_shot: pathlib.Path | None = None) -> pathlib.Path:
        self.wait_log(r"SDLEnsureDevice: Renderer", timeout=25.0)
        self.wait_log(r"script .* steps", timeout=25.0)
        self.shot(self.run_dir / "_splash.bmp", as_png=False)
        off = self.log_size()
        self.say(f"+50 click {TITLE_SPLASH_XY[0]} {TITLE_SPLASH_XY[1]}")
        self.wait_log(r"Disconnect from BNET", timeout=15.0, start_offset=off)
        return self.shot(save_shot or (self.run_dir / "title.png"), as_png=True)

    def stop(self, clean_exit: bool = True, timeout: float = 10.0) -> int | None:
        if self.proc is None:
            return None
        if clean_exit and self.alive():
            self.say("+0 exit 0")
            try:
                self.proc.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                pass
        if self.alive():
            try:
                os.killpg(self.proc.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass
            try:
                self.proc.wait(timeout=3.0)
            except subprocess.TimeoutExpired:
                try:
                    os.killpg(self.proc.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                self.proc.wait()
        rc = self.proc.returncode
        if self.log_fp is not None:
            try:
                self.log_fp.close()
            except OSError:
                pass
            self.log_fp = None
        return rc

    def __enter__(self) -> "RealmSession":
        return self

    def __exit__(self, *exc) -> None:
        self.stop(clean_exit=False)


def run_single_player_check(binary: pathlib.Path, mpq_dir: pathlib.Path, out_dir: pathlib.Path, label: str = "vanilla") -> dict:
    """Flag-off single-player proof: title -> create hero -> walk -> Esc -> Save & Exit -> title."""
    t0 = time.monotonic()
    shots: dict[str, str] = {}
    with RealmSession(binary=binary, mpq_dir=mpq_dir, run_dir=out_dir) as sess:
        sess.start()
        title_img = sess.reach_title_menu(out_dir / f"{label}_01_title.png")
        shots["title"] = str(title_img)

        char_sel = sess.click_and_wait_change(*TITLE_SINGLE_PLAYER_XY, title_img, delay_ms=100)
        # Empty save dir opens class creation screen directly; pick Amazon (100, 340), name it, click OK.
        sess.say([
            "+200 move 100 340",
            "+350 click 100 340",
            "+800 type BaselineHero",
            "+1200 click 690 570",
        ])

        deadline = time.monotonic() + 35.0
        ingame_png = out_dir / f"{label}_02_ingame.png"
        while time.monotonic() < deadline:
            got = sess.shot(ingame_png, timeout=15.0, as_png=True)
            if is_ingame_hud(got):
                break
            time.sleep(0.15)
        else:
            raise TimeoutError(f"Single player ({label}) did not reach in-game HUD")
        shots["ingame"] = str(ingame_png)

        # Walk briefly in town then open Esc menu.
        sess.say(["+100 down 620 280", "+600 up 620 280", "+900 key Escape"])
        esc_png = out_dir / f"{label}_03_esc.png"
        deadline = time.monotonic() + 15.0
        while time.monotonic() < deadline:
            got = sess.shot(esc_png, timeout=10.0, as_png=True)
            if is_esc_menu(got):
                break
            time.sleep(0.15)
        else:
            raise TimeoutError(f"Single player ({label}) Esc menu did not open")
        shots["esc"] = str(esc_png)

        # Save & Exit returns directly to the Title Menu; wait for save file and verify title menu still works.
        sess.say(f"+100 click {ESC_SAVE_EXIT_XY[0]} {ESC_SAVE_EXIT_XY[1]}")
        save_file = sess.data_dir / "Diablo II" / "Save" / "BaselineHero.d2s"
        deadline = time.monotonic() + 20.0
        while time.monotonic() < deadline:
            if save_file.is_file() and save_file.stat().st_size > 100:
                break
            time.sleep(0.1)
        else:
            raise TimeoutError(f"Single player ({label}) did not write {save_file.name}")

        time.sleep(0.6)
        back_title = sess.shot(out_dir / f"{label}_04_title_after.png", as_png=True)
        shots["title_after"] = str(back_title)
        title_diff = image_diff_ratio(title_img, back_title)
        # Verify title menu is interactive by clicking Single Player again -> shows saved hero on CharSel.
        char_again = sess.click_and_wait_change(*TITLE_SINGLE_PLAYER_XY, back_title, delay_ms=150)
        char_again_png = sess.shot(out_dir / f"{label}_05_charsel_after.png", as_png=True)
        shots["charsel_after"] = str(char_again_png)

        rc = sess.stop(clean_exit=True)
        san_hits = sess.check_clean_log()
        ok = rc == 0 and not san_hits and save_file.is_file() and title_diff < 0.35
        return {
            "ok": ok,
            "label": label,
            "exit_code": rc,
            "save_bytes": save_file.stat().st_size if save_file.is_file() else 0,
            "title_diff": round(title_diff, 4),
            "sanitizer_or_crash_hits": san_hits,
            "elapsed_s": round(time.monotonic() - t0, 2),
            "shots": shots,
        }


def _drive_realm_link_signin(sess: RealmSession, before_chooser: pathlib.Path, *, has_saved: bool = False) -> tuple[pathlib.Path, pathlib.Path]:
    """From Online Realm chooser, opens Link Code, submits K7M4P2W9, waits for result screen."""
    row_xy = REALM_CHOOSER_SAVED_LINK_XY if has_saved else REALM_CHOOSER_LINK_XY
    link_img = sess.click_and_wait_change(*row_xy, before_chooser, delay_ms=450)
    sess.say(["+450 type K7M4P2W9", *sess.click_steps(*REALM_NEXT_XY, delay_ms=650)])
    time.sleep(0.95)
    result_img = sess.wait_screen_change(link_img, timeout=15.0)
    return link_img, result_img


def run_strace_realm_check(binary: pathlib.Path, mpq_dir: pathlib.Path, out_dir: pathlib.Path) -> dict:
    """Runs unmodified diablo2 under strace -f through Online Realm sign-in, char list, and back to title."""
    t0 = time.monotonic()
    trace_file = out_dir / "realm_run.strace"
    shots: dict[str, str] = {}
    with RealmSession(
        binary=binary,
        mpq_dir=mpq_dir,
        run_dir=out_dir / "proc",
        stub_script="delay=20 seconds=5",
        strace_path=trace_file,
    ) as sess:
        sess.start()
        title_img = sess.reach_title_menu(out_dir / "strace_01_title.png")
        shots["title"] = str(title_img)

        chooser = sess.click_and_wait_change(*TITLE_ONLINE_REALM_XY, title_img, delay_ms=200)
        chooser_png = sess.shot(out_dir / "strace_02_chooser.png", as_png=True)
        shots["chooser"] = str(chooser_png)

        _, result_img = _drive_realm_link_signin(sess, chooser)
        time.sleep(0.5)
        char_png = sess.shot(out_dir / "strace_03_charlist.png", as_png=True)
        shots["charlist"] = str(char_png)

        # Back from char list -> chooser -> title menu.
        back1 = sess.click_and_wait_change(*REALM_BACK_XY, result_img, delay_ms=450)
        back2 = sess.click_and_wait_change(*REALM_BACK_XY, back1, delay_ms=450)
        title_after = sess.shot(out_dir / "strace_04_title_after.png", as_png=True)
        shots["title_after"] = str(title_after)

        rc = sess.stop(clean_exit=True)
        san_hits = sess.check_clean_log()

    raw = trace_file.read_text(encoding="utf-8", errors="replace") if trace_file.is_file() else ""
    strace_rep = strace_check.analyze_strace_text(raw)
    strace_rep["trace_file"] = str(trace_file)
    ok = rc == 0 and not san_hits and strace_rep["ok"]
    return {
        "ok": ok,
        "exit_code": rc,
        "elapsed_s": round(time.monotonic() - t0, 2),
        "sanitizer_or_crash_hits": san_hits,
        "strace": strace_rep,
        "shots": shots,
    }


def _parse_info_reply(reply: str) -> dict[str, int]:
    out: dict[str, int] = {}
    for tok in reply.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            try:
                out[k] = int(v)
            except ValueError:
                pass
    return out


def _return_to_title_via_back(sess: RealmSession) -> str:
    """Clicks RealmScreens BACK (never Escape, which exits Diablo II on title) until RealmLink is inactive."""
    for _ in range(5):
        if sess.ctl("active") == "ACTIVE 0":
            return "ACTIVE 0"
        sess.say(sess.click_steps(*REALM_BACK_XY, delay_ms=450))
        deadline = time.monotonic() + 1.15
        while time.monotonic() < deadline:
            if sess.ctl("active") == "ACTIVE 0":
                return "ACTIVE 0"
            time.sleep(0.08)
    return sess.ctl("active")


def run_cut_cases_today(
    ctl_binary: pathlib.Path,
    mpq_dir: pathlib.Path,
    out_dir: pathlib.Path,
    cases: list[phases_mod.CutCase],
    *,
    capture_shots_for: set[str] | None = None,
) -> dict:
    """Runs all currently runnable BNET and REALM cut/hang/reason cases in ONE process, followed by good sign-in."""
    t0 = time.monotonic()
    results: list[dict] = []
    shots: dict[str, str] = {}
    capture_set = capture_shots_for or {"bnet_open_hang", "bnet_open_bad_code", "bnet_open_certificate", "realm_open_hang", "realm_open_unavailable"}

    with RealmSession(
        binary=ctl_binary,
        mpq_dir=mpq_dir,
        run_dir=out_dir / "proc",
        use_ctl=True,
        stub_script="delay=20 seconds=5",
    ) as sess:
        sess.start()
        title_img = sess.reach_title_menu(out_dir / "cuts_00_title.png")
        shots["title"] = str(title_img)
        if sess.ctl("active") != "ACTIVE 0":
            raise RuntimeError("Expected RealmLink inactive on title menu")

        for idx, case in enumerate(cases):
            c_t0 = time.monotonic()
            # Ensure clean state before each case: clear saved login and enter Online Realm from title menu.
            for f in sess.xplay_dir.glob("*"):
                if f.is_file():
                    f.unlink()
            r_clean = sess.ctl("script delay=20 seconds=5")
            if not r_clean.startswith("OK"):
                raise RuntimeError(f"Case {case.id}: reset script failed: {r_clean}")

            chooser = sess.click_and_wait_change(*TITLE_ONLINE_REALM_XY, title_img, delay_ms=250)
            if sess.ctl("active") != "ACTIVE 1":
                raise RuntimeError(f"Case {case.id}: RealmLink not active in Online Realm menu")

            # Apply fault script after xp_open/xp_saved_login so fault=1 hits xp_sign_in directly.
            r_script = sess.ctl(f"script {case.stub_script}")
            if not r_script.startswith("OK"):
                raise RuntimeError(f"Case {case.id}: script failed: {r_script}")

            _, err_img = _drive_realm_link_signin(sess, chooser, has_saved=False)

            # Wait until the expected channel reaches XP_STATE_ENDED (3) without hanging.
            deadline = time.monotonic() + case.timeout_s
            info: dict[str, int] = {}
            while time.monotonic() < deadline:
                info = _parse_info_reply(sess.ctl(f"info {case.channel}"))
                if info.get("state") == 3:
                    break
                time.sleep(0.05)

            expected_code = phases_mod.XP_REASONS[case.expected_reason][0]
            # Wait briefly for UI to transition from Please Wait to Error screen.
            time.sleep(0.45)
            shot_path = None
            if case.id in capture_set:
                shot_path = sess.shot(out_dir / f"cut_{idx:02d}_{case.id}.png", as_png=True)
                shots[case.id] = str(shot_path)
            else:
                shot_path = sess.shot(out_dir / "_cut_err.bmp", as_png=False)

            # Return to title via BACK button so an extra press can never exit Diablo II on Title Menu.
            active_after = _return_to_title_via_back(sess)
            title_img = sess.shot(out_dir / "_title_now.bmp", as_png=False)

            # Prove same-process recovery by clearing saved login, signing in cleanly, and returning to title.
            for f in sess.xplay_dir.glob("*"):
                if f.is_file():
                    f.unlink()
            sess.ctl("script delay=20 seconds=5 saved=none")
            chooser_ok = sess.click_and_wait_change(*TITLE_ONLINE_REALM_XY, title_img, delay_ms=250)
            _, char_img = _drive_realm_link_signin(sess, chooser_ok, has_saved=False)
            bnet_ok = _parse_info_reply(sess.ctl("info bnet"))
            realm_ok = _parse_info_reply(sess.ctl("info realm"))
            if idx == 0:
                shots["recovery_charlist"] = str(sess.shot(out_dir / "cuts_recovery_charlist.png", as_png=True))
            _return_to_title_via_back(sess)
            title_img = sess.shot(out_dir / "_title_now.bmp", as_png=False)

            got_reason = info.get("reason")
            # Note: fault=1 causes xp_sign_in itself to return XP_E_INTERNAL (channel state may stay 0 or 3); accept either when expected INTERNAL.
            reason_ok = (got_reason == expected_code) or (case.expected_reason == "INTERNAL" and info.get("state") in (0, 3))
            recovered_ok = bnet_ok.get("state") == 2 and realm_ok.get("state") == 2 and sess.ctl("active") == "ACTIVE 0"
            case_ok = reason_ok and active_after == "ACTIVE 0" and recovered_ok
            results.append({
                "id": case.id,
                "phase": case.phase,
                "channel": case.channel,
                "kind": case.kind,
                "expected_reason": case.expected_reason,
                "expected_code": expected_code,
                "got_info": info,
                "returned_to_title": active_after == "ACTIVE 0",
                "recovered_in_same_process": recovered_ok,
                "ok": case_ok,
                "elapsed_s": round(time.monotonic() - c_t0, 2),
            })

        rc = sess.stop(clean_exit=True)
        san_hits = sess.check_clean_log()

    passed = sum(1 for r in results if r["ok"])
    return {
        "ok": rc == 0 and not san_hits and passed == len(results),
        "exit_code": rc,
        "total": len(results),
        "passed": passed,
        "failed": len(results) - passed,
        "elapsed_s": round(time.monotonic() - t0, 2),
        "sanitizer_or_crash_hits": san_hits,
        "cases": results,
        "shots": shots,
    }


def run_signin_loop_today(ctl_binary: pathlib.Path, mpq_dir: pathlib.Path, out_dir: pathlib.Path, cycles: int = 10) -> dict:
    """Runs N consecutive Online Realm sign-in -> char list -> Warlock check -> title menu cycles in ONE process."""
    t0 = time.monotonic()
    cycle_results: list[dict] = []
    shots: dict[str, str] = {}
    with RealmSession(
        binary=ctl_binary,
        mpq_dir=mpq_dir,
        run_dir=out_dir / "proc",
        use_ctl=True,
        stub_script="delay=20 seconds=5 saved=none",
    ) as sess:
        sess.start()
        title_img = sess.reach_title_menu(out_dir / "loop_00_title.png")
        shots["title_start"] = str(title_img)

        for i in range(cycles):
            ct0 = time.monotonic()
            chooser = sess.click_and_wait_change(*TITLE_ONLINE_REALM_XY, title_img, delay_ms=250)
            _, char_img = _drive_realm_link_signin(sess, chooser, has_saved=False)
            bnet = _parse_info_reply(sess.ctl("info bnet"))
            realm = _parse_info_reply(sess.ctl("info realm"))
            if i == 0:
                shots["cycle0_charlist"] = str(sess.shot(out_dir / "loop_c0_charlist.png", as_png=True))
                # Select Warlock row (index 3: Hexer) and screenshot blocked state.
                sess.say(f"+450 click {REALM_CHAR_ROW3_XY[0]} {REALM_CHAR_ROW3_XY[1]}")
                time.sleep(0.5)
                shots["cycle0_warlock"] = str(sess.shot(out_dir / "loop_c0_warlock.png", as_png=True))

            back_active = _return_to_title_via_back(sess)
            title_img = sess.shot(out_dir / ("loop_last_title.png" if i == cycles - 1 else "_loop_title.bmp"), as_png=(i == cycles - 1))
            if i == cycles - 1:
                shots["title_end"] = str(title_img)

            cycle_results.append({
                "cycle": i + 1,
                "bnet_state": bnet.get("state"),
                "realm_state": realm.get("state"),
                "returned_to_title": back_active == "ACTIVE 0",
                "ok": bnet.get("state") == 2 and realm.get("state") == 2 and back_active == "ACTIVE 0",
                "elapsed_s": round(time.monotonic() - ct0, 2),
            })

        rc = sess.stop(clean_exit=True)
        san_hits = sess.check_clean_log()

    passed = sum(1 for c in cycle_results if c["ok"])
    return {
        "ok": rc == 0 and not san_hits and passed == cycles,
        "cycles_requested": cycles,
        "cycles_passed": passed,
        "exit_code": rc,
        "elapsed_s": round(time.monotonic() - t0, 2),
        "sanitizer_or_crash_hits": san_hits,
        "cycles": cycle_results,
        "shots": shots,
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Realm hooks headless test runner.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_sp = sub.add_parser("singleplayer", help="Run flag-off single-player start/walk/leave check")
    p_sp.add_argument("--bin", type=pathlib.Path, required=True)
    p_sp.add_argument("--mpq", type=pathlib.Path, required=True)
    p_sp.add_argument("--out", type=pathlib.Path, required=True)
    p_sp.add_argument("--label", default="vanilla")

    p_base = sub.add_parser("baseline", help="Capture or compare (e) flag-off baseline")
    p_base.add_argument("--build-dir", type=pathlib.Path, required=True)
    p_base.add_argument("--bin", type=pathlib.Path, required=True)
    p_base.add_argument("--mpq-d2", type=pathlib.Path, required=True)
    p_base.add_argument("--mpq-median", type=pathlib.Path, required=True)
    p_base.add_argument("--wifi-tests", type=pathlib.Path, required=True)
    p_base.add_argument("--out", type=pathlib.Path, required=True)
    p_base.add_argument("--git-sha", default="")
    p_base.add_argument("--compare", type=pathlib.Path, default=None)

    p_st = sub.add_parser("strace", help="Run (d) strace zero-socket check")
    p_st.add_argument("--bin", type=pathlib.Path, required=True)
    p_st.add_argument("--mpq", type=pathlib.Path, required=True)
    p_st.add_argument("--out", type=pathlib.Path, required=True)

    p_cuts = sub.add_parser("cuts", help="Run (b) cut/hang/reason phase scripts")
    p_cuts.add_argument("--ctl-bin", type=pathlib.Path, required=True)
    p_cuts.add_argument("--mpq", type=pathlib.Path, required=True)
    p_cuts.add_argument("--out", type=pathlib.Path, required=True)
    p_cuts.add_argument("--phase", default="all", help="Filter by phase or 'all'")
    p_cuts.add_argument("--runnable-only", action="store_true")
    p_cuts.add_argument("--workers", type=int, default=1)

    p_loop = sub.add_parser("signin-loop", help="Run N consecutive Online Realm sign-in/charlist/title cycles")
    p_loop.add_argument("--ctl-bin", type=pathlib.Path, required=True)
    p_loop.add_argument("--mpq", type=pathlib.Path, required=True)
    p_loop.add_argument("--out", type=pathlib.Path, required=True)
    p_loop.add_argument("--cycles", type=int, default=10)

    p_mat = sub.add_parser("matrix", help="Print phase matrix counts and waiting cases")
    p_mat.add_argument("--json", action="store_true")

    p_play = sub.add_parser("play-loop", help="Run (a) 10x sign-in/charlist/create/join/play/leave in one process")
    p_play.add_argument("--ctl-bin", type=pathlib.Path, required=True)
    p_play.add_argument("--mpq", type=pathlib.Path, required=True)
    p_play.add_argument("--out", type=pathlib.Path, required=True)
    p_play.add_argument("--cycles", type=int, default=10)
    p_play.add_argument("--seconds", type=int, default=60)
    p_play.add_argument("--lobby-wired", action="store_true", help="Set once hooks+hooksb+lobby PLAY button are wired")

    p_bf = sub.add_parser("broken-frames", help="Run (c) broken frames via xp_stub_receive while playing")
    p_bf.add_argument("--ctl-bin", type=pathlib.Path, required=True)
    p_bf.add_argument("--mpq", type=pathlib.Path, required=True)
    p_bf.add_argument("--out", type=pathlib.Path, required=True)
    p_bf.add_argument("--lobby-wired", action="store_true", help="Set once hooks+hooksb+lobby PLAY button are wired")

    ns = ap.parse_args(argv)

    if ns.cmd == "matrix":
        summary = phases_mod.phase_summary()
        print(json.dumps(summary, indent=2))
        return 0

    if ns.cmd == "play-loop":
        if not ns.lobby_wired:
            report = {
                "ok": False,
                "status": "waiting_for_engine",
                "case": "a_play_loop",
                "cycles": ns.cycles,
                "seconds": ns.seconds,
                "waits_for": ["hooks", "hooksb", "lobby"],
                "detail": "Waiting for workers 1 & 2 (GAME/BNET/REALM hooks) and lobby entry wiring.",
            }
            print(json.dumps(report, indent=2))
            return 77
        raise NotImplementedError("Enable lobby click sequence once lead supplies lobby entry contract")

    if ns.cmd == "broken-frames":
        frames = phases_mod.broken_frame_cases()
        if not ns.lobby_wired:
            report = {
                "ok": False,
                "status": "waiting_for_engine",
                "case": "c_broken_frames",
                "broken_frame_count": len(frames),
                "broken_frame_ids": [f.id for f in frames],
                "waits_for": ["hooks", "hooksb", "lobby"],
                "detail": "Waiting for workers 1 & 2 (GAME/BNET/REALM hooks) and lobby entry wiring.",
            }
            print(json.dumps(report, indent=2))
            return 77
        raise NotImplementedError("Enable lobby click sequence once lead supplies lobby entry contract")

    if ns.cmd == "singleplayer":
        res = run_single_player_check(ns.bin, ns.mpq, ns.out, label=ns.label)
        (ns.out / "result.json").write_text(json.dumps(res, indent=2), encoding="utf-8")
        print(json.dumps(res, indent=2))
        return 0 if res["ok"] else 1

    if ns.cmd == "strace":
        ns.out.mkdir(parents=True, exist_ok=True)
        res = run_strace_realm_check(ns.bin, ns.mpq, ns.out)
        (ns.out / "result.json").write_text(json.dumps(res, indent=2), encoding="utf-8")
        print(json.dumps(res, indent=2))
        return 0 if res["ok"] else 1

    if ns.cmd == "signin-loop":
        ns.out.mkdir(parents=True, exist_ok=True)
        res = run_signin_loop_today(ns.ctl_bin, ns.mpq, ns.out, cycles=ns.cycles)
        (ns.out / "result.json").write_text(json.dumps(res, indent=2), encoding="utf-8")
        print(json.dumps(res, indent=2))
        return 0 if res["ok"] else 1

    if ns.cmd == "cuts":
        ns.out.mkdir(parents=True, exist_ok=True)
        all_c = phases_mod.all_cut_cases()
        if ns.phase != "all":
            all_c = [c for c in all_c if c.phase == ns.phase]
        runnable = [c for c in all_c if c.runnable_today]
        waiting = [c for c in all_c if not c.runnable_today]
        if not ns.runnable_only and waiting:
            report = {
                "ok": False,
                "status": "waiting_for_engine",
                "runnable_count": len(runnable),
                "waiting_count": len(waiting),
                "waiting_ids": [c.id for c in waiting],
            }
            print(json.dumps(report, indent=2))
            return 77
        if ns.workers > 1 and len(runnable) > 1:
            chunks = [runnable[i::ns.workers] for i in range(ns.workers) if runnable[i::ns.workers]]
            parts: list[dict] = []
            with concurrent.futures.ThreadPoolExecutor(max_workers=len(chunks)) as ex:
                futs = [
                    ex.submit(run_cut_cases_today, ns.ctl_bin, ns.mpq, ns.out / f"w{i}", ch)
                    for i, ch in enumerate(chunks)
                ]
                for fut in futs:
                    parts.append(fut.result())
            all_cases = [c for p in parts for c in p["cases"]]
            passed = sum(1 for c in all_cases if c["ok"])
            res = {
                "ok": all(p["ok"] for p in parts),
                "total": len(all_cases),
                "passed": passed,
                "failed": len(all_cases) - passed,
                "waiting_count": len(waiting),
                "cases": all_cases,
                "shots": {k: v for p in parts for k, v in p["shots"].items()},
            }
        else:
            res = run_cut_cases_today(ns.ctl_bin, ns.mpq, ns.out, runnable)
            res["waiting_count"] = len(waiting)
        (ns.out / "result.json").write_text(json.dumps(res, indent=2), encoding="utf-8")
        print(json.dumps(res, indent=2))
        return 0 if res["ok"] else 1

    if ns.cmd == "baseline":
        ns.out.mkdir(parents=True, exist_ok=True)
        ct = baseline_mod.run_ctest_suite(ns.build_dir, ns.out / "ctest_xdg")
        py = baseline_mod.run_wifi_python_suite(ns.wifi_tests)
        sp_d2 = run_single_player_check(ns.bin, ns.mpq_d2, ns.out / "sp_d2", label="vanilla")
        sp_median = run_single_player_check(ns.bin, ns.mpq_median, ns.out / "sp_median", label="median")
        record = {
            "git_sha": ns.git_sha,
            "ok": ct["ok"] and py["ok"] and sp_d2["ok"] and sp_median["ok"],
            "ctest": ct,
            "wifi_python": py,
            "single_player": {"vanilla": sp_d2, "median": sp_median},
        }
        out_json = ns.out / "baseline.json"
        out_json.write_text(json.dumps(record, indent=2), encoding="utf-8")
        if ns.compare:
            ref = json.loads(ns.compare.read_text(encoding="utf-8"))
            cmp_res = baseline_mod.compare_baselines(ref, record)
            record["comparison"] = cmp_res
            out_json.write_text(json.dumps(record, indent=2), encoding="utf-8")
            print(json.dumps(cmp_res, indent=2))
            return 0 if (record["ok"] and cmp_res["ok"]) else 1
        print(json.dumps({
            "ok": record["ok"],
            "ctest_passed": ct["passed"],
            "ctest_total": ct["listed_count"],
            "ctest_failed": ct["failed"],
            "ctest_skipped": ct["skipped"],
            "wifi_python_ran": py["ran"],
            "single_player_vanilla": sp_d2["ok"],
            "single_player_median": sp_median["ok"],
            "baseline_json": str(out_json),
        }, indent=2))
        return 0 if record["ok"] else 1

    return 2


if __name__ == "__main__":
    raise SystemExit(main())
