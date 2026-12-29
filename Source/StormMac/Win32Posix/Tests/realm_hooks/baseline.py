#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Flag-off baseline runner and comparator for realm hooks (requirement e)."""

from __future__ import annotations

import argparse
import json
import os
import pathlib
import re
import subprocess
import sys
import time

REQUIRED_CTEST_PATTERNS = (
    ("d2_wifi_*", re.compile(r"^d2_wifi_")),
    ("d2_server_messages_test", re.compile(r"^d2_server_messages_test$")),
)

_CTEST_LIST_RE = re.compile(r"^\s*Test\s+#\d+:\s+(\S+)\s*$")
_CTEST_LINE_RE = re.compile(
    r"^\s*\d+/\d+\s+Test\s+#\d+:\s+(\S+)\s+\.+\s*(Passed|\*\*\*Failed|\*\*\*Skipped|\*\*\*Not Run|\*\*\*Timeout|\*\*\*Exception:[^0-9]+|Subprocess aborted)\s+([0-9.]+)\s+sec"
)
_UNITTEST_RAN_RE = re.compile(r"^Ran\s+(\d+)\s+tests?\s+in\s+([0-9.]+)s", re.M)


_UNITTEST_SKIPPED_RE = re.compile(r"^OK \((?:.*, )?skipped=(\d+)", re.M)
NO_BUS = "disabled:"


def isolated_env(root: pathlib.Path, *, home: pathlib.Path | None = None) -> dict[str, str]:
    """This process's environment with every folder of the user inside root, and no message bus to reach."""
    folders = {f"XDG_{k}_HOME": root / k.lower() for k in ("DATA", "CONFIG", "CACHE", "STATE")}
    folders["XDG_RUNTIME_DIR"] = root / "runtime"
    for path in folders.values():
        path.mkdir(parents=True, exist_ok=True)
    folders["XDG_RUNTIME_DIR"].chmod(0o700)
    env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "D2_MOD", "D2_MOD_DIR")}
    env.update({k: str(v) for k, v in folders.items()})
    env.update(
        HOME=str(home or root),
        D2_REGISTRY=str(root / "Registry.ini"),
        DBUS_SESSION_BUS_ADDRESS=NO_BUS,
        DBUS_SYSTEM_BUS_ADDRESS=NO_BUS,
    )
    return env


def list_ctest_names(build_dir: pathlib.Path, label: str = "unit") -> list[str]:
    proc = subprocess.run(
        ["ctest", "--test-dir", str(build_dir), "-L", label, "-N"],
        capture_output=True,
        text=True,
        check=True,
    )
    names: list[str] = []
    for line in proc.stdout.splitlines():
        m = _CTEST_LIST_RE.match(line)
        if m:
            names.append(m.group(1))
    return names


def test_programs(build_dir: pathlib.Path) -> list[pathlib.Path]:
    """The programs of this build that its ctests start."""
    proc = subprocess.run(["ctest", "--test-dir", str(build_dir), "--show-only=json-v1"], capture_output=True, text=True, check=True)
    root = build_dir.resolve()
    words = {pathlib.Path(w) for t in json.loads(proc.stdout)["tests"] for w in t.get("command", [])}
    return sorted(w for w in words if w.is_absolute() and w.parent == root and w.is_file() and os.access(w, os.X_OK))


def verify_required_ctests_present(names: list[str]) -> list[str]:
    missing: list[str] = []
    for label, rx in REQUIRED_CTEST_PATTERNS:
        if not any(rx.search(n) for n in names):
            missing.append(label)
    return missing


def parse_ctest_output(text: str) -> dict[str, dict]:
    results: dict[str, dict] = {}
    for line in text.splitlines():
        m = _CTEST_LINE_RE.match(line)
        if m:
            name, raw_status, sec = m.group(1), m.group(2).strip(), float(m.group(3))
            status = "passed" if raw_status == "Passed" else ("skipped" if "Skipped" in raw_status else "failed")
            results[name] = {"status": status, "raw": raw_status, "seconds": sec}
    return results


def run_ctest_suite(
    build_dir: pathlib.Path,
    xdg_home: pathlib.Path,
    label: str = "unit",
    jobs: int = 6,
    extra_env: dict[str, str] | None = None,
) -> dict:
    env = isolated_env(xdg_home.resolve())
    listed = list_ctest_names(build_dir, label=label)
    missing_req = verify_required_ctests_present(listed) if label == "unit" else (
        [] if any(n.startswith("d2_wifi_") for n in listed) else ["d2_wifi_*"]
    )
    if extra_env:
        env.update(extra_env)
    t0 = time.monotonic()
    proc = subprocess.run(
        ["ctest", "--test-dir", str(build_dir), "-L", label, f"-j{jobs}", "--timeout", "600", "--output-on-failure"],
        capture_output=True,
        text=True,
        env=env,
    )
    elapsed = round(time.monotonic() - t0, 2)
    results = parse_ctest_output(proc.stdout + "\n" + proc.stderr)
    passed = sum(1 for v in results.values() if v["status"] == "passed")
    failed = sum(1 for v in results.values() if v["status"] == "failed")
    skipped = sum(1 for v in results.values() if v["status"] == "skipped")
    return {
        "ok": proc.returncode == 0 and not missing_req and failed == 0 and passed > 0 and len(results) == len(listed),
        "exit_code": proc.returncode,
        "elapsed_s": elapsed,
        "listed_count": len(listed),
        "missing_required": missing_req,
        "passed": passed,
        "failed": failed,
        "skipped": skipped,
        "tests": results,
    }


def parse_unittest_counts(text: str) -> tuple[int, int]:
    """(ran, skipped) of a unittest run; unittest counts the skipped ones as run."""
    ran, skipped = _UNITTEST_RAN_RE.search(text), _UNITTEST_SKIPPED_RE.search(text)
    return int(ran.group(1)) if ran else 0, int(skipped.group(1)) if skipped else 0


def run_wifi_python_suite(wifi_dir: pathlib.Path, scratch_dir: pathlib.Path) -> dict:
    t0 = time.monotonic()
    proc = subprocess.run(
        [sys.executable, "-m", "unittest", "discover", "-s", str(wifi_dir), "-p", "test_*.py", "-v"],
        capture_output=True,
        text=True,
        env=isolated_env(scratch_dir.resolve()),
    )
    elapsed = round(time.monotonic() - t0, 2)
    combined = proc.stdout + "\n" + proc.stderr
    ran, skipped = parse_unittest_counts(combined)
    return {
        "ok": proc.returncode == 0 and ran > skipped,
        "exit_code": proc.returncode,
        "ran": ran,
        "skipped": skipped,
        "elapsed_s": elapsed,
        "tail": combined[-1200:],
    }


def _count(tests: dict[str, dict], status: str) -> int:
    return sum(1 for t in tests.values() if t["status"] == status)


def _compare_ctests(suite: str, ref: dict, cur: dict) -> list[str]:
    ref_tests, cur_tests = ref.get("tests") or {}, cur.get("tests") or {}
    faults: list[str] = []
    if not _count(ref_tests, "passed"):
        faults.append(f"{suite}: the reference has no test that passed")
    if not _count(cur_tests, "passed"):
        faults.append(f"{suite}: no test passed")
    if cur.get("missing_required"):
        faults.append(f"{suite}: missing required ctests: {cur['missing_required']}")
    for name, ref_entry in sorted(ref_tests.items()):
        if name not in cur_tests:
            faults.append(f"{suite}: ctest missing: {name}")
        elif cur_tests[name]["status"] not in ("passed", ref_entry["status"]):
            faults.append(f"{suite}: ctest status changed for {name}: {ref_entry['status']} -> {cur_tests[name]['status']}")
    for name, cur_entry in sorted(cur_tests.items()):
        if name not in ref_tests and cur_entry["status"] != "passed":
            faults.append(f"{suite}: new ctest did not pass: {name} ({cur_entry['status']})")
    return faults


def compare_baselines(reference: dict, current: dict) -> dict:
    """Compares flag-off results with the reference's; a part that the reference or the run lacks is a fault."""
    faults: list[str] = []
    for suite in ("ctest", "ctest_data"):
        faults += _compare_ctests(suite, reference.get(suite) or {}, current.get(suite) or {})

    ref_py, cur_py = reference.get("wifi_python") or {}, current.get("wifi_python") or {}
    if not ref_py.get("ok") or not ref_py.get("ran"):
        faults.append("wifi_python: the reference has no good run")
    if not cur_py.get("ok") or not cur_py.get("ran"):
        faults.append(f"wifi_python regressed: ok={cur_py.get('ok')} ran={cur_py.get('ran')}")
    if cur_py.get("ran", 0) < ref_py.get("ran", 0):
        faults.append(f"wifi_python ran fewer tests: {cur_py.get('ran')} < {ref_py.get('ran')}")
    if cur_py.get("skipped", 0) > ref_py.get("skipped", 0):
        faults.append(f"wifi_python skipped more tests: {cur_py.get('skipped')} > {ref_py.get('skipped', 0)}")

    for game in ("vanilla", "median"):
        for whose, record in (("the reference", reference), ("this run", current)):
            if not ((record.get("single_player") or {}).get(game) or {}).get("ok"):
                faults.append(f"single_player {game}: no good game in {whose}")

    return {
        "ok": len(faults) == 0,
        "faults": faults,
        "counts": {
            suite: {"reference": len((reference.get(suite) or {}).get("tests") or {}), "current": len((current.get(suite) or {}).get("tests") or {})}
            for suite in ("ctest", "ctest_data")
        },
        "ref_wifi_py_count": ref_py.get("ran", 0),
        "cur_wifi_py_count": cur_py.get("ran", 0),
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Compare two baseline JSON files.")
    ap.add_argument("--compare", nargs=2, metavar=("REF_JSON", "CUR_JSON"), required=True)
    ns = ap.parse_args(argv)
    ref = json.loads(pathlib.Path(ns.compare[0]).read_text(encoding="utf-8"))
    cur = json.loads(pathlib.Path(ns.compare[1]).read_text(encoding="utf-8"))
    res = compare_baselines(ref, cur)
    print(json.dumps(res, indent=2))
    return 0 if res["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
