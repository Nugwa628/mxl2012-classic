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
    xdg_home = xdg_home.resolve()
    data_dir = xdg_home / "data"
    config_dir = xdg_home / "config"
    data_dir.mkdir(parents=True, exist_ok=True)
    config_dir.mkdir(parents=True, exist_ok=True)
    listed = list_ctest_names(build_dir, label=label)
    missing_req = verify_required_ctests_present(listed) if label == "unit" else (
        [] if any(n.startswith("d2_wifi_") for n in listed) else ["d2_wifi_*"]
    )
    env = dict(os.environ)
    env["HOME"] = str(xdg_home)
    env["XDG_DATA_HOME"] = str(data_dir)
    env["XDG_CONFIG_HOME"] = str(config_dir)
    env["D2_REGISTRY"] = str(xdg_home / "Registry.ini")
    env.pop("D2_MOD", None)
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
        "ok": proc.returncode == 0 and not missing_req and failed == 0 and len(results) == len(listed),
        "exit_code": proc.returncode,
        "elapsed_s": elapsed,
        "listed_count": len(listed),
        "missing_required": missing_req,
        "passed": passed,
        "failed": failed,
        "skipped": skipped,
        "tests": results,
    }


def run_wifi_python_suite(wifi_dir: pathlib.Path, scratch_dir: pathlib.Path | None = None) -> dict:
    t0 = time.monotonic()
    env = dict(os.environ)
    if scratch_dir is not None:
        scratch_dir = scratch_dir.resolve()
        data_dir = scratch_dir / "data"
        config_dir = scratch_dir / "config"
        data_dir.mkdir(parents=True, exist_ok=True)
        config_dir.mkdir(parents=True, exist_ok=True)
        env["HOME"] = str(scratch_dir)
        env["XDG_DATA_HOME"] = str(data_dir)
        env["XDG_CONFIG_HOME"] = str(config_dir)
        env["D2_REGISTRY"] = str(scratch_dir / "Registry.ini")
        env.pop("D2_MOD", None)
    proc = subprocess.run(
        [sys.executable, "-m", "unittest", "discover", "-s", str(wifi_dir), "-p", "test_*.py", "-v"],
        capture_output=True,
        text=True,
        env=env,
    )
    elapsed = round(time.monotonic() - t0, 2)
    combined = proc.stdout + "\n" + proc.stderr
    m = _UNITTEST_RAN_RE.search(combined)
    ran = int(m.group(1)) if m else 0
    return {
        "ok": proc.returncode == 0 and ran > 0,
        "exit_code": proc.returncode,
        "ran": ran,
        "elapsed_s": elapsed,
        "tail": combined[-1200:],
    }


def compare_baselines(reference: dict, current: dict, *, allow_extra_tests: bool = True) -> dict:
    """Compares current flag-off results against the a33ad3943 reference baseline."""
    faults: list[str] = []

    ref_ct = reference.get("ctest", {})
    cur_ct = current.get("ctest", {})
    ref_tests = ref_ct.get("tests", {})
    cur_tests = cur_ct.get("tests", {})

    if cur_ct.get("missing_required"):
        faults.append(f"missing required ctests: {cur_ct['missing_required']}")

    for name, ref_entry in sorted(ref_tests.items()):
        if name not in cur_tests:
            faults.append(f"ctest missing: {name}")
            continue
        cur_entry = cur_tests[name]
        if ref_entry["status"] != cur_entry["status"]:
            faults.append(f"ctest status changed for {name}: {ref_entry['status']} -> {cur_entry['status']}")

    if not allow_extra_tests:
        for name in sorted(cur_tests):
            if name not in ref_tests:
                faults.append(f"unexpected extra ctest: {name}")
    else:
        for name, cur_entry in sorted(cur_tests.items()):
            if name not in ref_tests and cur_entry["status"] != "passed":
                faults.append(f"new ctest did not pass: {name} ({cur_entry['status']})")

    ref_py = reference.get("wifi_python", {})
    cur_py = current.get("wifi_python", {})
    if ref_py.get("ok") and not cur_py.get("ok"):
        faults.append(f"wifi_python regressed: ok={cur_py.get('ok')} ran={cur_py.get('ran')}")
    if cur_py.get("ran", 0) < ref_py.get("ran", 0):
        faults.append(f"wifi_python ran fewer tests: {cur_py.get('ran')} < {ref_py.get('ran')}")

    ref_sp = reference.get("single_player", {})
    cur_sp = current.get("single_player", {})
    for game, ref_g in sorted(ref_sp.items()):
        cur_g = cur_sp.get(game)
        if not cur_g:
            faults.append(f"single_player missing game: {game}")
        elif ref_g.get("ok") and not cur_g.get("ok"):
            faults.append(f"single_player regressed for {game}: {cur_g.get('error')}")

    return {
        "ok": len(faults) == 0,
        "faults": faults,
        "ref_ctest_count": len(ref_tests),
        "cur_ctest_count": len(cur_tests),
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
