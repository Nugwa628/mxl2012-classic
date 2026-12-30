#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Headless runner for 1.14d realm hooks verification: walks, play-loop, cuts, broken frames, strace, and baseline."""

from __future__ import annotations

import argparse
import atexit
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
from dataclasses import dataclass, field, replace

from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import baseline as baseline_mod
import phases as phases_mod
import sanitizer as sanitizer_mod
import strace_check
from screens import GAME_BOX, LOBBY_FOOT, _image_sig, _signature_diff, changed_pixels, image_diff_ratio, is_esc_menu, is_ingame_hud, message_faults

DEFAULT_REPO_DIR = HERE.parents[4]

MEM_LIMIT_MB = 4000
MEM_LIMIT_BYTES = MEM_LIMIT_MB * 1000 * 1000

# Desktop 800x600 coordinates matching PATH.md and walks.py.
TITLE_SPLASH_XY = (465, 307)
TITLE_SINGLE_PLAYER_XY = (400, 307)
TITLE_MULTIPLAYER_XY = (400, 355)
TITLE_ONLINE_REALM_XY = (400, 396)
REALM_USER_FIELD_XY = (485, 173)
REALM_PASS_FIELD_XY = (485, 231)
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

# Share of the title that may differ from the first picture of it: its fire and snow move.
TITLE_DIFF = 0.2
LOBBY_FOOT_PIXELS = 5000

RUN_DIR_MARK = ".realm-hooks-run"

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


def has_wifi_play(program: pathlib.Path) -> bool:
    # Without Mbed TLS (D2_WIFI_PLAY=0), MULTIPLAYER is omitted and ONLINE REALM sits at y=355 instead of y=396.
    try:
        overlap = b""
        with program.open("rb") as fp:
            while chunk := fp.read(1 << 20):
                if b"\x00MULTIPLAYER\x00" in (overlap + chunk):
                    return True
                overlap = chunk[-16:]
    except OSError:
        return True
    return False


def online_realm_xy(sess: RealmSession) -> tuple[int, int]:
    return getattr(sess, "online_realm_xy", TITLE_ONLINE_REALM_XY)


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


def prepare_run_dir(run_dir: pathlib.Path) -> None:
    """Makes an empty folder for one run; what is there goes only if an earlier run made it."""
    if run_dir.exists() and any(run_dir.iterdir()):
        if not (run_dir / RUN_DIR_MARK).is_file():
            raise RuntimeError(f"{run_dir} holds files that this tool did not make")
        shutil.rmtree(run_dir)
    run_dir.mkdir(parents=True, exist_ok=True)
    (run_dir / RUN_DIR_MARK).touch()


def _git(repo_dir: pathlib.Path, *args: str) -> str:
    return subprocess.run(["git", "-C", str(repo_dir), *args], capture_output=True, text=True, check=True).stdout.strip()


def _newest_deps(build_dir: pathlib.Path, objects: set[str]) -> dict[str, float]:
    """For each object of a ninja build, when its newest source or header changed; inf if ninja has no valid record."""
    newest: dict[str, float] = {}
    stamps: dict[str, float] = {}
    current: str | None = None
    proc = subprocess.run(["ninja", "-C", str(build_dir), "-t", "deps"], capture_output=True, text=True, check=True)
    for line in proc.stdout.splitlines():
        if not line.startswith(" "):
            name = line.split(": #deps", 1)[0]
            current = name if name in objects else None
            if current:
                newest[current] = 0.0 if line.endswith("(VALID)") else float("inf")
        elif current:
            path = line.strip()
            if path not in stamps:
                source = build_dir / path
                stamps[path] = source.stat().st_mtime if source.exists() else float("inf")
            newest[current] = max(newest[current], stamps[path])
    return newest


def stale_binaries(binaries: list[pathlib.Path]) -> list[str]:
    """Names the binaries that are older than anything ninja builds them from."""
    faults: list[str] = []
    inputs: dict[pathlib.Path, list[str]] = {}
    for binary in binaries:
        proc = subprocess.run(["ninja", "-C", str(binary.parent), "-t", "inputs", binary.name], capture_output=True, text=True)
        inputs[binary] = [x for x in proc.stdout.splitlines() if not x.startswith("ninja:")]
        if proc.returncode != 0 or not inputs[binary]:
            faults.append(f"{binary}: no ninja build that says what it is made from")
    objects = {x for found in inputs.values() for x in found if x.endswith(".o")}
    newest = _newest_deps(binaries[0].parent, objects) if objects else {}
    for binary, found in inputs.items():
        built = binary.stat().st_mtime
        sources = [x for x in found if (binary.parent / x).is_file()]
        if any((binary.parent / x).stat().st_mtime > built or newest.get(x, 0.0) > built for x in sources):
            faults.append(f"{binary}: older than its source")
    return faults


def gate_faults(repo_dir: pathlib.Path, binaries: list[pathlib.Path], engine_sha: str) -> list[str]:
    """Why a gate may not run: the source must be the named commit, clean, and the binaries built from it."""
    faults: list[str] = []
    if _git(repo_dir, "status", "--porcelain"):
        faults.append(f"{repo_dir}: the source tree is dirty")
    try:
        same = bool(engine_sha) and _git(repo_dir, "rev-parse", f"{engine_sha}^{{commit}}") == _git(repo_dir, "rev-parse", "HEAD")
    except subprocess.CalledProcessError:
        same = False
    if not same:
        faults.append(f"--engine-sha {engine_sha!r} is not the commit that is checked out")
    missing = [b for b in binaries if not b.is_file()]
    faults += [f"{b}: no such file" for b in missing]
    return faults + (stale_binaries(binaries) if binaries and not missing else [])


@dataclass(frozen=True)
class RunInfo:
    """What every result says about its run, and how a session's log is judged at the end."""

    gate: bool = False
    engine_sha: str = ""
    strict: bool = False
    offline_ubsan_path: pathlib.Path | None = None
    repo_dir: pathlib.Path = DEFAULT_REPO_DIR
    built_commit: str = "HEAD"
    baseline_commit: str = sanitizer_mod.DEFAULT_BASELINE_COMMIT

    def classify(self, log_text: str) -> dict:
        return sanitizer_mod.classify_sanitizer_log(
            log_text,
            repo_dir=self.repo_dir,
            built_commit=self.built_commit,
            baseline_commit=self.baseline_commit,
            offline_sites=sanitizer_mod.load_offline_baseline(self.offline_ubsan_path) if self.offline_ubsan_path else set(),
        )

    def finish(self, sess: "RealmSession") -> dict:
        """Ends the session; clean is false unless the game left by itself with 0 and its log holds nothing to look at."""
        rc = sess.stop(clean_exit=True)
        log_text = sess.read_log()
        report = self.classify(log_text)
        hits = sanitizer_mod.format_to_look_at(report["to_look_at"])
        if sess.is_asan and "runtime error:" not in log_text:
            hits.append("the checker reported nothing at all, not even the known sites")
        return {
            "clean": rc == 0 and not hits,
            "gate": self.gate,
            "engine_sha": self.engine_sha,
            "strict": self.strict,
            "checker_build": sess.is_asan,
            "exit_code": rc,
            "forced_stop": sess.forced_stop,
            "sanitizer_or_crash_hits": hits,
            "sanitizer_report": report,
        }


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
        self.binary = self.binary.resolve()
        self.strace_path = self.strace_path.resolve() if self.strace_path else None
        self.script_path = self.run_dir / "script.txt"
        self.log_path = self.run_dir / "log.txt"
        self.ctl_prefix = self.run_dir / "ctl"
        self.ctl_in = pathlib.Path(f"{self.ctl_prefix}.in")
        self.ctl_out = pathlib.Path(f"{self.ctl_prefix}.out")
        self.game_dir = self.run_dir / "game"
        self.mod_link_dir = self.run_dir / "mod"
        self.data_dir = self.run_dir / "data"
        self.xplay_dir = self.run_dir / "xplay_data"
        self.registry_path = self.run_dir / "Registry.ini"
        self.is_asan = is_asan_binary(self.binary)
        self.online_realm_xy = TITLE_ONLINE_REALM_XY if has_wifi_play(self.binary) else TITLE_MULTIPLAYER_XY
        self.forced_stop = False

    def start(self, seed: int = 12345, extra_args: tuple[str, ...] = ()) -> None:
        prepare_run_dir(self.run_dir)
        (self.data_dir / "Diablo II" / "Save").mkdir(parents=True, exist_ok=True)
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

        env = baseline_mod.isolated_env(self.run_dir)
        env.update(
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

        cmd = [str(self.binary), "-nogl", "-nowide", "-ns", "-seed", str(seed), *extra_args]
        if self.strace_path is not None:
            self.strace_path.parent.mkdir(parents=True, exist_ok=True)
            self.strace_path.unlink(missing_ok=True)
            cmd = strace_check.strace_command(self.strace_path, cmd)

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

    def check_clean_log(self) -> list[str]:
        return sanitizer_mod.format_to_look_at(RunInfo().classify(self.read_log())["to_look_at"])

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
        reply = self.ctl("active")
        if reply not in ("ACTIVE 0", "ACTIVE 1"):
            raise RuntimeError(f"No answer to active: {reply!r}")
        return reply == "ACTIVE 1"

    def script(self, words: str) -> None:
        reply = self.ctl(f"script {words}")
        if not reply.startswith("OK"):
            raise RuntimeError(f"The stub refused the script {words!r}: {reply}")

    def sent(self, channel: str, message: str) -> int:
        """How many messages with this id the library has taken on the channel."""
        reply = self.ctl(f"sent {channel} {message}")
        if not reply.startswith("SENT "):
            raise RuntimeError(f"No count of sent messages: {reply!r}")
        return int(reply.split()[1])

    def open_files(self) -> set[pathlib.Path]:
        """The files that the running game holds open or mapped."""
        pid = self.metrics()["pid"]
        if pid is None:
            return set()
        found: set[pathlib.Path] = set()
        for fd in pathlib.Path(f"/proc/{pid}/fd").iterdir():
            try:
                found.add(pathlib.Path(os.readlink(fd)))
            except OSError:
                continue
        for line in pathlib.Path(f"/proc/{pid}/maps").read_text(encoding="utf-8", errors="replace").splitlines():
            parts = line.split(maxsplit=5)
            if len(parts) == 6 and parts[5].startswith("/"):
                found.add(pathlib.Path(parts[5]))
        return found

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
            diff = _signature_diff(before_sig, got_sig)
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
            diff = _signature_diff(before_sig, got_sig)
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
                self.forced_stop = True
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
            # SDL turns SIGTERM into a quit event, so a game that had to be killed can still say 0.
            rc = self.proc.returncode or (128 + signal.SIGTERM if self.forced_stop else 0)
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


def submit_signin_form(
    sess: RealmSession,
    *,
    saved: bool = False,
    username: str = "Tester",
    password: str = "secret123",
    press_next: bool = True,
    next_wait: float = 0.2,
    slow: float = 1.0,
) -> None:
    if not saved:
        sess.click(REALM_USER_FIELD_XY, 0.2 * slow)
        sess.say(f"+0 type {username}")
        time.sleep(0.3 * slow)
    sess.click(REALM_PASS_FIELD_XY, 0.2 * slow)
    sess.say(f"+0 type {password}")
    time.sleep(0.3 * slow)
    if press_next:
        sess.click(REALM_NEXT_XY, next_wait * slow)


def _signin_to_chars(sess: RealmSession, *, saved: bool = False) -> None:
    sess.click(online_realm_xy(sess), 0.5)
    submit_signin_form(sess, saved=saved)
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


def run_single_player_check(
    binary: pathlib.Path,
    mpq_dir: pathlib.Path,
    out_dir: pathlib.Path,
    label: str = "vanilla",
    *,
    mod_dir: pathlib.Path | None = None,
) -> dict:
    """Flag-off single-player proof: title -> create hero -> walk -> Esc -> Save & Exit -> title."""
    t0 = time.monotonic()
    out_dir.mkdir(parents=True, exist_ok=True)
    shots: dict[str, str] = {}
    with RealmSession(binary=binary, mpq_dir=mpq_dir, run_dir=out_dir / "proc", mod_dir=mod_dir) as sess:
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
        save_root = sess.data_dir / "Diablo II"
        save_file: pathlib.Path | None = None
        deadline = time.monotonic() + 20.0
        while time.monotonic() < deadline:
            candidates = list(save_root.glob("**/Save/BaselineHero.d2s")) if save_root.is_dir() else []
            for cand in candidates:
                if cand.is_file() and cand.stat().st_size > 100:
                    save_file = cand
                    break
            if save_file is not None:
                break
            time.sleep(0.1)
        else:
            raise TimeoutError(f"Single player ({label}) did not write BaselineHero.d2s under {save_root}")

        time.sleep(0.6)
        back_title = sess.shot(out_dir / f"{label}_04_title_after.png", as_png=True)
        shots["title_after"] = str(back_title)
        title_diff = image_diff_ratio(title_img, back_title)
        sess.click_and_wait_change(*TITLE_SINGLE_PLAYER_XY, back_title, delay_ms=150)
        char_again_png = sess.shot(out_dir / f"{label}_05_charsel_after.png", as_png=True)
        shots["charsel_after"] = str(char_again_png)

        rc = sess.stop(clean_exit=True)
        san_hits = sess.check_clean_log()
        ok = rc == 0 and not san_hits and save_file is not None and save_file.is_file() and title_diff < TITLE_DIFF
        return {
            "ok": ok,
            "label": label,
            "exit_code": rc,
            "save_bytes": save_file.stat().st_size if (save_file is not None and save_file.is_file()) else 0,
            "title_diff": round(title_diff, 4),
            "sanitizer_or_crash_hits": san_hits,
            "elapsed_s": round(time.monotonic() - t0, 2),
            "shots": shots,
        }


def run_offline_asan_baseline(
    binary: pathlib.Path,
    mpq_dir: pathlib.Path,
    out_dir: pathlib.Path,
    info: RunInfo,
    *,
    seconds: int = 60,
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
            built_commit=info.built_commit,
            baseline_commit=info.baseline_commit,
            log_text=log_text,
            meta={"binary": str(binary), "seconds": seconds, "save_bytes": save_file.stat().st_size, "exit_code": rc},
        )
        res = replace(info, offline_ubsan_path=baseline_path).finish(sess)
    return {
        "ok": res.pop("clean"),
        **res,
        "seconds": seconds,
        "elapsed_s": round(time.monotonic() - t0, 2),
        "save_file": str(save_file),
        "save_bytes": save_file.stat().st_size,
        "offline_ubsan_path": str(baseline_path),
        "offline_ubsan_site_count": saved["site_count"],
        "shots": shots,
    }


def mod_only_files(mod_dir: pathlib.Path, mpq_dir: pathlib.Path) -> set[pathlib.Path]:
    """The mod folder's archives that are not the plain game's own."""
    mods, plain = ({p.resolve() for p in d.iterdir() if p.name.lower().endswith(".mpq")} for d in (mod_dir, mpq_dir))
    return mods - plain


def wait_game_hud(sess: RealmSession, picture: pathlib.Path, timeout: float = 25.0) -> pathlib.Path:
    """The picture of a visible game whose channel is open."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        got = sess.shot(picture, timeout=15.0, as_png=picture.suffix == ".png")
        if is_ingame_hud(got):
            if sess.use_ctl and sess.info("game").get("state") != 2:
                raise RuntimeError(f"The game ended before it was visible: {sess.info('game')}")
            return got
        time.sleep(0.15)
    raise TimeoutError("The game did not become visible")


def run_play_loop(
    ctl_binary: pathlib.Path,
    mpq_dir: pathlib.Path,
    out_dir: pathlib.Path,
    info: RunInfo,
    *,
    cycles: int = 10,
    seconds: int = 60,
    mod_dir: pathlib.Path | None = None,
    strace_path: pathlib.Path | None = None,
) -> dict:
    """Runs (a): N rounds of sign-in -> chars -> lobby -> create/join -> play S seconds -> leave -> title in ONE process."""
    t0 = time.monotonic()
    cycle_results: list[dict] = []
    shots: dict[str, str] = {}
    world_seconds = max(seconds + 30, 90)
    base_stub = f"delay=20 seconds={world_seconds}"
    strict_stub = _with_strict(base_stub, info.strict)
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
                sess.script(base_stub)
                _signin_to_chars(sess, saved=(i > 0))
                sess.script(strict_stub)
                if i == 0:
                    shots["c0_chars"] = str(sess.shot(out_dir / "play_c0_chars.png", as_png=True))
                _chars_to_lobby(sess)
                if i == 0:
                    shots["c0_lobby"] = str(sess.shot(out_dir / "play_c0_lobby.png", as_png=True))

                _lobby_enter_game(sess, mode=mode, game_name=f"play{i + 1}")
                if sess.info("realm").get("state") != 0:
                    faults.append("REALM not closed in game")

                wait_game_hud(sess, out_dir / f"_play_c{i}_hud.bmp")
                if mod_dir is not None:
                    unopened = mod_only_files(mod_dir, mpq_dir) - sess.open_files()
                    if unopened or not mod_only_files(mod_dir, mpq_dir):
                        faults.append(f"the mod is not loaded, not open: {sorted(p.name for p in unopened)}")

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
                    sess.script(base_stub)
                    sess.click(online_realm_xy(sess), 0.5)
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

        res = info.finish(sess)

    passed = sum(1 for c in cycle_results if c["ok"])
    res = {
        "ok": res.pop("clean") and passed == cycles,
        **res,
        "mod_dir": str(mod_dir) if mod_dir is not None else None,
        "cycles_requested": cycles,
        "cycles_passed": passed,
        "seconds": seconds,
        "elapsed_s": round(time.monotonic() - t0, 2),
        "metrics_start": metrics_start,
        "cycles": cycle_results,
        "shots": shots,
    }
    if strace_path is not None:
        res["strace"] = strace_check.analyze_strace_file(strace_path)
        res["ok"] = res["ok"] and res["strace"]["ok"]
    return res


def run_strace_realm_check(
    binary: pathlib.Path,
    mpq_dir: pathlib.Path,
    out_dir: pathlib.Path,
    info: RunInfo,
    *,
    seconds: int = 5,
) -> dict:
    """Runs unmodified diablo2 under strace -f through a full realm round: sign-in -> chars -> lobby -> create -> play -> leave -> title."""
    t0 = time.monotonic()
    trace_file = out_dir / "realm_run.strace"
    shots: dict[str, str] = {}
    faults: list[str] = []
    stub = _with_strict(f"delay=20 seconds={max(seconds + 30, 60)}", info.strict)
    with RealmSession(
        binary=binary,
        mpq_dir=mpq_dir,
        run_dir=out_dir / "proc",
        stub_script=stub,
        strace_path=trace_file,
    ) as sess:
        def picture(n: int, name: str) -> pathlib.Path:
            shots[name] = str(sess.shot(out_dir / f"strace_{n:02d}_{name}.png"))
            return pathlib.Path(shots[name])

        sess.start()
        title_img = sess.reach_title_menu(out_dir / "strace_01_title.png")
        shots["title"] = str(title_img)

        sess.click(online_realm_xy(sess), 0.5)
        picture(2, "chooser")
        submit_signin_form(sess, next_wait=1.5)
        picture(3, "chars")
        sess.click(CHAR_STUBBY_XY, 0.2)
        sess.click(CHAR_OK_XY, 1.8)
        lobby = picture(4, "lobby")
        sess.click(LOBBY_CREATE_XY, 0.4)
        sess.click(LOBBY_GAMENAME_XY, 0.1)
        sess.say("+0 type stracegame")
        time.sleep(0.3)
        sess.click(LOBBY_GO_XY, 0.5)
        shots["ingame"] = str(wait_game_hud(sess, out_dir / "strace_05_ingame.png"))

        time.sleep(seconds)
        left_at = sess.log_size()
        sess.say("+0 key Escape")
        time.sleep(0.7)
        if not is_esc_menu(picture(6, "esc")):
            faults.append("the game's menu did not open")
        sess.click(ESC_SAVE_EXIT_XY, 2.5)
        foot = changed_pixels(lobby, picture(7, "lobby_after"), LOBBY_FOOT)
        if foot > LOBBY_FOOT_PIXELS or "Realm: stub: game closed" not in sess.read_log(left_at):
            faults.append("SAVE AND EXIT GAME did not lead back to the lobby")
        sess.click(LOBBY_QUIT_XY, 1.2)
        sess.click(CHAR_EXIT_XY, 1.0)
        title_diff = image_diff_ratio(title_img, picture(8, "title_after"))
        if title_diff > TITLE_DIFF:
            faults.append(f"the title did not come back: {title_diff:.3f} of the picture differs")
        res = info.finish(sess)

    trace = strace_check.analyze_strace_file(trace_file)
    return {
        "ok": res.pop("clean") and not faults and trace["ok"],
        **res,
        "faults": faults,
        "title_diff": round(title_diff, 4),
        "elapsed_s": round(time.monotonic() - t0, 2),
        "strace": trace,
        "shots": shots,
    }


def run_broken_frames(ctl_binary: pathlib.Path, mpq_dir: pathlib.Path, out_dir: pathlib.Path, info: RunInfo) -> dict:
    """Runs (c): injects each malformed game frame via xp_stub_receive while playing; game ends with PROTOCOL, process lives."""
    t0 = time.monotonic()
    frames = phases_mod.broken_frame_cases()
    protocol = phases_mod.XP_REASONS["PROTOCOL"]
    results: list[dict] = []
    shots: dict[str, str] = {}
    way_back: list[str] = []
    base_stub = "delay=20 seconds=60"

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
        sess.script(_with_strict(base_stub, info.strict))
        _chars_to_lobby(sess)

        for idx, fc in enumerate(frames):
            ft0 = time.monotonic()
            faults: list[str] = []
            picture = out_dir / f"bf_{idx + 1:02d}_{fc.id}.png"
            log_off = sess.log_size()
            try:
                _lobby_enter_game(sess, mode="create", game_name=f"bf{idx + 1}")
                before = wait_game_hud(sess, out_dir / "_bf_hud.bmp")
                rep = sess.ctl(f"recv game {fc.frame_hex}")
                if not rep.startswith("OK"):
                    faults.append(f"recv failed: {rep}")
                end_deadline = time.monotonic() + 12.0
                while sess.info("game").get("state") not in (0, 3):
                    if time.monotonic() > end_deadline:
                        faults.append("game did not end on broken frame")
                        break
                    time.sleep(0.05)
                time.sleep(0.8)
                faults += game_end_faults(sess.read_log(log_off), protocol)
                faults += message_faults(sess, before, picture, GAME_BOX, "Return")
                shots[fc.id] = str(picture)
                sess.wait_channel_state("realm", 2, timeout=15.0)
                time.sleep(0.8)
            except Exception as exc:
                faults.append(repr(exc)[:300])

            results.append({
                "id": fc.id,
                "description": fc.description,
                "ok": len(faults) == 0,
                "faults": faults,
                "elapsed_s": round(time.monotonic() - ft0, 2),
            })
            if not sess.alive():
                break

        try:
            _lobby_exit_to_title(sess)
        except Exception as exc:
            way_back.append(f"no way back to the title: {exc!r}"[:300])
        res = info.finish(sess)

    passed = sum(1 for r in results if r["ok"])
    return {
        "ok": res.pop("clean") and not way_back and passed == len(frames),
        **res,
        "faults": way_back,
        "total": len(frames),
        "passed": passed,
        "failed": len(frames) - passed,
        "elapsed_s": round(time.monotonic() - t0, 2),
        "cases": results,
        "shots": shots,
    }


def game_end_faults(log_chunk: str, expected_code: int) -> list[str]:
    """The engine must have told the end of the game, with this reason and no other, and must not have halted."""
    faults: list[str] = []
    reasons = [int(n) for n in re.findall(r"Realm: the game ends, reason (\d+),", log_chunk)]
    if not reasons or set(reasons) != {expected_code}:
        faults.append(f"the game's end: expected reason {expected_code}, logged {reasons or 'none'}")
    faults += [f"the engine halted: {line}" for line in log_chunk.splitlines() if sanitizer_mod.CRASH_OR_ASSERT_RE.search(line)]
    return faults


def _positive(text: str) -> int:
    value = int(text)
    if value < 1:
        raise argparse.ArgumentTypeError("must be 1 or more")
    return value


def select_cases(phase: str, wanted: list[str] | None) -> list[phases_mod.CutCase]:
    """The cut cases to run; a phase or case that is not there, or nothing at all, is an error."""
    cases = phases_mod.all_cut_cases()
    if phase != "all":
        cases = [c for c in cases if c.phase == phase]
        if not cases:
            raise ValueError(f"no such phase: {phase}")
    if wanted is not None:
        unknown = set(wanted) - {c.id for c in cases}
        if unknown or not wanted:
            raise ValueError(f"no such case: {', '.join(sorted(unknown)) or 'none was named'}")
        cases = [c for c in cases if c.id in wanted]
    return cases


def _parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(description="Realm hooks headless test runner.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    def command(name: str, text: str, *, binary: str = "--ctl-bin", log: bool = True) -> argparse.ArgumentParser:
        p = sub.add_parser(name, help=text)
        p.add_argument(binary, dest="bin", type=pathlib.Path, required=True)
        p.add_argument("--out", type=pathlib.Path, required=True)
        p.add_argument("--gate", action="store_true", help="refuse a dirty source tree and binaries older than it")
        p.add_argument("--engine-sha", "--git-sha", default="")
        p.add_argument("--strict", action="store_true")
        p.add_argument("--repo", type=pathlib.Path, default=DEFAULT_REPO_DIR)
        if log:
            p.add_argument("--mpq", type=pathlib.Path, required=True)
            p.add_argument("--offline-ubsan", type=pathlib.Path, default=None, help="only with a checker build: its offline record")
            p.add_argument("--built-commit", default="HEAD")
            p.add_argument("--baseline-commit", default=sanitizer_mod.DEFAULT_BASELINE_COMMIT)
        return p

    p_sp = command("singleplayer", "Run flag-off single-player start/walk/leave check", binary="--bin")
    p_sp.add_argument("--label", default="vanilla")

    p_base = command("baseline", "Capture or compare (e) flag-off baseline", binary="--bin", log=False)
    p_base.add_argument("--build-dir", type=pathlib.Path, required=True)
    p_base.add_argument("--mpq-d2", type=pathlib.Path, required=True)
    p_base.add_argument("--mpq-median", type=pathlib.Path, required=True)
    p_base.add_argument("--wifi-tests", type=pathlib.Path, required=True)
    p_base.add_argument("--compare", type=pathlib.Path, default=None)

    p_st = command("strace", "Run (d) strace zero-socket check over a full realm round", binary="--bin")
    p_st.add_argument("--seconds", type=_positive, default=5)

    p_cuts = command("cuts", "Run (b) cut/hang/reason phase scripts across all 11 phases")
    p_cuts.add_argument("--phase", default="all", help="Filter by phase or 'all'")
    p_cuts.add_argument("--cases", nargs="*", default=None, help="Only these cut cases")

    sub.add_parser("matrix", help="Print phase matrix counts")

    p_off = command("offline-asan-baseline", "Play 60s offline single-player on checker build to record offline UBSAN sites", binary="--bin")
    p_off.add_argument("--seconds", type=_positive, default=60)

    p_play = command("play-loop", "Run (a) N rounds of sign-in/charlist/create+join/play/leave in one process")
    p_play.add_argument("--mod-dir", type=pathlib.Path, default=None)
    p_play.add_argument("--cycles", type=_positive, default=10)
    p_play.add_argument("--seconds", type=_positive, default=60)
    p_play.add_argument("--strace", action="store_true")

    command("broken-frames", "Run (c) broken frames via xp_stub_receive while playing")

    p_walks = command("walks", "Run all 34 walk cases (31 from walk.py + 3 new)")
    p_walks.add_argument("-j", "--workers", type=_positive, default=2)
    p_walks.add_argument("--slow", type=float, default=1.0)
    p_walks.add_argument("cases", nargs="*")
    return ap


def _baseline(ns: argparse.Namespace) -> dict:
    data_env = {
        "RD_TEST_DATA_DIR": str(ns.mpq_d2),
        "D2_MPQ_DIR": str(ns.mpq_d2),
        "XPLAY_MEDIAN_MPQ_DIR": str(ns.mpq_median),
    }
    ct = baseline_mod.run_ctest_suite(ns.build_dir, ns.out / "ctest_home", label="unit")
    ct_data = baseline_mod.run_ctest_suite(ns.build_dir, ns.out / "ctest_data_home", label="data", extra_env=data_env)
    py = baseline_mod.run_wifi_python_suite(ns.wifi_tests, ns.out / "wifi_py_home")
    vanilla = run_single_player_check(ns.bin, ns.mpq_d2, ns.out / "sp_d2", label="vanilla")
    median = run_single_player_check(ns.bin, ns.mpq_d2, ns.out / "sp_median", label="median", mod_dir=ns.mpq_median)
    res = {
        "ok": all(part["ok"] for part in (ct, ct_data, py, vanilla, median)),
        "gate": ns.gate,
        "engine_sha": ns.engine_sha,
        "ctest": ct,
        "ctest_data": ct_data,
        "wifi_python": py,
        "single_player": {"vanilla": vanilla, "median": median},
    }
    if ns.compare:
        res["comparison"] = baseline_mod.compare_baselines(json.loads(ns.compare.read_text(encoding="utf-8")), res)
        res["ok"] = res["ok"] and res["comparison"]["ok"]
    return res


def _run(ns: argparse.Namespace, info: RunInfo, cases: list[phases_mod.CutCase]) -> dict:
    if ns.cmd == "singleplayer":
        return run_single_player_check(ns.bin, ns.mpq, ns.out, label=ns.label)
    if ns.cmd == "baseline":
        return _baseline(ns)
    if ns.cmd == "strace":
        return run_strace_realm_check(ns.bin, ns.mpq, ns.out, info, seconds=ns.seconds)
    if ns.cmd == "cuts":
        import cuts

        return cuts.run_cuts(ns.bin, ns.mpq, ns.out, cases, info)
    if ns.cmd == "offline-asan-baseline":
        return run_offline_asan_baseline(ns.bin, ns.mpq, ns.out, info, seconds=ns.seconds)
    if ns.cmd == "play-loop":
        return run_play_loop(
            ns.bin,
            ns.mpq,
            ns.out,
            info,
            cycles=ns.cycles,
            seconds=ns.seconds,
            mod_dir=ns.mod_dir,
            strace_path=(ns.out / "play_loop.strace") if ns.strace else None,
        )
    if ns.cmd == "broken-frames":
        return run_broken_frames(ns.bin, ns.mpq, ns.out, info)
    import walks

    return walks.run_walks(
        binary=ns.bin,
        mpq_dir=ns.mpq,
        out_dir=ns.out,
        names=ns.cases or None,
        workers=ns.workers,
        strict=ns.strict,
        slow=ns.slow,
        gate=ns.gate,
        engine_sha=ns.engine_sha,
    )


def main(argv: list[str] | None = None) -> int:
    """0: good, 1: a check failed, 2: the call itself is wrong and nothing ran."""
    _install_signal_cleanup()
    ap = _parser()
    ns = ap.parse_args(argv)
    if ns.cmd == "matrix":
        print(json.dumps(phases_mod.phase_summary(), indent=2))
        return 0

    cases: list[phases_mod.CutCase] = []
    if ns.cmd == "cuts":
        try:
            cases = select_cases(ns.phase, ns.cases)
        except ValueError as exc:
            ap.error(str(exc))
    if ns.cmd == "walks":
        import walks

        if unknown := set(ns.cases) - set(walks.CASES):
            ap.error(f"no such case: {', '.join(sorted(unknown))}")
    if ns.cmd in ("strace", "walks") and ns.strict:
        ap.error(f"{ns.cmd} signs in under its first script, and a strict stub refuses a development build there")
    offline = getattr(ns, "offline_ubsan", None)
    if (offline or ns.cmd == "offline-asan-baseline") and not is_asan_binary(ns.bin):
        ap.error(f"{ns.bin} is no checker build")
    if ns.gate:
        binaries = [ns.bin.resolve()] + (baseline_mod.test_programs(ns.build_dir) if ns.cmd == "baseline" else [])
        if faults := gate_faults(ns.repo, binaries, ns.engine_sha):
            ap.error("no gate: " + "; ".join(faults))

    info = RunInfo(gate=ns.gate, engine_sha=ns.engine_sha, strict=ns.strict, repo_dir=ns.repo)
    if ns.cmd != "baseline":
        info = replace(info, offline_ubsan_path=offline, built_commit=ns.built_commit, baseline_commit=ns.baseline_commit)
    ns.out.mkdir(parents=True, exist_ok=True)
    res = _run(ns, info, cases)
    (ns.out / "result.json").write_text(json.dumps(res, indent=2), encoding="utf-8")
    print(json.dumps(res, indent=2))
    return 0 if res["ok"] else 1


if __name__ == "__main__":
    sys.modules["runner"] = sys.modules["__main__"]
    raise SystemExit(main())
