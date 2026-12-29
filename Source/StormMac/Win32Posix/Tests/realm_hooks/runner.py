#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Headless runner for 1.14d realm hooks verification: walks, play-loop, cuts, broken frames, strace, and baseline."""

from __future__ import annotations

import argparse
import atexit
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
import threading
import time
from dataclasses import dataclass, field

from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import baseline as baseline_mod
import phases as phases_mod
import sanitizer as sanitizer_mod
import strace_check

DEFAULT_REPO_DIR = HERE.parents[4]

MEM_LIMIT_MB = 4000
MEM_LIMIT_BYTES = MEM_LIMIT_MB * 1000 * 1000

# Desktop 800x600 coordinates matching PATH.md and walks.py.
TITLE_SPLASH_XY = (465, 307)
TITLE_SINGLE_PLAYER_XY = (400, 307)
TITLE_MULTIPLAYER_XY = (400, 355)
TITLE_ONLINE_REALM_XY = (400, 396)
REALM_CHOOSER_LINK_XY = (400, 185)
REALM_CHOOSER_SAVED_XY = (330, 112)
REALM_CHOOSER_OWNER_XY = (400, 350)
REALM_CHOOSER_PHONE_OWNER_XY = (400, 398)
REALM_BACK_XY = (84, 557)
REALM_NEXT_XY = (644, 557)
CHAR_STUBBY_XY = (170, 150)
CHAR_HEXER_XY = (350, 220)
CHAR_OK_XY = (690, 555)
CHAR_EXIT_XY = (98, 555)
CHAR_NEW_XY = (117, 490)
BOX_OK_XY = (400, 322)
LOBBY_CREATE_XY = (592, 460)
LOBBY_JOIN_XY = (711, 460)
LOBBY_QUIT_XY = (733, 480)
LOBBY_GAMENAME_XY = (520, 151)
LOBBY_GO_XY = (680, 419)
LOBBY_FIRSTGAME_XY = (480, 230)
ESC_SAVE_EXIT_XY = (400, 260)

# Retained aliases for callers importing constants directly from runner.
REALM_TABLES_ERROR_RE = sanitizer_mod.REALM_TABLES_ERROR_RE
KNOWN_ASAN_SITES = sanitizer_mod.KNOWN_ASAN_SITES
REALM_PATH_UPSTREAM_CASTS = sanitizer_mod.REALM_PATH_UPSTREAM_CASTS
OURS_KNOWN_CASTS = sanitizer_mod.OURS_KNOWN_CASTS

_ACTIVE_LOCK = threading.Lock()
_ACTIVE_SESSIONS: set[RealmSession] = set()


def _cleanup_active_sessions() -> None:
    with _ACTIVE_LOCK:
        sessions = list(_ACTIVE_SESSIONS)
    for sess in sessions:
        try:
            sess.stop(clean_exit=False)
        except Exception:
            pass


def _install_signal_cleanup() -> None:
    def _on_signal(signum, _frame):
        _cleanup_active_sessions()
        raise SystemExit(128 + signum)

    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            signal.signal(sig, _on_signal)
        except ValueError:
            pass


atexit.register(_cleanup_active_sessions)


def is_asan_binary(program: pathlib.Path) -> bool:
    try:
        with program.open("rb") as fp:
            while chunk := fp.read(1 << 20):
                if b"__asan_init" in chunk:
                    return True
    except OSError:
        return False
    return False


def max_parallel_games(binary: pathlib.Path, requested: int = 2) -> int:
    limit = 1 if is_asan_binary(binary) else 2
    return max(1, min(requested, limit))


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


def filter_sanitizer_hits(
    log_text: str,
    *,
    repo_dir: pathlib.Path | None = DEFAULT_REPO_DIR,
    built_commit: str = "HEAD",
    baseline_commit: str = sanitizer_mod.DEFAULT_BASELINE_COMMIT,
    offline_sites: set[tuple[str, int, str]] | None = None,
    blame_fn=None,
) -> tuple[list[str], dict]:
    """Classifies sanitizer/crash/table hits using git blame (a) and offline baseline (b)."""
    rep = sanitizer_mod.classify_sanitizer_log(
        log_text,
        repo_dir=repo_dir,
        built_commit=built_commit,
        baseline_commit=baseline_commit,
        offline_sites=offline_sites,
        blame_fn=blame_fn,
    )
    return sanitizer_mod.format_to_look_at(rep["to_look_at"]), rep


def _find_game_pid(root_pid: int, binary_name: str, wrapped: bool) -> int:
    if not wrapped:
        return root_pid
    want_prefix = binary_name[:15]
    queue = [root_pid]
    seen: set[int] = set()
    first_child: int | None = None
    while queue:
        pid = queue.pop(0)
        if pid in seen:
            continue
        seen.add(pid)
        try:
            comm = pathlib.Path(f"/proc/{pid}/comm").read_text(encoding="utf-8", errors="replace").strip()
            if pid != root_pid and comm == want_prefix:
                return pid
            if pid != root_pid and first_child is None and comm != "strace":
                first_child = pid
            children_txt = pathlib.Path(f"/proc/{pid}/task/{pid}/children").read_text(encoding="utf-8", errors="replace").strip()
            for tok in children_txt.split():
                if tok.isdigit():
                    queue.append(int(tok))
        except OSError:
            continue
    return first_child or root_pid


def sample_proc_metrics(pid: int) -> dict[str, int | float | None]:
    rss_kb: int | None = None
    threads: int | None = None
    open_fds: int | None = None
    try:
        for line in pathlib.Path(f"/proc/{pid}/status").read_text(encoding="utf-8", errors="replace").splitlines():
            if line.startswith("VmRSS:"):
                parts = line.split()
                if len(parts) >= 2 and parts[1].isdigit():
                    rss_kb = int(parts[1])
            elif line.startswith("Threads:"):
                parts = line.split()
                if len(parts) >= 2 and parts[1].isdigit():
                    threads = int(parts[1])
    except OSError:
        pass
    try:
        open_fds = len(os.listdir(f"/proc/{pid}/fd"))
    except OSError:
        pass
    return {
        "pid": pid,
        "rss_kb": rss_kb,
        "rss_mb": round(rss_kb / 1024.0, 2) if rss_kb is not None else None,
        "threads": threads,
        "open_fds": open_fds,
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


def _with_strict(script: str, strict: bool) -> str:
    if not strict:
        return script
    if "strict=" in script:
        return script
    return (script + " strict=1").strip()


@dataclass(eq=False)
class RealmSession:
    binary: pathlib.Path
    mpq_dir: pathlib.Path
    run_dir: pathlib.Path
    use_ctl: bool = False
    stub_script: str | None = None
    strace_path: pathlib.Path | None = None
    mod_dir: pathlib.Path | None = None
    registry_text: str | None = None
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
        self.mod_link_dir = self.run_dir / "mod"
        self.data_dir = self.run_dir / "data"
        self.config_dir = self.run_dir / "config"
        self.xplay_dir = self.run_dir / "xplay_data"
        self.registry_path = self.run_dir / "Registry.ini"
        self.is_asan = is_asan_binary(self.binary)

    def start(self, seed: int = 12345, extra_args: tuple[str, ...] = ()) -> None:
        if self.run_dir.exists():
            shutil.rmtree(self.run_dir)
        self.run_dir.mkdir(parents=True, exist_ok=True)
        (self.data_dir / "Diablo II" / "Save").mkdir(parents=True, exist_ok=True)
        self.config_dir.mkdir(parents=True, exist_ok=True)
        self.xplay_dir.mkdir(parents=True, exist_ok=True)
        if self.registry_text is not None:
            self.registry_path.write_text(self.registry_text, encoding="ascii")
        link_mpqs_readonly(self.mpq_dir, self.game_dir)
        if self.mod_dir is not None:
            link_mpqs_readonly(self.mod_dir, self.mod_link_dir)
        self.script_path.write_text("", encoding="ascii")
        if self.use_ctl:
            self.ctl_in.write_text("", encoding="ascii")
            self.ctl_out.unlink(missing_ok=True)
            self.ctl_line_idx = 0

        env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "D2_MOD", "D2_MOD_DIR")}
        env.update(
            HOME=str(self.run_dir),
            XDG_DATA_HOME=str(self.data_dir),
            XDG_CONFIG_HOME=str(self.config_dir),
            D2_REGISTRY=str(self.registry_path),
            D2_XPLAY_HOST="127.0.0.1:24990",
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
        if self.mod_dir is not None:
            env["D2_MOD_DIR"] = str(self.mod_link_dir)
        else:
            env["D2_MOD"] = ""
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
        with _ACTIVE_LOCK:
            _ACTIVE_SESSIONS.add(self)
        if self.use_ctl:
            reply = self._read_ctl_line(timeout=15.0)
            if reply != "READY":
                raise RuntimeError(f"Expected READY from control thread, got {reply!r}")

    def alive(self) -> bool:
        return self.proc is not None and self.proc.poll() is None

    def metrics(self) -> dict[str, int | float | None]:
        if self.proc is None or not self.alive():
            return {"pid": None, "rss_kb": None, "rss_mb": None, "threads": None, "open_fds": None}
        gpid = _find_game_pid(self.proc.pid, self.binary.name, self.strace_path is not None)
        return sample_proc_metrics(gpid)

    def read_log(self, start_offset: int = 0) -> str:
        if not self.log_path.is_file():
            return ""
        with self.log_path.open("rb") as fp:
            fp.seek(start_offset)
            return fp.read().decode("utf-8", errors="replace")

    def log_size(self) -> int:
        return self.log_path.stat().st_size if self.log_path.is_file() else 0

    def check_clean_log(
        self,
        *,
        repo_dir: pathlib.Path | None = DEFAULT_REPO_DIR,
        built_commit: str = "HEAD",
        baseline_commit: str = sanitizer_mod.DEFAULT_BASELINE_COMMIT,
        offline_sites: set[tuple[str, int, str]] | None = None,
    ) -> list[str]:
        return filter_sanitizer_hits(
            self.read_log(),
            repo_dir=repo_dir,
            built_commit=built_commit,
            baseline_commit=baseline_commit,
            offline_sites=offline_sites,
        )[0]

    def classify_log(
        self,
        *,
        repo_dir: pathlib.Path | None = DEFAULT_REPO_DIR,
        built_commit: str = "HEAD",
        baseline_commit: str = sanitizer_mod.DEFAULT_BASELINE_COMMIT,
        offline_sites: set[tuple[str, int, str]] | None = None,
    ) -> tuple[list[str], dict]:
        return filter_sanitizer_hits(
            self.read_log(),
            repo_dir=repo_dir,
            built_commit=built_commit,
            baseline_commit=baseline_commit,
            offline_sites=offline_sites,
        )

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

    def info(self, channel: str) -> dict[str, int]:
        return _parse_info_reply(self.ctl(f"info {channel}"))

    def active(self) -> bool:
        return self.ctl("active") == "ACTIVE 1"

    def wait_channel_state(self, channel: str, want_state: int, timeout: float = 20.0) -> dict[str, int]:
        deadline = time.monotonic() + timeout
        last: dict[str, int] = {}
        while time.monotonic() < deadline:
            last = self.info(channel)
            if last.get("state") == want_state:
                return last
            time.sleep(0.05)
        raise TimeoutError(f"Timed out waiting for {channel} state={want_state} (last={last})")

    def wait_inactive(self, timeout: float = 10.0) -> bool:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if not self.active():
                return True
            time.sleep(0.05)
        return False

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

    def click(self, xy: tuple[int, int], wait: float = 0.6, *, delay_ms: int = 450) -> None:
        self.say(self.click_steps(*xy, delay_ms=delay_ms))
        time.sleep((delay_ms + 200) / 1000.0 + wait)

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
        try:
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
        finally:
            with _ACTIVE_LOCK:
                _ACTIVE_SESSIONS.discard(self)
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


def _signin_to_chars(sess: RealmSession, *, saved: bool = False) -> None:
    sess.click(TITLE_ONLINE_REALM_XY, 0.5)
    if saved:
        sess.click(REALM_CHOOSER_SAVED_XY, 0.2)
    else:
        sess.click(REALM_CHOOSER_LINK_XY, 0.4)
        time.sleep(0.4)
        sess.say("+0 type K7M4P2W9")
        time.sleep(0.3)
        sess.click(REALM_NEXT_XY, 0.2)
    sess.wait_channel_state("bnet", 2, timeout=20.0)
    sess.wait_channel_state("realm", 2, timeout=20.0)
    time.sleep(0.8)


def _chars_to_lobby(sess: RealmSession) -> None:
    sess.click(CHAR_STUBBY_XY, 0.2)
    sess.click(CHAR_OK_XY, 1.8)


def _lobby_enter_game(sess: RealmSession, mode: str, game_name: str = "walk") -> None:
    if mode == "create":
        sess.click(LOBBY_CREATE_XY, 0.4)
        sess.click(LOBBY_GAMENAME_XY, 0.1)
        sess.say(f"+0 type {game_name}")
        time.sleep(0.3)
        sess.click(LOBBY_GO_XY, 0.2)
    else:
        sess.click(LOBBY_JOIN_XY, 1.0)
        sess.click(LOBBY_FIRSTGAME_XY, 0.6)
        sess.click(LOBBY_GO_XY, 0.2)
    deadline = time.monotonic() + 20.0
    last: dict[str, int] = {}
    while time.monotonic() < deadline:
        last = sess.info("game")
        if last.get("state") == 2:
            return
        if last.get("state") == 3:
            raise RuntimeError(f"Game channel ended while opening (mode={mode}, info={last})")
        time.sleep(0.05)
    raise TimeoutError(f"Timed out waiting for game state=2 (last={last})")


def _leave_game_to_lobby(sess: RealmSession) -> None:
    sess.say("+0 key Escape")
    time.sleep(0.7)
    sess.click(ESC_SAVE_EXIT_XY, 1.6)
    sess.wait_channel_state("game", 0, timeout=15.0)
    sess.wait_channel_state("realm", 2, timeout=20.0)


def _lobby_exit_to_title(sess: RealmSession) -> None:
    sess.click(LOBBY_QUIT_XY, 1.2)
    sess.click(CHAR_EXIT_XY, 0.8)
    if not sess.wait_inactive(timeout=10.0):
        raise RuntimeError("RealmLink still active after EXIT to title")
    for ch in ("bnet", "realm", "game"):
        st = sess.info(ch).get("state")
        if st != 0:
            raise RuntimeError(f"Channel {ch} still in state {st} on title")


def run_single_player_check(binary: pathlib.Path, mpq_dir: pathlib.Path, out_dir: pathlib.Path, label: str = "vanilla") -> dict:
    """Flag-off single-player proof: title -> create hero -> walk -> Esc -> Save & Exit -> title."""
    t0 = time.monotonic()
    shots: dict[str, str] = {}
    with RealmSession(binary=binary, mpq_dir=mpq_dir, run_dir=out_dir) as sess:
        sess.start()
        title_img = sess.reach_title_menu(out_dir / f"{label}_01_title.png")
        shots["title"] = str(title_img)

        sess.click_and_wait_change(*TITLE_SINGLE_PLAYER_XY, title_img, delay_ms=100)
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
        sess.click_and_wait_change(*TITLE_SINGLE_PLAYER_XY, back_title, delay_ms=150)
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


def run_offline_asan_baseline(
    binary: pathlib.Path,
    mpq_dir: pathlib.Path,
    out_dir: pathlib.Path,
    *,
    seconds: int = 60,
    repo_dir: pathlib.Path = DEFAULT_REPO_DIR,
    built_commit: str = "HEAD",
    baseline_commit: str = sanitizer_mod.DEFAULT_BASELINE_COMMIT,
) -> dict:
    """Plays a 60s offline single-player game (walk, item drop/pickup, town/exit/fight) to capture offline UBSAN sites."""
    t0 = time.monotonic()
    out_dir.mkdir(parents=True, exist_ok=True)
    shots: dict[str, str] = {}
    with RealmSession(binary=binary, mpq_dir=mpq_dir, run_dir=out_dir / "proc") as sess:
        sess.start(seed=12345)
        title_img = sess.reach_title_menu(out_dir / "offline_01_title.png")
        shots["title"] = str(title_img)

        sess.click_and_wait_change(*TITLE_SINGLE_PLAYER_XY, title_img, delay_ms=100)
        sess.say([
            "+200 move 100 340",
            "+350 click 100 340",
            "+800 type OfflineBase",
            "+1200 click 690 570",
        ])

        deadline = time.monotonic() + 45.0
        ingame_png = out_dir / "offline_02_ingame.png"
        while time.monotonic() < deadline:
            got = sess.shot(ingame_png, timeout=20.0, as_png=True)
            if is_ingame_hud(got):
                break
            time.sleep(0.15)
        else:
            raise TimeoutError("Offline baseline did not reach in-game HUD")
        shots["ingame"] = str(ingame_png)

        play_end = time.monotonic() + seconds

        # Open inventory, lift starting Buckler (685, 130), drop on ground (240, 310), close inventory, and pick back up.
        sess.say(["+100 key i"])
        time.sleep(0.8)
        shots["inv_open"] = str(sess.shot(out_dir / "offline_03_inv_open.png", as_png=True))
        sess.say([
            "+100 move 685 130", "+180 down 685 130", "+260 up 685 130",
            "+600 move 240 310", "+680 down 240 310", "+760 up 240 310",
            "+1200 key i",
        ])
        time.sleep(2.0)
        shots["dropped"] = str(sess.shot(out_dir / "offline_04_dropped.png", as_png=True))
        # Walk to dropped item & click to pick up (also try clicking near feet where dropped items land).
        sess.say([
            "+100 move 390 295", "+180 down 390 295", "+260 up 390 295",
            "+600 move 350 310", "+680 down 350 310", "+760 up 350 310",
            "+1100 move 240 310", "+1180 down 240 310", "+1260 up 240 310",
        ])
        time.sleep(2.0)

        # Toggle automap briefly, walk toward camp exits/waypoint/Blood Moor, interact and attack monsters for the rest of 60s.
        sess.say(["+100 key Tab", "+600 key Tab"])
        time.sleep(1.0)
        waypoints = [
            # Head out of camp toward NE/NW/SE/SW edges to traverse town, waypoint/doors, and Blood Moor.
            (680, 150), (680, 150), (680, 150), (680, 180),
            (650, 220), (600, 170), (500, 200), (680, 140),
            (130, 150), (130, 150), (130, 150), (160, 220),
            (140, 440), (140, 440), (660, 440), (660, 440),
        ]
        step = 0
        mid_shot_taken = False
        while time.monotonic() < play_end:
            if not sess.alive():
                raise RuntimeError("Offline baseline process exited during 60s play")
            wx, wy = waypoints[step % len(waypoints)]
            # Walk, then click nearby targets/objects/monsters (left attack + right throw/skill).
            sess.say([
                f"+0 move {wx} {wy}",
                f"+80 down {wx} {wy}",
                f"+1400 up {wx} {wy}",
                f"+1600 move {max(80, min(720, wx + (40 if step % 2 == 0 else -40)))} {max(80, min(480, wy + 20))}",
                f"+1700 click {max(80, min(720, wx + (40 if step % 2 == 0 else -40)))} {max(80, min(480, wy + 20))}",
            ])
            step += 1
            rem = play_end - time.monotonic()
            if not mid_shot_taken and rem <= seconds / 2:
                time.sleep(min(2.0, max(0.2, rem)))
                shots["walk_fight"] = str(sess.shot(out_dir / "offline_05_walk_fight.png", as_png=True))
                mid_shot_taken = True
            elif rem > 0:
                time.sleep(min(2.2, rem))

        sess.say("+0 key Escape")
        esc_png = out_dir / "offline_06_esc.png"
        deadline = time.monotonic() + 15.0
        while time.monotonic() < deadline:
            got = sess.shot(esc_png, timeout=10.0, as_png=True)
            if is_esc_menu(got):
                break
            time.sleep(0.15)
        else:
            raise TimeoutError("Offline baseline Esc menu did not open")
        shots["esc"] = str(esc_png)

        sess.say(f"+100 click {ESC_SAVE_EXIT_XY[0]} {ESC_SAVE_EXIT_XY[1]}")
        save_file = sess.data_dir / "Diablo II" / "Save" / "OfflineBase.d2s"
        deadline = time.monotonic() + 25.0
        while time.monotonic() < deadline:
            if save_file.is_file() and save_file.stat().st_size > 100:
                break
            time.sleep(0.1)
        else:
            raise TimeoutError(f"Offline baseline did not write {save_file.name}")

        time.sleep(0.8)
        shots["title_after"] = str(sess.shot(out_dir / "offline_07_title_after.png", as_png=True))
        rc = sess.stop(clean_exit=True)
        log_text = sess.read_log()

    baseline_path = out_dir / "offline_ubsan.json"
    saved = sanitizer_mod.save_offline_baseline(
        baseline_path,
        built_commit=built_commit,
        baseline_commit=baseline_commit,
        log_text=log_text,
        meta={
            "binary": str(binary),
            "seconds": seconds,
            "save_bytes": save_file.stat().st_size if save_file.is_file() else 0,
            "exit_code": rc,
        },
    )
    san_hits, san_rep = filter_sanitizer_hits(
        log_text,
        repo_dir=repo_dir,
        built_commit=built_commit,
        baseline_commit=baseline_commit,
        offline_sites=sanitizer_mod.load_offline_baseline(baseline_path),
    )
    return {
        "ok": rc == 0 and save_file.is_file() and san_rep["ok"],
        "exit_code": rc,
        "seconds": seconds,
        "elapsed_s": round(time.monotonic() - t0, 2),
        "save_file": str(save_file),
        "save_bytes": save_file.stat().st_size if save_file.is_file() else 0,
        "offline_ubsan_path": str(baseline_path),
        "offline_ubsan_site_count": saved["site_count"],
        "sanitizer_or_crash_hits": san_hits,
        "sanitizer_report": san_rep,
        "shots": shots,
    }


def run_play_loop(
    ctl_binary: pathlib.Path,
    mpq_dir: pathlib.Path,
    out_dir: pathlib.Path,
    *,
    cycles: int = 10,
    seconds: int = 60,
    strict: bool = False,
    trial: bool = False,
    rehearsal: bool = False,
    mod_dir: pathlib.Path | None = None,
    strace_path: pathlib.Path | None = None,
    offline_ubsan_path: pathlib.Path | None = None,
    repo_dir: pathlib.Path = DEFAULT_REPO_DIR,
    built_commit: str = "HEAD",
    baseline_commit: str = sanitizer_mod.DEFAULT_BASELINE_COMMIT,
) -> dict:
    """Runs (a): N rounds of sign-in -> chars -> lobby -> create/join -> play S seconds -> leave -> title in ONE process."""
    t0 = time.monotonic()
    cycle_results: list[dict] = []
    shots: dict[str, str] = {}
    world_seconds = max(seconds + 30, 90)
    base_stub = f"delay=20 seconds={world_seconds}"
    strict_stub = _with_strict(base_stub, strict)
    metrics_start: dict[str, int | float | None] = {}

    with RealmSession(
        binary=ctl_binary,
        mpq_dir=mpq_dir,
        run_dir=out_dir / "proc",
        use_ctl=True,
        stub_script=base_stub,
        mod_dir=mod_dir,
        strace_path=strace_path,
    ) as sess:
        sess.start()
        title_img = sess.reach_title_menu(out_dir / "play_00_title.png")
        shots["title_start"] = str(title_img)
        metrics_start = sess.metrics()

        for i in range(cycles):
            ct0 = time.monotonic()
            mode = "create" if (i % 2 == 0) else "join"
            faults: list[str] = []
            round_metrics: dict[str, int | float | None] = {}
            try:
                # Non-release builds carry an all-zero fingerprint; keep strict=1 active for every game open, not xp_open.
                if strict:
                    sess.ctl(f"script {base_stub}")
                _signin_to_chars(sess, saved=(i > 0))
                if strict:
                    r_st = sess.ctl(f"script {strict_stub}")
                    if not r_st.startswith("OK"):
                        raise RuntimeError(f"Enabling strict=1 failed: {r_st}")
                if i == 0:
                    shots["c0_chars"] = str(sess.shot(out_dir / "play_c0_chars.png", as_png=True))
                _chars_to_lobby(sess)
                if i == 0:
                    shots["c0_lobby"] = str(sess.shot(out_dir / "play_c0_lobby.png", as_png=True))

                _lobby_enter_game(sess, mode=mode, game_name=f"play{i + 1}")
                if sess.info("realm").get("state") != 0:
                    faults.append("REALM not closed in game")

                # Wait for live HUD before timing gameplay.
                hud_deadline = time.monotonic() + 25.0
                hud_path = out_dir / f"_play_c{i}_hud.bmp"
                while time.monotonic() < hud_deadline:
                    got = sess.shot(hud_path, timeout=15.0, as_png=False)
                    if is_ingame_hud(got):
                        break
                    time.sleep(0.15)
                else:
                    faults.append("in-game HUD not reached")

                if i == 0 or i == cycles - 1:
                    shots[f"c{i}_{mode}_ingame"] = str(sess.shot(out_dir / f"play_c{i}_{mode}_ingame.png", as_png=True))

                play_end = time.monotonic() + seconds
                step = 0
                while time.monotonic() < play_end:
                    if not sess.alive():
                        faults.append("process exited during play")
                        break
                    st = sess.info("game").get("state")
                    if st != 2:
                        faults.append(f"game channel ended early (info={sess.info('game')})")
                        break
                    tx = 560 if (step % 2 == 0) else 240
                    sess.say([f"+0 down {tx} 280", f"+250 up {tx} 280"])
                    step += 1
                    rem = play_end - time.monotonic()
                    if rem > 0:
                        time.sleep(min(2.5, rem))

                _leave_game_to_lobby(sess)
                _lobby_exit_to_title(sess)
                round_metrics = sess.metrics()
                if i == cycles - 1:
                    shots["title_end"] = str(sess.shot(out_dir / "play_title_end.png", as_png=True))
                    if strict:
                        sess.ctl(f"script {base_stub}")
                    sess.click(TITLE_ONLINE_REALM_XY, 0.5)
                    if not sess.active():
                        faults.append("title menu did not open Online Realm after final round")
                    sess.click(REALM_BACK_XY, 0.5)
                    if not sess.wait_inactive(timeout=8.0):
                        faults.append("RealmLink did not clear after final title check")
            except Exception as exc:
                faults.append(repr(exc)[:300])
                round_metrics = sess.metrics()

            cycle_results.append({
                "cycle": i + 1,
                "mode": mode,
                "play_seconds": seconds,
                "ok": len(faults) == 0,
                "faults": faults,
                "elapsed_s": round(time.monotonic() - ct0, 2),
                "metrics": round_metrics,
            })
            if faults:
                break

        rc = sess.stop(clean_exit=True)
        offline_sites = sanitizer_mod.load_offline_baseline(offline_ubsan_path) if offline_ubsan_path else set()
        san_hits, san_rep = sess.classify_log(
            repo_dir=repo_dir,
            built_commit=built_commit,
            baseline_commit=baseline_commit,
            offline_sites=offline_sites,
        )

    passed = sum(1 for c in cycle_results if c["ok"])
    res = {
        "ok": rc == 0 and not san_hits and passed == cycles,
        "rehearsal": rehearsal,
        "trial": trial,
        "strict": strict,
        "mod_dir": str(mod_dir) if mod_dir is not None else None,
        "cycles_requested": cycles,
        "cycles_passed": passed,
        "seconds": seconds,
        "exit_code": rc,
        "elapsed_s": round(time.monotonic() - t0, 2),
        "sanitizer_or_crash_hits": san_hits,
        "sanitizer_report": san_rep,
        "metrics_start": metrics_start,
        "cycles": cycle_results,
        "shots": shots,
    }
    if strace_path is not None:
        raw = strace_path.read_text(encoding="utf-8", errors="replace") if strace_path.is_file() else ""
        strace_rep = strace_check.analyze_strace_text(raw)
        strace_rep["trace_file"] = str(strace_path)
        res["strace"] = strace_rep
        res["ok"] = res["ok"] and strace_rep["ok"]
    return res


def run_strace_realm_check(
    binary: pathlib.Path,
    mpq_dir: pathlib.Path,
    out_dir: pathlib.Path,
    *,
    seconds: int = 5,
    strict: bool = False,
) -> dict:
    """Runs unmodified diablo2 under strace -f through a full realm round: sign-in -> chars -> lobby -> create -> play -> leave -> title."""
    t0 = time.monotonic()
    trace_file = out_dir / "realm_run.strace"
    shots: dict[str, str] = {}
    stub = _with_strict(f"delay=20 seconds={max(seconds + 30, 60)}", strict)
    with RealmSession(
        binary=binary,
        mpq_dir=mpq_dir,
        run_dir=out_dir / "proc",
        stub_script=stub,
        strace_path=trace_file,
    ) as sess:
        sess.start()
        title_img = sess.reach_title_menu(out_dir / "strace_01_title.png")
        shots["title"] = str(title_img)

        sess.click(TITLE_ONLINE_REALM_XY, 0.5)
        shots["chooser"] = str(sess.shot(out_dir / "strace_02_chooser.png", as_png=True))
        sess.click(REALM_CHOOSER_LINK_XY, 0.4)
        time.sleep(0.4)
        sess.say("+0 type K7M4P2W9")
        time.sleep(0.3)
        sess.click(REALM_NEXT_XY, 1.5)
        shots["chars"] = str(sess.shot(out_dir / "strace_03_chars.png", as_png=True))

        sess.click(CHAR_STUBBY_XY, 0.2)
        sess.click(CHAR_OK_XY, 1.8)
        shots["lobby"] = str(sess.shot(out_dir / "strace_04_lobby.png", as_png=True))

        sess.click(LOBBY_CREATE_XY, 0.4)
        sess.click(LOBBY_GAMENAME_XY, 0.1)
        sess.say("+0 type stracegame")
        time.sleep(0.3)
        sess.click(LOBBY_GO_XY, 0.5)

        hud_deadline = time.monotonic() + 25.0
        ingame_png = out_dir / "strace_05_ingame.png"
        while time.monotonic() < hud_deadline:
            got = sess.shot(ingame_png, timeout=15.0, as_png=True)
            if is_ingame_hud(got):
                break
            time.sleep(0.15)
        else:
            raise TimeoutError("Strace realm round did not reach in-game HUD")
        shots["ingame"] = str(ingame_png)

        time.sleep(seconds)
        sess.say("+0 key Escape")
        time.sleep(0.7)
        sess.click(ESC_SAVE_EXIT_XY, 2.0)
        sess.click(LOBBY_QUIT_XY, 1.2)
        sess.click(CHAR_EXIT_XY, 1.0)
        shots["title_after"] = str(sess.shot(out_dir / "strace_06_title_after.png", as_png=True))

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


def run_broken_frames(
    ctl_binary: pathlib.Path,
    mpq_dir: pathlib.Path,
    out_dir: pathlib.Path,
    *,
    strict: bool = False,
    rehearsal: bool = False,
) -> dict:
    """Runs (c): injects each malformed game frame via xp_stub_receive while playing; game ends with PROTOCOL, process lives."""
    t0 = time.monotonic()
    frames = phases_mod.broken_frame_cases()
    results: list[dict] = []
    shots: dict[str, str] = {}
    base_stub = "delay=20 seconds=60"
    strict_stub = _with_strict(base_stub, strict)

    with RealmSession(
        binary=ctl_binary,
        mpq_dir=mpq_dir,
        run_dir=out_dir / "proc",
        use_ctl=True,
        stub_script=base_stub,
    ) as sess:
        sess.start()
        sess.reach_title_menu(out_dir / "bf_00_title.png")
        _signin_to_chars(sess, saved=False)
        if strict:
            sess.ctl(f"script {strict_stub}")
        _chars_to_lobby(sess)

        for idx, fc in enumerate(frames):
            ft0 = time.monotonic()
            faults: list[str] = []
            try:
                _lobby_enter_game(sess, mode="create", game_name=f"bf{idx + 1}")
                hud_deadline = time.monotonic() + 20.0
                probe = out_dir / "_bf_hud.bmp"
                while time.monotonic() < hud_deadline:
                    got = sess.shot(probe, timeout=15.0, as_png=False)
                    if is_ingame_hud(got):
                        break
                    time.sleep(0.15)
                else:
                    faults.append("HUD not reached before injecting broken frame")

                log_off = sess.log_size()
                rep = sess.ctl(f"recv game {fc.frame_hex}")
                if not rep.startswith("OK"):
                    faults.append(f"recv failed: {rep}")

                # Wait for game channel to end (state 3 or 0) without hanging.
                end_deadline = time.monotonic() + 12.0
                while time.monotonic() < end_deadline:
                    if not sess.alive():
                        faults.append("process died on broken frame")
                        break
                    if sess.info("game").get("state") in (0, 3):
                        break
                    time.sleep(0.05)
                else:
                    faults.append("game did not end on broken frame")

                time.sleep(0.8)
                if idx == 0 or idx == len(frames) - 1:
                    shots[fc.id] = str(sess.shot(out_dir / f"bf_{idx:02d}_{fc.id}.png", as_png=True))
                log_chunk = sess.read_log(log_off)
                if "Realm: the game ends, reason 2" not in log_chunk and "Realm: the connection ends:" not in log_chunk:
                    faults.append("log missing protocol end message")

                # Dismiss the in-game end box and verify lobby returns cleanly.
                sess.say("+0 key Return")
                time.sleep(1.5)
                sess.wait_channel_state("realm", 2, timeout=15.0)
            except Exception as exc:
                faults.append(repr(exc)[:300])

            results.append({
                "id": fc.id,
                "description": fc.description,
                "ok": len(faults) == 0,
                "faults": faults,
                "elapsed_s": round(time.monotonic() - ft0, 2),
            })
            if faults and not sess.alive():
                break

        if sess.alive():
            try:
                _lobby_exit_to_title(sess)
            except Exception:
                pass
        rc = sess.stop(clean_exit=True)
        san_hits = sess.check_clean_log()

    passed = sum(1 for r in results if r["ok"])
    return {
        "ok": rc == 0 and not san_hits and passed == len(frames),
        "rehearsal": rehearsal,
        "strict": strict,
        "total": len(frames),
        "passed": passed,
        "failed": len(frames) - passed,
        "exit_code": rc,
        "elapsed_s": round(time.monotonic() - t0, 2),
        "sanitizer_or_crash_hits": san_hits,
        "cases": results,
        "shots": shots,
    }


def _return_to_title_from_error_or_chars(sess: RealmSession) -> bool:
    """Returns from RealmScreens error/chooser or engine char list to title without pressing Escape on title."""
    for _ in range(5):
        if not sess.active():
            return True
        if sess.info("realm").get("state") == 2:
            sess.click(CHAR_EXIT_XY, 0.6)
        else:
            sess.click(REALM_BACK_XY, 0.5)
        if sess.wait_inactive(timeout=1.5):
            return True
    return not sess.active()


def run_cut_cases_bnet_realm(
    ctl_binary: pathlib.Path,
    mpq_dir: pathlib.Path,
    out_dir: pathlib.Path,
    cases: list[phases_mod.CutCase],
    *,
    strict: bool = False,
    capture_shots_for: set[str] | None = None,
) -> dict:
    """Runs bnet_open and realm_open cut/hang/reason cases on the new PATH.md flow in ONE process."""
    t0 = time.monotonic()
    results: list[dict] = []
    shots: dict[str, str] = {}
    capture_set = capture_shots_for or {
        "bnet_open_hang", "bnet_open_bad_code", "bnet_open_certificate",
        "realm_open_hang", "realm_open_unavailable",
    }
    good_script = _with_strict("delay=20 seconds=60", strict)

    with RealmSession(
        binary=ctl_binary,
        mpq_dir=mpq_dir,
        run_dir=out_dir / "proc",
        use_ctl=True,
        stub_script=good_script,
    ) as sess:
        sess.start()
        sess.reach_title_menu(out_dir / "cuts_00_title.png")
        if sess.active():
            raise RuntimeError("Expected RealmLink inactive on title menu")

        for idx, case in enumerate(cases):
            c_t0 = time.monotonic()
            for f in sess.xplay_dir.glob("*"):
                if f.is_file():
                    f.unlink()
            sess.ctl(f"script {good_script}")
            sess.click(TITLE_ONLINE_REALM_XY, 0.5)
            if not sess.active():
                raise RuntimeError(f"Case {case.id}: RealmLink not active in chooser")

            r_script = sess.ctl(f"script {_with_strict(case.stub_script, strict)}")
            if not r_script.startswith("OK"):
                raise RuntimeError(f"Case {case.id}: script failed: {r_script}")

            sess.click(REALM_CHOOSER_LINK_XY, 0.4)
            time.sleep(0.4)
            sess.say("+0 type K7M4P2W9")
            time.sleep(0.3)
            sess.click(REALM_NEXT_XY, 0.2)

            deadline = time.monotonic() + case.timeout_s
            info: dict[str, int] = {}
            while time.monotonic() < deadline:
                info = sess.info(case.channel)
                if info.get("state") == 3:
                    break
                time.sleep(0.05)

            expected_code = phases_mod.XP_REASONS[case.expected_reason][0]
            time.sleep(0.6)
            if case.id in capture_set:
                shots[case.id] = str(sess.shot(out_dir / f"cut_{idx:02d}_{case.id}.png", as_png=True))

            # For realm_open failures, engine is at the character list showing the error (EXIT returns to title);
            # for bnet_open failures, RealmScreens shows the error screen (BACK returns to title).
            if case.phase == "realm_open":
                sess.click(CHAR_EXIT_XY, 0.8)
                returned = sess.wait_inactive(timeout=6.0)
            else:
                returned = _return_to_title_from_error_or_chars(sess)

            # Prove same-process recovery by signing in cleanly and exiting back to title.
            for f in sess.xplay_dir.glob("*"):
                if f.is_file():
                    f.unlink()
            sess.ctl(f"script {good_script}")
            _signin_to_chars(sess, saved=False)
            bnet_ok = sess.info("bnet")
            realm_ok = sess.info("realm")
            sess.click(CHAR_EXIT_XY, 0.8)
            recovered = bnet_ok.get("state") == 2 and realm_ok.get("state") == 2 and sess.wait_inactive(timeout=8.0)

            got_reason = info.get("reason")
            reason_ok = (got_reason == expected_code) or (case.expected_reason == "INTERNAL" and info.get("state") in (0, 3))
            case_ok = reason_ok and returned and recovered
            results.append({
                "id": case.id,
                "phase": case.phase,
                "channel": case.channel,
                "kind": case.kind,
                "expected_reason": case.expected_reason,
                "expected_code": expected_code,
                "got_info": info,
                "returned_to_title": returned,
                "recovered_in_same_process": recovered,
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


def main(argv: list[str] | None = None) -> int:
    _install_signal_cleanup()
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

    p_st = sub.add_parser("strace", help="Run (d) strace zero-socket check over a full realm round")
    p_st.add_argument("--bin", type=pathlib.Path, required=True)
    p_st.add_argument("--mpq", type=pathlib.Path, required=True)
    p_st.add_argument("--out", type=pathlib.Path, required=True)
    p_st.add_argument("--seconds", type=int, default=5)
    p_st.add_argument("--strict", action="store_true")
    p_st.add_argument("--rehearsal", action="store_true")

    p_cuts = sub.add_parser("cuts", help="Run (b) bnet_open/realm_open cut/hang/reason phase scripts")
    p_cuts.add_argument("--ctl-bin", type=pathlib.Path, required=True)
    p_cuts.add_argument("--mpq", type=pathlib.Path, required=True)
    p_cuts.add_argument("--out", type=pathlib.Path, required=True)
    p_cuts.add_argument("--phase", default="all", help="Filter by phase or 'all'")
    p_cuts.add_argument("--workers", type=int, default=1)
    p_cuts.add_argument("--strict", action="store_true")

    p_mat = sub.add_parser("matrix", help="Print phase matrix counts")
    p_mat.add_argument("--json", action="store_true")

    p_off = sub.add_parser("offline-asan-baseline", help="Play 60s offline single-player on checker build to record offline UBSAN sites")
    p_off.add_argument("--bin", type=pathlib.Path, required=True)
    p_off.add_argument("--mpq", type=pathlib.Path, required=True)
    p_off.add_argument("--out", type=pathlib.Path, required=True)
    p_off.add_argument("--seconds", type=int, default=60)
    p_off.add_argument("--repo", type=pathlib.Path, default=DEFAULT_REPO_DIR)
    p_off.add_argument("--built-commit", default="HEAD")
    p_off.add_argument("--baseline-commit", default=sanitizer_mod.DEFAULT_BASELINE_COMMIT)

    p_play = sub.add_parser("play-loop", help="Run (a) N rounds of sign-in/charlist/create+join/play/leave in one process")
    p_play.add_argument("--ctl-bin", type=pathlib.Path, required=True)
    p_play.add_argument("--mpq", type=pathlib.Path, required=True)
    p_play.add_argument("--mod-dir", type=pathlib.Path, default=None)
    p_play.add_argument("--out", type=pathlib.Path, required=True)
    p_play.add_argument("--cycles", type=int, default=10)
    p_play.add_argument("--seconds", type=int, default=60)
    p_play.add_argument("--strict", action="store_true")
    p_play.add_argument("--trial", action="store_true")
    p_play.add_argument("--rehearsal", action="store_true")
    p_play.add_argument("--strace", action="store_true")
    p_play.add_argument("--offline-ubsan", type=pathlib.Path, default=None)
    p_play.add_argument("--repo", type=pathlib.Path, default=DEFAULT_REPO_DIR)
    p_play.add_argument("--built-commit", default="HEAD")
    p_play.add_argument("--baseline-commit", default=sanitizer_mod.DEFAULT_BASELINE_COMMIT)

    p_bf = sub.add_parser("broken-frames", help="Run (c) broken frames via xp_stub_receive while playing")
    p_bf.add_argument("--ctl-bin", type=pathlib.Path, required=True)
    p_bf.add_argument("--mpq", type=pathlib.Path, required=True)
    p_bf.add_argument("--out", type=pathlib.Path, required=True)
    p_bf.add_argument("--strict", action="store_true")
    p_bf.add_argument("--rehearsal", action="store_true")

    p_walks = sub.add_parser("walks", help="Run all 32 walk cases (29 from walk.py + 3 new)")
    p_walks.add_argument("--ctl-bin", type=pathlib.Path, required=True)
    p_walks.add_argument("--mpq", type=pathlib.Path, required=True)
    p_walks.add_argument("--out", type=pathlib.Path, required=True)
    p_walks.add_argument("-j", "--workers", type=int, default=2)
    p_walks.add_argument("--strict", action="store_true")
    p_walks.add_argument("--slow", type=float, default=1.0)
    p_walks.add_argument("cases", nargs="*")

    ns = ap.parse_args(argv)

    if ns.cmd == "matrix":
        print(json.dumps(phases_mod.phase_summary(), indent=2))
        return 0

    if ns.cmd == "walks":
        import walks as walks_mod

        ns.out.mkdir(parents=True, exist_ok=True)
        res = walks_mod.run_walks(
            binary=ns.ctl_bin,
            mpq_dir=ns.mpq,
            out_dir=ns.out,
            names=ns.cases or None,
            workers=max_parallel_games(ns.ctl_bin, ns.workers),
            strict=ns.strict,
            slow=ns.slow,
        )
        (ns.out / "result.json").write_text(json.dumps(res, indent=2), encoding="utf-8")
        return 0 if res["ok"] else 1

    if ns.cmd == "offline-asan-baseline":
        ns.out.mkdir(parents=True, exist_ok=True)
        res = run_offline_asan_baseline(
            ns.bin,
            ns.mpq,
            ns.out,
            seconds=ns.seconds,
            repo_dir=ns.repo,
            built_commit=ns.built_commit,
            baseline_commit=ns.baseline_commit,
        )
        (ns.out / "result.json").write_text(json.dumps(res, indent=2), encoding="utf-8")
        print(json.dumps(res, indent=2))
        return 0 if res["ok"] else 1

    if ns.cmd == "play-loop":
        ns.out.mkdir(parents=True, exist_ok=True)
        st_path = (ns.out / "play_loop.strace") if ns.strace else None
        res = run_play_loop(
            ns.ctl_bin,
            ns.mpq,
            ns.out,
            cycles=ns.cycles,
            seconds=ns.seconds,
            strict=ns.strict,
            trial=ns.trial,
            rehearsal=ns.rehearsal,
            mod_dir=ns.mod_dir,
            strace_path=st_path,
            offline_ubsan_path=ns.offline_ubsan,
            repo_dir=ns.repo,
            built_commit=ns.built_commit,
            baseline_commit=ns.baseline_commit,
        )
        (ns.out / "result.json").write_text(json.dumps(res, indent=2), encoding="utf-8")
        print(json.dumps(res, indent=2))
        return 0 if res["ok"] else 1

    if ns.cmd == "broken-frames":
        ns.out.mkdir(parents=True, exist_ok=True)
        res = run_broken_frames(ns.ctl_bin, ns.mpq, ns.out, strict=ns.strict, rehearsal=ns.rehearsal)
        (ns.out / "result.json").write_text(json.dumps(res, indent=2), encoding="utf-8")
        print(json.dumps(res, indent=2))
        return 0 if res["ok"] else 1

    if ns.cmd == "singleplayer":
        res = run_single_player_check(ns.bin, ns.mpq, ns.out, label=ns.label)
        (ns.out / "result.json").write_text(json.dumps(res, indent=2), encoding="utf-8")
        print(json.dumps(res, indent=2))
        return 0 if res["ok"] else 1

    if ns.cmd == "strace":
        ns.out.mkdir(parents=True, exist_ok=True)
        res = run_strace_realm_check(ns.bin, ns.mpq, ns.out, seconds=ns.seconds, strict=ns.strict)
        res["rehearsal"] = ns.rehearsal
        (ns.out / "result.json").write_text(json.dumps(res, indent=2), encoding="utf-8")
        print(json.dumps(res, indent=2))
        return 0 if res["ok"] else 1

    if ns.cmd == "cuts":
        ns.out.mkdir(parents=True, exist_ok=True)
        all_c = [c for c in phases_mod.all_cut_cases() if c.phase in ("bnet_open", "realm_open")]
        if ns.phase != "all":
            all_c = [c for c in all_c if c.phase == ns.phase]
        workers = max_parallel_games(ns.ctl_bin, ns.workers)
        if workers > 1 and len(all_c) > 1:
            chunks = [all_c[i::workers] for i in range(workers) if all_c[i::workers]]
            parts: list[dict] = []
            with concurrent.futures.ThreadPoolExecutor(max_workers=len(chunks)) as ex:
                futs = [
                    ex.submit(run_cut_cases_bnet_realm, ns.ctl_bin, ns.mpq, ns.out / f"w{i}", ch, strict=ns.strict)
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
                "cases": all_cases,
                "shots": {k: v for p in parts for k, v in p["shots"].items()},
            }
        else:
            res = run_cut_cases_bnet_realm(ns.ctl_bin, ns.mpq, ns.out, all_c, strict=ns.strict)
        (ns.out / "result.json").write_text(json.dumps(res, indent=2), encoding="utf-8")
        print(json.dumps(res, indent=2))
        return 0 if res["ok"] else 1

    if ns.cmd == "baseline":
        ns.out.mkdir(parents=True, exist_ok=True)
        ct = baseline_mod.run_ctest_suite(ns.build_dir, ns.out / "ctest_home")
        py = baseline_mod.run_wifi_python_suite(ns.wifi_tests, scratch_dir=ns.out / "wifi_py_home")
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
