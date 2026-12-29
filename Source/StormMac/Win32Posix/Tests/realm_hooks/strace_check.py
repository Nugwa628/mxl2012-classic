#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Strace-based zero-network-socket checker for realm hooks runs."""

from __future__ import annotations

import argparse
import json
import os
import pathlib
import re
import shutil
import signal
import subprocess
import sys
import tempfile

TRACED_SYSCALLS = "socket,connect,sendto,sendmsg,sendmmsg,bind,socketpair"

# Local system UNIX sockets permitted when running headless or with local desktop/audio IPC.
ALLOWED_UNIX_PATTERNS: list[tuple[str, re.Pattern[str]]] = [
    ("display:x11", re.compile(r"^@?/tmp/\.X11-unix/X\d+$")),
    ("display:wayland", re.compile(r"^/run/user/\d+/wayland-\d+$")),
    ("sound:pulse", re.compile(r"^/run/user/\d+/pulse/native$")),
    ("sound:pipewire", re.compile(r"^/run/user/\d+/pipewire-\d+$")),
    ("system:dbus", re.compile(r"^(/run/dbus/system_bus_socket|/run/user/\d+/bus|@/tmp/dbus-[A-Za-z0-9_.-]+)$")),
]

# UNIX sockets that perform DNS/name resolution or discovery are explicitly forbidden.
FORBIDDEN_UNIX_PATTERNS: list[tuple[str, re.Pattern[str]]] = [
    ("dns:nscd", re.compile(r"^/(var/)?run/nscd/socket$")),
    ("dns:systemd-resolved", re.compile(r"^/run/systemd/resolve/")),
    ("dns:avahi", re.compile(r"^/(var/)?run/avahi-daemon/")),
]

_LINE_RE = re.compile(r"^(?:\[pid\s+(\d+)\]|(\d+))\s+(.*)$")
_UNFINISHED_RE = re.compile(r"^([a-z0-9_]+)\((.*)\s+<unfinished \.\.\.>$")
_RESUMED_RE = re.compile(r"^<\.\.\.\s+([a-z0-9_]+)\s+resumed>(.*)$")
_CALL_RE = re.compile(r"^([a-z0-9_]+)\((.*)\)\s*=\s*(-?\d+|\?)(.*)$")
_UNIX_PATH_RE = re.compile(r'sun_path="([^"]*)"')
_FAMILY_RE = re.compile(r"sa_family=(AF_[A-Z0-9_]+)")


def classify_unix_path(path: str) -> tuple[bool, str]:
    for name, rx in FORBIDDEN_UNIX_PATTERNS:
        if rx.search(path):
            return False, f"forbidden:{name}:{path}"
    for name, rx in ALLOWED_UNIX_PATTERNS:
        if rx.search(path):
            return True, f"allowed:{name}:{path}"
    return False, f"forbidden:unknown_unix:{path}"


def reconstruct_lines(raw_text: str) -> list[tuple[int, str]]:
    """Joins strace <unfinished ...> and <... syscall resumed> pairs per PID."""
    pending: dict[tuple[int, str], str] = {}
    events: list[tuple[int, str]] = []
    for raw in raw_text.splitlines():
        line = raw.strip()
        if not line:
            continue
        m = _LINE_RE.match(line)
        if m:
            pid = int(m.group(1) or m.group(2))
            body = m.group(3).strip()
        else:
            pid = 0
            body = line
        if body.startswith("+++") or body.startswith("---"):
            continue
        u = _UNFINISHED_RE.match(body)
        if u:
            pending[(pid, u.group(1))] = f"{u.group(1)}({u.group(2)}"
            continue
        r = _RESUMED_RE.match(body)
        if r:
            key = (pid, r.group(1))
            prefix = pending.pop(key, f"{r.group(1)}(")
            events.append((pid, prefix + r.group(2)))
            continue
        events.append((pid, body))
    for (pid, _), partial in pending.items():
        events.append((pid, partial + ") = ?"))
    return events


def analyze_strace_text(raw_text: str) -> dict:
    """Analyzes strace output; forbids every network socket/connect/bind/send and unknown UNIX path."""
    events = reconstruct_lines(raw_text)
    fd_domain: dict[tuple[int, int], str] = {}
    allowed: list[dict] = []
    forbidden: list[dict] = []
    total_calls = 0

    for pid, body in events:
        m = _CALL_RE.match(body)
        if not m:
            continue
        syscall, args, ret_str = m.group(1), m.group(2), m.group(3)
        if syscall not in ("socket", "socketpair", "connect", "bind", "sendto", "sendmsg", "sendmmsg"):
            continue
        total_calls += 1
        ret_val = int(ret_str) if ret_str != "?" else -1
        rec = {"pid": pid, "syscall": syscall, "args": args, "ret": ret_str, "raw": body}

        if syscall == "socketpair":
            dom = args.split(",", 1)[0].strip()
            if dom in ("AF_UNIX", "AF_LOCAL"):
                rec["category"] = "allowed:local:socketpair"
                allowed.append(rec)
            else:
                rec["reason"] = f"non_local_socketpair:{dom}"
                forbidden.append(rec)
            continue

        if syscall == "socket":
            parts = [p.strip() for p in args.split(",")]
            dom = parts[0] if parts else ""
            proto = parts[2] if len(parts) >= 3 else ""
            if ret_val >= 0:
                fd_domain[(pid, ret_val)] = f"{dom}:{proto}" if dom == "AF_NETLINK" else dom
            if dom in ("AF_UNIX", "AF_LOCAL"):
                rec["category"] = "allowed:local:af_unix_create"
                allowed.append(rec)
            elif dom == "AF_NETLINK" and proto == "NETLINK_KOBJECT_UEVENT":
                rec["category"] = "allowed:local:udev_uevent"
                allowed.append(rec)
            else:
                rec["reason"] = f"forbidden_socket_domain:{dom}:{proto}" if proto else f"forbidden_socket_domain:{dom}"
                forbidden.append(rec)
            continue

        fd_m = re.match(r"(\d+)\s*,", args)
        fd = int(fd_m.group(1)) if fd_m else -1
        known_dom = fd_domain.get((pid, fd))
        fam_m = _FAMILY_RE.search(args)
        fam = fam_m.group(1) if fam_m else None

        if syscall in ("connect", "bind"):
            if fam in ("AF_UNIX", "AF_LOCAL"):
                pm = _UNIX_PATH_RE.search(args)
                if not pm:
                    rec["category"] = "allowed:local:af_unix_unnamed"
                    allowed.append(rec)
                else:
                    path = pm.group(1)
                    # glibc getpwuid probes /var/run/nscd/socket at startup and gets ENOENT when absent.
                    if syscall == "connect" and re.search(r"^/(var/)?run/nscd/socket$", path) and ret_val == -1 and "ENOENT" in m.group(4):
                        rec["category"] = "allowed:local:nscd_enoent"
                        allowed.append(rec)
                    else:
                        ok_u, cat = classify_unix_path(path)
                        if ok_u:
                            rec["category"] = cat
                            allowed.append(rec)
                        else:
                            rec["reason"] = cat
                            forbidden.append(rec)
            elif syscall == "bind" and fam == "AF_NETLINK" and known_dom == "AF_NETLINK:NETLINK_KOBJECT_UEVENT":
                rec["category"] = "allowed:local:udev_uevent"
                allowed.append(rec)
            elif fam is not None:
                rec["reason"] = f"forbidden_{syscall}_family:{fam}"
                forbidden.append(rec)
            elif known_dom in ("AF_UNIX", "AF_LOCAL"):
                rec["category"] = "allowed:local:af_unix_fd"
                allowed.append(rec)
            else:
                rec["reason"] = f"forbidden_{syscall}_unknown_domain:{known_dom or 'unknown'}"
                forbidden.append(rec)
            continue

        # sendto / sendmsg / sendmmsg
        if fam in ("AF_INET", "AF_INET6", "AF_PACKET", "AF_NETLINK"):
            rec["reason"] = f"forbidden_{syscall}_family:{fam}"
            forbidden.append(rec)
        elif known_dom in ("AF_UNIX", "AF_LOCAL"):
            pm = _UNIX_PATH_RE.search(args)
            if pm:
                ok_u, cat = classify_unix_path(pm.group(1))
                if ok_u:
                    rec["category"] = cat
                    allowed.append(rec)
                else:
                    rec["reason"] = cat
                    forbidden.append(rec)
            else:
                rec["category"] = "allowed:local:af_unix_send"
                allowed.append(rec)
        else:
            rec["reason"] = f"forbidden_{syscall}_domain:{known_dom or fam or 'unknown'}"
            forbidden.append(rec)

    by_category: dict[str, int] = {}
    for item in allowed:
        cat = item.get("category", "allowed")
        by_category[cat] = by_category.get(cat, 0) + 1

    return {
        "ok": len(forbidden) == 0,
        "total_calls": total_calls,
        "allowed_count": len(allowed),
        "forbidden_count": len(forbidden),
        "allowed_by_category": by_category,
        "forbidden": forbidden,
    }


def run_with_strace(
    cmd: list[str],
    trace_file: pathlib.Path,
    *,
    env: dict[str, str] | None = None,
    cwd: pathlib.Path | None = None,
    timeout: float = 120.0,
) -> tuple[int, dict]:
    """Runs cmd under strace -f and analyzes all socket/connect/send calls."""
    if not shutil.which("strace"):
        raise RuntimeError("strace not found on PATH")
    trace_file.parent.mkdir(parents=True, exist_ok=True)
    trace_file.unlink(missing_ok=True)
    full_cmd = [
        "strace", "-f", "-qq",
        "-e", f"trace={TRACED_SYSCALLS}",
        "-s", "256",
        "-o", str(trace_file),
        "--", *cmd,
    ]
    proc = subprocess.Popen(
        full_cmd,
        env=env,
        cwd=str(cwd) if cwd else None,
        start_new_session=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    try:
        proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        proc.wait()
        raise
    raw = trace_file.read_text(encoding="utf-8", errors="replace") if trace_file.is_file() else ""
    report = analyze_strace_text(raw)
    report["exit_code"] = proc.returncode
    report["trace_file"] = str(trace_file)
    return proc.returncode, report


def self_test_detects_socket() -> dict:
    """Proves strace_check catches an actual AF_INET socket + sendto in a traced child process."""
    with tempfile.TemporaryDirectory(prefix="d2_strace_selftest_") as tmp:
        tmp_path = pathlib.Path(tmp)
        clean_rc, clean_rep = run_with_strace(
            [sys.executable, "-c", "print('clean')"],
            tmp_path / "clean.strace",
            timeout=15.0,
        )
        dirty_code = (
            "import socket; "
            "s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); "
            "s.sendto(b'probe', ('127.0.0.1', 24999)); "
            "s.close()"
        )
        dirty_rc, dirty_rep = run_with_strace(
            [sys.executable, "-c", dirty_code],
            tmp_path / "dirty.strace",
            timeout=15.0,
        )
        ok = (
            clean_rc == 0
            and clean_rep["ok"]
            and dirty_rc == 0
            and not dirty_rep["ok"]
            and dirty_rep["forbidden_count"] >= 2
        )
        return {
            "ok": ok,
            "clean": clean_rep,
            "dirty": dirty_rep,
        }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Analyze or run strace zero-socket checks.")
    ap.add_argument("--parse", type=pathlib.Path, help="Analyze an existing strace output file")
    ap.add_argument("--self-test", action="store_true", help="Prove the checker catches a real socket")
    ap.add_argument("--out", type=pathlib.Path, help="Trace output path when running a command")
    ap.add_argument("--timeout", type=float, default=120.0)
    ap.add_argument("cmd", nargs=argparse.REMAINDER, help="Command after -- to trace")
    ns = ap.parse_args(argv)

    if ns.self_test:
        res = self_test_detects_socket()
        print(json.dumps(res, indent=2))
        return 0 if res["ok"] else 1

    if ns.parse:
        rep = analyze_strace_text(ns.parse.read_text(encoding="utf-8", errors="replace"))
        print(json.dumps(rep, indent=2))
        return 0 if rep["ok"] else 1

    cmd = list(ns.cmd)
    if cmd and cmd[0] == "--":
        cmd = cmd[1:]
    if not cmd:
        ap.error("provide --parse FILE, --self-test, or -- CMD...")
    trace_path = ns.out or pathlib.Path(tempfile.mktemp(prefix="d2_strace_", suffix=".log"))
    rc, rep = run_with_strace(cmd, trace_path, timeout=ns.timeout)
    print(json.dumps(rep, indent=2))
    return 0 if (rc == 0 and rep["ok"]) else 1


if __name__ == "__main__":
    raise SystemExit(main())
