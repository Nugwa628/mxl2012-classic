#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Offline unit and fault-injection tests for the realm_hooks suite (proving every check can fail)."""

from __future__ import annotations

import contextlib
import io
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

from PIL import Image, ImageDraw

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import baseline
import cuts
import phases
import runner
import sanitizer
import screens
import strace_check
import walks


OLD_LINE = lambda _file, _line: (True, "a" * 40)
NEW_LINE = lambda _file, _line: (False, "b" * 40)


def trace(*lines: str) -> str:
    """A whole trace: the given calls of process 1001 and its end."""
    return "\n".join([*(f"1001 {x}" for x in lines), "1001 +++ exited with 0 +++"]) + "\n"


class TempDirCase(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory(prefix="d2_realm_hooks_")
        self.addCleanup(tmp.cleanup)
        self.tmp = pathlib.Path(tmp.name)


class StraceCheckTests(TempDirCase):
    def test_allows_only_named_local_unix_sockets(self) -> None:
        sample = "\n".join([
            "1001 socketpair(AF_UNIX, SOCK_STREAM|SOCK_CLOEXEC, 0, [3, 4]) = 0",
            '1001 socket(AF_UNIX, SOCK_STREAM|SOCK_CLOEXEC, 0) = 5',
            '1001 connect(5, {sa_family=AF_UNIX, sun_path="/tmp/.X11-unix/X99"}, 22) = 0',
            '1001 sendmsg(5, {msg_name=NULL, msg_namelen=0}, 0) = 12',
            '1002 socket(AF_UNIX, SOCK_STREAM|SOCK_CLOEXEC, 0) = 6',
            '1002 connect(6, {sa_family=AF_UNIX, sun_path="/run/user/1000/pulse/native"}, 30) = 0',
            '1002 socket(AF_NETLINK, SOCK_RAW|SOCK_CLOEXEC|SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT) = 7',
            '1002 bind(7, {sa_family=AF_NETLINK, nl_pid=0, nl_groups=0x000002}, 12) = 0',
            '1002 socket(AF_UNIX, SOCK_STREAM|SOCK_CLOEXEC|SOCK_NONBLOCK, 0) = 8',
            '1002 connect(8, {sa_family=AF_UNIX, sun_path="/var/run/nscd/socket"}, 110) = -1 ENOENT (No such file or directory)',
            "1002 +++ exited with 0 +++",
            "1001 +++ exited with 0 +++",
        ]) + "\n"
        rep = strace_check.analyze_strace_text(sample)
        self.assertTrue(rep["ok"], rep)
        self.assertEqual(rep["forbidden_count"], 0)
        self.assertEqual(rep["allowed_count"], 10)

    def test_catches_af_inet_socket_connect_and_send(self) -> None:
        sample = "\n".join([
            "2001 socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP) = 7",
            '2001 sendto(7, "x", 1, 0, {sa_family=AF_INET, sin_port=htons(7), sin_addr=inet_addr("198.51.100.10")}, 16) = 1',
        ]) + "\n"
        rep = strace_check.analyze_strace_text(sample)
        self.assertFalse(rep["ok"])
        self.assertEqual(rep["forbidden_count"], 2)

    def test_catches_af_inet6_netlink_route_and_dns_unix_sockets(self) -> None:
        sample = "\n".join([
            "3001 socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP) = 8",
            "3001 socket(AF_NETLINK, SOCK_RAW|SOCK_CLOEXEC, NETLINK_ROUTE) = 9",
            '3001 socket(AF_UNIX, SOCK_STREAM, 0) = 10',
            '3001 connect(10, {sa_family=AF_UNIX, sun_path="/var/run/nscd/socket"}, 23) = 0',
            '3001 socket(AF_UNIX, SOCK_STREAM, 0) = 11',
            '3001 connect(11, {sa_family=AF_UNIX, sun_path="/run/systemd/resolve/io.systemd.Resolve"}, 42) = 0',
        ]) + "\n"
        rep = strace_check.analyze_strace_text(sample)
        self.assertFalse(rep["ok"])
        self.assertEqual(rep["forbidden_count"], 4)

    def test_catches_unfinished_resumed_connect(self) -> None:
        sample = "\n".join([
            "[pid  401] socket(AF_INET, SOCK_STREAM, IPPROTO_TCP) = 11",
            '[pid  401] connect(11, {sa_family=AF_INET, sin_port=htons(6112), <unfinished ...>',
            "[pid  402] socketpair(AF_UNIX, SOCK_STREAM, 0, [12, 13]) = 0",
            '[pid  401] <... connect resumed>sin_addr=inet_addr("127.0.0.1")}, 16) = 0',
        ]) + "\n"
        rep = strace_check.analyze_strace_text(sample)
        self.assertFalse(rep["ok"])
        self.assertEqual(rep["forbidden_count"], 2)

    GOOD = "socketpair(AF_UNIX, SOCK_STREAM, 0, [3, 4]) = 0"

    def test_empty_missing_or_cut_off_trace_is_not_ok(self) -> None:
        self.assertTrue(strace_check.analyze_strace_text(trace(self.GOOD))["ok"])
        self.assertFalse(strace_check.analyze_strace_file(self.tmp / "none.strace")["ok"])
        self.assertFalse(strace_check.analyze_strace_text("")["ok"])
        self.assertFalse(strace_check.analyze_strace_text(trace())["ok"], "no call at all")
        self.assertFalse(strace_check.analyze_strace_text(f"1001 {self.GOOD}\n")["ok"], "no end of the process")
        self.assertFalse(strace_check.analyze_strace_text(trace(self.GOOD) + "1001 socketpa")["ok"], "half a line")
        one_ended = f"1001 {self.GOOD}\n1002 {self.GOOD}\n1001 +++ exited with 0 +++\n"
        self.assertFalse(strace_check.analyze_strace_text(one_ended)["ok"], "the other process still runs")

    def test_lines_that_are_not_understood_are_forbidden(self) -> None:
        for bad in (
            "strace: something went wrong",
            "connect(5, <unfinished ...>",
            "<... connect resumed>) = 0",
            "listen(5, 1) = 0",
        ):
            rep = strace_check.analyze_strace_text(trace(self.GOOD, bad))
            self.assertFalse(rep["ok"], bad)
            self.assertEqual(rep["forbidden_count"], 1, bad)
        self.assertTrue(strace_check.analyze_strace_text(trace(self.GOOD, "--- SIGCHLD {si_signo=SIGCHLD} ---"))["ok"])

    def test_abstract_unix_sockets_are_named_and_judged(self) -> None:
        def connect(path: str) -> dict:
            return strace_check.analyze_strace_text(
                trace("socket(AF_UNIX, SOCK_STREAM, 0) = 5", f"connect(5, {{sa_family=AF_UNIX, sun_path={path}}}, 22) = 0")
            )

        self.assertTrue(connect('@"/tmp/.X11-unix/X0"')["ok"])
        rep = connect('@"/tmp/dbus-abc"')
        self.assertFalse(rep["ok"])
        self.assertIn("@/tmp/dbus-abc", rep["forbidden"][0]["reason"])
        bound = trace("socket(AF_UNIX, SOCK_STREAM, 0) = 5", 'bind(5, {sa_family=AF_UNIX, sun_path=@"abc"}, 6) = 0')
        self.assertFalse(strace_check.analyze_strace_text(bound)["ok"])

    def test_message_buses_are_forbidden(self) -> None:
        for path in ("/run/user/1000/bus", "/run/dbus/system_bus_socket", "/var/run/dbus/system_bus_socket"):
            self.assertFalse(strace_check.classify_unix_path(path)[0], path)

    def test_live_strace_catches_real_socket(self) -> None:
        res = strace_check.self_test_detects_socket()
        self.assertTrue(res["ok"], res)
        self.assertTrue(res["clean"]["ok"])
        self.assertFalse(res["dirty"]["ok"])
        self.assertGreaterEqual(res["dirty"]["forbidden_count"], 2)


class BaselineCompareTests(TempDirCase):
    def _sample(self) -> dict:
        return {
            "ctest": {
                "ok": True,
                "missing_required": [],
                "tests": {
                    "d2_wifi_wire_test": {"status": "passed", "seconds": 0.1},
                    "d2_server_messages_test": {"status": "passed", "seconds": 0.2},
                    "d2_realm_menus_test": {"status": "passed", "seconds": 0.3},
                },
            },
            "ctest_data": {"missing_required": [], "tests": {"d2_wifi_play_test": {"status": "passed", "seconds": 0.1}}},
            "wifi_python": {"ok": True, "ran": 77, "skipped": 1},
            "single_player": {"vanilla": {"ok": True}, "median": {"ok": True}},
        }

    def test_identical_baseline_passes(self) -> None:
        res = baseline.compare_baselines(self._sample(), self._sample())
        self.assertTrue(res["ok"], res)

    def test_missing_wifi_test_fails(self) -> None:
        ref = self._sample()
        cur = self._sample()
        del cur["ctest"]["tests"]["d2_wifi_wire_test"]
        res = baseline.compare_baselines(ref, cur)
        self.assertFalse(res["ok"])
        self.assertTrue(any("d2_wifi_wire_test" in f for f in res["faults"]))

    def test_regressed_status_fails(self) -> None:
        ref = self._sample()
        cur = self._sample()
        cur["ctest"]["tests"]["d2_server_messages_test"]["status"] = "failed"
        res = baseline.compare_baselines(ref, cur)
        self.assertFalse(res["ok"])

    def test_fewer_python_tests_fails(self) -> None:
        ref = self._sample()
        cur = self._sample()
        cur["wifi_python"]["ran"] = 70
        res = baseline.compare_baselines(ref, cur)
        self.assertFalse(res["ok"])

    def assertChangeFails(self, change, *, reference: bool = False) -> None:
        ref, cur = self._sample(), self._sample()
        change(ref if reference else cur)
        self.assertFalse(baseline.compare_baselines(ref, cur)["ok"])

    def test_data_tests_are_compared(self) -> None:
        self.assertChangeFails(lambda s: s["ctest_data"]["tests"].clear())
        self.assertChangeFails(lambda s: s.pop("ctest_data"))
        self.assertChangeFails(lambda s: s["ctest_data"]["tests"]["d2_wifi_play_test"].update(status="failed"))

    def test_reference_without_content_fails(self) -> None:
        for part in self._sample():
            self.assertChangeFails(lambda s: s.pop(part), reference=True)
        self.assertChangeFails(lambda s: s["ctest"]["tests"].clear(), reference=True)
        self.assertChangeFails(lambda s: s["wifi_python"].update(ok=False), reference=True)
        self.assertChangeFails(lambda s: s["wifi_python"].update(ran=0), reference=True)
        self.assertFalse(baseline.compare_baselines({}, self._sample())["ok"])
        self.assertFalse(baseline.compare_baselines({}, {})["ok"])

    def test_the_builds_test_programs_are_named(self) -> None:
        (self.tmp / "folder").mkdir()
        (self.tmp / "data.bin").touch()
        (self.tmp / "program").touch(mode=0o755)
        command = [str(self.tmp.resolve() / n) for n in ("program", "data.bin", "folder", "none")] + ["/bin/sh"]
        answer = subprocess.CompletedProcess([], 0, json.dumps({"tests": [{"command": command}, {}]}), "")
        with mock.patch.object(baseline.subprocess, "run", return_value=answer):
            self.assertEqual([p.name for p in baseline.test_programs(self.tmp)], ["program"])

    def test_only_a_change_for_the_worse_is_a_fault(self) -> None:
        for was, now, good in (("failed", "passed", True), ("skipped", "passed", True), ("skipped", "failed", False), ("passed", "failed", False)):
            ref, cur = self._sample(), self._sample()
            ref["ctest"]["tests"]["d2_realm_menus_test"]["status"] = was
            cur["ctest"]["tests"]["d2_realm_menus_test"]["status"] = now
            self.assertEqual(baseline.compare_baselines(ref, cur)["ok"], good, (was, now))

    def test_new_skips_fail(self) -> None:
        self.assertChangeFails(lambda s: s["ctest"]["tests"]["d2_wifi_wire_test"].update(status="skipped"))
        self.assertChangeFails(lambda s: s["ctest"]["tests"].update(d2_new_test={"status": "skipped", "seconds": 0.0}))
        self.assertChangeFails(lambda s: s["wifi_python"].update(skipped=2))

    def test_a_run_with_all_tests_skipped_fails(self) -> None:
        listed = "  Test #1: d2_wifi_wire_test\n  Test #2: d2_server_messages_test\n"

        def suite(status: str) -> dict:
            ran = "".join(f"  {i}/2 Test #{i}: {n} ...   {status}    0.01 sec\n" for i, n in enumerate(("d2_wifi_wire_test", "d2_server_messages_test"), 1))
            answer = lambda cmd, **_kw: subprocess.CompletedProcess(cmd, 0, listed if "-N" in cmd else ran, "")
            with mock.patch.object(baseline.subprocess, "run", answer):
                return baseline.run_ctest_suite(self.tmp, self.tmp / "home")

        self.assertTrue(suite("Passed")["ok"])
        self.assertFalse(suite("***Skipped")["ok"])
        (self.tmp / "test_none.py").write_text("import unittest\nclass A(unittest.TestCase):\n    def test_a(self): self.skipTest('no')\n")
        res = baseline.run_wifi_python_suite(self.tmp, self.tmp / "py_home")
        self.assertEqual((res["ran"], res["skipped"], res["ok"]), (1, 1, False))

    def test_required_ctest_guard(self) -> None:
        self.assertEqual(baseline.verify_required_ctests_present(["d2_wifi_tls_test", "d2_server_messages_test"]), [])
        self.assertEqual(baseline.verify_required_ctests_present(["d2_server_messages_test"]), ["d2_wifi_*"])

    def test_parses_ctest_passed_failed_skipped_lines(self) -> None:
        sample = "\n".join([
            "  1/3 Test #1: d2_wifi_wire_test ...............   Passed    0.12 sec",
            "  2/3 Test #2: d2_xplay_stub_test ..............***Failed    4.41 sec",
            "  3/3 Test #3: d2_bink_test ....................***Skipped   0.01 sec",
        ])
        parsed = baseline.parse_ctest_output(sample)
        self.assertEqual(parsed["d2_wifi_wire_test"]["status"], "passed")
        self.assertEqual(parsed["d2_xplay_stub_test"]["status"], "failed")
        self.assertEqual(parsed["d2_bink_test"]["status"], "skipped")


class PhaseMatrixTests(unittest.TestCase):
    def test_all_required_phases_and_channels_covered(self) -> None:
        cuts = phases.all_cut_cases()
        ids = [c.id for c in cuts]
        self.assertEqual(len(ids), len(set(ids)), "duplicate cut case ids")
        got_phases = {c.phase for c in cuts}
        required_phases = {
            "bnet_open", "realm_open", "char_list", "create_game", "join_game",
            "game_open", "game_wait_af00", "game_loading", "game_playing",
            "game_background", "game_leaving",
        }
        self.assertTrue(required_phases.issubset(got_phases), required_phases - got_phases)
        for ch in ("bnet", "realm", "game"):
            self.assertTrue(any(c.channel == ch and c.kind == "hang" for c in cuts), f"missing hang on {ch}")
            self.assertTrue(any(c.channel == ch and c.kind == "drop" for c in cuts), f"missing drop on {ch}")
            self.assertTrue(any(c.channel == ch and c.kind == "reason" for c in cuts), f"missing reason on {ch}")

    def test_broken_frames_valid_hex_and_nonempty(self) -> None:
        frames = phases.broken_frame_cases()
        self.assertGreaterEqual(len(frames), 15)
        ids = [f.id for f in frames]
        self.assertEqual(len(ids), len(set(ids)))
        for f in frames:
            raw = bytes.fromhex(f.frame_hex)
            self.assertGreater(len(raw), 0)
            self.assertLessEqual(len(raw), 512)


class SanitizerFilterTests(unittest.TestCase):
    def test_old_line_seen_offline_is_known_with_count(self) -> None:
        msg = "index 128 out of bounds for type 'D2UnitStrc *[128]'"
        log = "\n".join([
            f"Source/D2Client/Unit/CUnit.cpp:1866:17: runtime error: {msg}",
            "SUMMARY: UndefinedBehaviorSanitizer: undefined-behavior Source/D2Client/Unit/CUnit.cpp:1866:17",
            f"Source/D2Client/Unit/CUnit.cpp:1866:17: runtime error: {msg}",
            "SUMMARY: UndefinedBehaviorSanitizer: undefined-behavior Source/D2Client/Unit/CUnit.cpp:1866:17",
        ])
        rep = sanitizer.classify_sanitizer_log(
            log,
            offline_sites={("Source/D2Client/Unit/CUnit.cpp", 1866, msg)},
            blame_fn=lambda f, l: (True, "0123456789abcdef0123456789abcdef01234567"),
        )
        self.assertTrue(rep["ok"], rep)
        self.assertEqual(rep["known_count"], 1)
        self.assertEqual(rep["known"][0]["count"], 2)
        self.assertTrue(rep["known"][0]["in_baseline"])
        self.assertTrue(rep["known"][0]["seen_offline"])
        self.assertEqual(rep["to_look_at"], [])

    def test_new_line_in_old_file_fails_even_if_seen_offline(self) -> None:
        msg = "signed integer overflow"
        log = f"Source/D2Client/Game/Game.cpp:2718:5: runtime error: {msg}\n"
        rep = sanitizer.classify_sanitizer_log(
            log,
            offline_sites={("Source/D2Client/Game/Game.cpp", 2718, msg)},
            blame_fn=lambda f, l: (False, "abcdef0123456789abcdef0123456789abcdef01"),
        )
        self.assertFalse(rep["ok"])
        self.assertEqual(rep["to_look_at_count"], 1)
        self.assertFalse(rep["to_look_at"][0]["in_baseline"])
        self.assertTrue(rep["to_look_at"][0]["seen_offline"])
        self.assertEqual(rep["to_look_at"][0]["reason"], "new_line_not_in_baseline")

    def test_old_line_not_seen_offline_fails(self) -> None:
        msg = "shift exponent 32 is too large for 32-bit type 'int'"
        log = f"Source/Bnclient/net_sid.cpp:116:38: runtime error: {msg}\n"
        rep = sanitizer.classify_sanitizer_log(
            log,
            offline_sites=set(),
            blame_fn=lambda f, l: (True, "0123456789abcdef0123456789abcdef01234567"),
        )
        self.assertFalse(rep["ok"])
        self.assertEqual(rep["to_look_at_count"], 1)
        self.assertTrue(rep["to_look_at"][0]["in_baseline"])
        self.assertFalse(rep["to_look_at"][0]["seen_offline"])
        self.assertEqual(rep["to_look_at"][0]["reason"], "old_line_not_seen_offline")

    def test_address_error_never_known_by_blame_and_offline_rule(self) -> None:
        log = "\n".join([
            "==123==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x1234",
            "    #0 0x1234 in D2Net::SRC::Client::HandlePacket(int) Source/D2Net/Src/Client.cpp:210:5",
        ])
        rep = sanitizer.classify_sanitizer_log(
            log,
            offline_sites={("Source/D2Net/Src/Client.cpp", 210, "AddressSanitizer: heap-buffer-overflow")},
            blame_fn=lambda f, l: (True, "0123456789abcdef0123456789abcdef01234567"),
        )
        self.assertFalse(rep["ok"])
        self.assertEqual(rep["known_asan_count"], 0)
        self.assertEqual(rep["to_look_at_count"], 1)
        self.assertEqual(rep["to_look_at"][0]["category"], "asan")
        self.assertEqual(rep["to_look_at"][0]["reason"], "asan_not_in_three_known_sites")

    def test_only_three_exact_asan_sites_are_known(self) -> None:
        log = "\n".join([
            "==1==ERROR: AddressSanitizer: global-buffer-overflow on address 0x1000",
            "    #0 0x1111 in D2Win::Src::D2Comp::AllocTxtEverythingItems() build/./Source/D2Win/Src/D2Comp.cpp:4124:56",
            "==1==ERROR: AddressSanitizer: stack-buffer-overflow on address 0x2000",
            "    #0 0x2222 in D2Win::Src::D2WinFont::sDrawWideString(unsigned short*, int, int, int, unsigned int, int) build/./Source/D2Win/Src/D2WinFont.cpp:404:59",
            "==1==ERROR: AddressSanitizer: stack-buffer-overflow on address 0x3000",
            "    #0 0x3333 in D2Win::Src::D2WinFont::sDrawWideStringWithDrawMode(unsigned short*, int, unsigned int, int, int, int, unsigned int) build/./Source/D2Win/Src/D2WinFont.cpp:467:59",
        ])
        rep = sanitizer.classify_sanitizer_log(log, blame_fn=OLD_LINE)
        self.assertTrue(rep["ok"], rep)
        self.assertEqual(rep["known_asan_count"], 3)
        self.assertEqual(rep["to_look_at_count"], 0)
        # On a line that is not old none of the three is known.
        rep_new = sanitizer.classify_sanitizer_log(log, blame_fn=NEW_LINE)
        self.assertEqual((rep_new["known_asan_count"], rep_new["to_look_at_count"]), (0, 3))
        # Neither is another error at the same place.
        for was, other in (("global-buffer-overflow", "heap-use-after-free"), ("stack-buffer-overflow", "stack-buffer-underflow")):
            rep_other = sanitizer.classify_sanitizer_log(log.replace(was, other), blame_fn=OLD_LINE)
            self.assertFalse(rep_other["ok"], other)
        # Wrong line in same function must NOT be excused.
        bad_line_log = "\n".join([
            "==1==ERROR: AddressSanitizer: stack-buffer-overflow on address 0x2000",
            "    #0 0x2222 in D2Win::Src::D2WinFont::sDrawWideString(unsigned short*, int, int, int, unsigned int, int) build/./Source/D2Win/Src/D2WinFont.cpp:405:59",
        ])
        bad_rep = sanitizer.classify_sanitizer_log(bad_line_log, blame_fn=lambda f, l: (True, "a" * 40))
        self.assertFalse(bad_rep["ok"])
        self.assertEqual(bad_rep["to_look_at_count"], 1)

    def test_realm_only_casts_require_exact_line_and_old_blame(self) -> None:
        msg = "call to function Bnclient::BnSend::BnetLoadAndReturn() through pointer to incorrect function type 'void *(*)()'"
        log_ok = f"Source/D2Launch/Src/CharSel.cpp:1681:65: runtime error: {msg}\n"
        rep_old = sanitizer.classify_sanitizer_log(log_ok, blame_fn=lambda f, l: (True, "a" * 40))
        self.assertTrue(rep_old["ok"], rep_old)
        self.assertEqual(rep_old["known_realm_casts_count"], 1)
        # Same file:line but blamed to a NEW commit -> must fail.
        rep_new = sanitizer.classify_sanitizer_log(log_ok, blame_fn=lambda f, l: (False, "b" * 40))
        self.assertFalse(rep_new["ok"])
        self.assertEqual(rep_new["to_look_at_count"], 1)
        # Another target or another wanted type on the same line is another fault.
        for was, other in (("Bnclient::BnSend::BnetLoadAndReturn", "Other::Fn"), ("void *(*)()", "int (*)(int)")):
            self.assertFalse(sanitizer.classify_sanitizer_log(log_ok.replace(was, other), blame_fn=OLD_LINE)["ok"], other)
        # Our own RealmScreens.cpp draw call goes in known_ours_casts; any line shift fails immediately.
        screens_src = runner.DEFAULT_REPO_DIR / "Source/D2Launch/Src/RealmScreens.cpp"
        draw_bg_lines = [
            lineno
            for lineno, line in enumerate(screens_src.read_text(encoding="utf-8").splitlines(), 1)
            if "gScreen.pfnDrawBackground(pControl);" in line
        ]
        self.assertEqual(len(draw_bg_lines), 1, draw_bg_lines)
        draw_bg_line = draw_bg_lines[0]
        ours_msg = "call to function D2Win::Src::D2WinImage::Draw(D2WinImage*) through pointer to incorrect function type 'int (*)(D2ControlStrc *)'"
        self.assertIn(("Source/D2Launch/Src/RealmScreens.cpp", draw_bg_line, ours_msg), sanitizer.OURS_KNOWN_CASTS)
        ours_ok = f"Source/D2Launch/Src/RealmScreens.cpp:{draw_bg_line}:5: runtime error: {ours_msg}\n"
        rep_ours = sanitizer.classify_sanitizer_log(ours_ok, blame_fn=lambda f, l: (False, "c" * 40))
        self.assertTrue(rep_ours["ok"], rep_ours)
        self.assertEqual(rep_ours["known_ours_casts_count"], 1)
        ours_moved = ours_ok.replace(f":{draw_bg_line}:", f":{draw_bg_line - 1}:")
        self.assertFalse(sanitizer.classify_sanitizer_log(ours_moved, blame_fn=lambda f, l: (False, "c" * 40))["ok"])
        ours_other = ours_ok.replace("D2WinImage::Draw", "D2WinButton::Draw")
        self.assertFalse(sanitizer.classify_sanitizer_log(ours_other, blame_fn=NEW_LINE)["ok"])

    def test_catches_realm_tables_failure_unfiltered(self) -> None:
        log = "Realm: tables: kind 3: missing rows\nRealm: tables: sounds.txt: missing\n"
        rep = sanitizer.classify_sanitizer_log(log, blame_fn=OLD_LINE)
        self.assertFalse(rep["ok"])
        self.assertEqual(len(sanitizer.format_to_look_at(rep["to_look_at"])), 2)

    def test_every_halt_is_a_crash(self) -> None:
        for line in (
            "[HALT] Source/D2Client/Game.cpp:12 expected something",
            "Realm: the connection ends: scmd.halt",
            "[CRASH] signal 11",
            "Assertion `x' failed.",
        ):
            self.assertFalse(sanitizer.classify_sanitizer_log(line, blame_fn=OLD_LINE)["ok"], line)
            end = "Realm: the game ends, reason 2, detail 0\n"
            self.assertEqual(runner.game_end_faults(end, 2), [])
            self.assertTrue(runner.game_end_faults(end + line + "\n", 2), line)

    def test_checker_lines_without_a_position_are_to_look_at(self) -> None:
        for line in (
            "<unknown>: runtime error: load of null pointer of type 'int'",
            "runtime error: signed integer overflow",
            "AddressSanitizer:DEADLYSIGNAL",
            "AddressSanitizer: hard rss limit exhausted (4000Mb vs 4001Mb)",
            "==7==ERROR: AddressSanitizer: SEGV on unknown address 0x0",
            "SUMMARY: AddressSanitizer: heap-buffer-overflow somewhere",
            "==7==ABORTING",
        ):
            rep = sanitizer.classify_sanitizer_log(line, blame_fn=OLD_LINE)
            self.assertFalse(rep["ok"], line)
            self.assertEqual(rep["to_look_at_count"], 1, line)

    def test_offline_record_without_sites_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / "offline.json"
            sanitizer.save_offline_baseline(path, built_commit="x", baseline_commit="y", log_text="nothing")
            with self.assertRaises(ValueError):
                sanitizer.load_offline_baseline(path)

    def test_real_git_blame_distinguishes_old_and_new_lines(self) -> None:
        repo = runner.DEFAULT_REPO_DIR
        checker = sanitizer.make_git_blame_checker(repo, built_commit="HEAD", baseline_commit="a33ad3943")
        old_ok, old_sha = checker("Source/D2Win/Src/D2WinFont.cpp", 404)
        self.assertTrue(old_ok, f"expected old line in a33ad3943, got sha={old_sha}")
        new_ok, new_sha = checker("Source/D2Client/Game/Game.cpp", 2718)
        self.assertFalse(new_ok, f"expected new line in old file after a33ad3943, got sha={new_sha}")
        # Verify all 9 audited sites are indeed old on HEAD.
        for f, ln, _kind in sanitizer.AUDITED_OLD_SITES:
            ok, sha = checker(f, ln)
            self.assertTrue(ok, f"audited site {f}:{ln} must be old in a33ad3943, got sha={sha}")

    def test_audited_sites_require_exact_kind_and_old_blame(self) -> None:
        self.assertEqual(len(sanitizer.AUDITED_OLD_SITES), 9)
        log_ok = "Source/Bnclient/net_sid.cpp:115:38: runtime error: shift exponent 32 is too large for 32-bit type 'int'\n"
        rep_old = sanitizer.classify_sanitizer_log(log_ok, blame_fn=lambda f, l: (True, "a" * 40))
        self.assertTrue(rep_old["ok"], rep_old)
        self.assertEqual(rep_old["audited_count"], 1)
        # Same audited site but blamed to a new commit -> must fail!
        rep_new = sanitizer.classify_sanitizer_log(log_ok, blame_fn=lambda f, l: (False, "b" * 40))
        self.assertFalse(rep_new["ok"])
        self.assertEqual(rep_new["audited_count"], 0)
        self.assertEqual(rep_new["to_look_at_count"], 1)
        # Different cast target on an audited line -> must fail!
        log_bad_target = "Source/D2Win/Src/D2WinButton.cpp:420:29: runtime error: call to function Other::Fn() through pointer to incorrect function type 'int (*)(D2ControlMsg *)'\n"
        rep_bad = sanitizer.classify_sanitizer_log(log_bad_target, blame_fn=lambda f, l: (True, "a" * 40))
        self.assertFalse(rep_bad["ok"])
        self.assertEqual(rep_bad["to_look_at_count"], 1)


def picture(path: pathlib.Path, text: str = "", *, game: bool = False) -> pathlib.Path:
    """A screen of 800x600 with this text where the messages stand; game draws the two orbs."""
    im = Image.new("RGB", (800, 600))
    draw = ImageDraw.Draw(im)
    for y in range(190, 330, 14):
        draw.text((280, y), text * 6, fill=(230, 230, 230))
    if game:
        draw.rectangle((40, 500, 100, 560), fill=(160, 10, 10))
        draw.rectangle((700, 500, 760, 560), fill=(10, 10, 160))
    im.save(path)
    return path


class FakeSession:
    """Answers like a game: what a click, a key or a control command does is up to the test."""

    def __init__(self, tmp: pathlib.Path) -> None:
        self.tmp = tmp
        self.log = ""
        self.text = ""
        self.game = False
        self.states = {"bnet": 2, "realm": 2, "game": 2}
        self.opened = {"bnet": 1, "realm": 1, "game": 1}
        self.answers: dict[str, str] = {}
        self.said: list[str] = []
        self.xplay_dir = tmp
        self.use_ctl = True
        self.is_asan = False
        self.forced_stop = False
        self.on_input = lambda _what: None
        self.on_shot = lambda _path: None
        self.is_active = True
        self.rc = 0

    def __enter__(self) -> "FakeSession":
        return self

    def __exit__(self, *_exc) -> None:
        pass

    def start(self) -> None:
        pass

    def alive(self) -> bool:
        return True

    def reach_title_menu(self, path: pathlib.Path) -> pathlib.Path:
        return self.shot(path)

    def say(self, steps) -> None:
        self.said += [steps] if isinstance(steps, str) else steps
        self.on_input(steps)

    def click(self, xy, _wait: float = 0.0, *, delay_ms: int = 0) -> None:
        self.on_input(xy)

    def shot(self, path: pathlib.Path, timeout: float = 0.0, as_png: bool = True) -> pathlib.Path:
        self.on_shot(path)
        return picture(path, self.text, game=self.game)

    def info(self, channel: str) -> dict[str, int]:
        return {"state": self.states[channel], "opened": self.opened[channel]}

    def ctl(self, command: str) -> str:
        return self.answers.get(command, "OK rc=0")

    def script(self, _words: str) -> None:
        pass

    def sent(self, _channel: str, _message: str) -> int:
        return 0

    def active(self) -> bool:
        return self.is_active

    def wait_inactive(self, timeout: float = 0.0) -> bool:
        return not self.is_active

    def wait_channel_state(self, channel: str, want: int, timeout: float = 0.0) -> dict[str, int]:
        if self.states[channel] != want:
            raise TimeoutError(channel)
        return self.info(channel)

    def log_size(self) -> int:
        return len(self.log)

    def read_log(self, start: int = 0) -> str:
        return self.log[start:]

    def stop(self, clean_exit: bool = True) -> int:
        return self.rc


class FastCase(TempDirCase):
    """No waiting: the pauses are there for a real game."""

    def setUp(self) -> None:
        super().setUp()
        patch = mock.patch.object(time, "sleep", lambda _s: None)
        patch.start()
        self.addCleanup(patch.stop)
        self.sess = FakeSession(self.tmp)


class MessageTests(FastCase):
    def faults(self, *, comes: bool = True, stays: bool = True, goes: bool = True) -> list[str]:
        before = picture(self.tmp / "before.bmp", "characters")
        self.sess.text = "MESSAGE" if comes else "characters"

        def shot(path: pathlib.Path) -> None:
            if path.name == "_held.bmp" and not stays:
                self.sess.text = "characters"

        def pressed(what) -> None:
            if goes and what == (400, 322):
                self.sess.text = ""

        self.sess.on_shot, self.sess.on_input = shot, pressed
        return screens.message_faults(self.sess, before, self.tmp / "shown.png", screens.SMALL_BOX, (400, 322))

    def test_a_message_must_come_stay_and_go_at_the_click(self) -> None:
        self.assertEqual(self.faults(), [])
        self.assertIn("no message came", self.faults(comes=False)[0])
        self.assertIn("did not stay", self.faults(stays=False)[0])
        self.assertIn("did not go", self.faults(goes=False)[0])

    def test_an_empty_screen_is_no_message(self) -> None:
        before = picture(self.tmp / "before.bmp", "characters")
        got = screens.message_faults(self.sess, before, self.tmp / "shown.png", screens.SMALL_BOX, (400, 322))
        self.assertTrue(any("no words" in f for f in got), got)

    def test_a_list_that_only_loads_shows_no_message(self) -> None:
        picture(self.tmp / "_before.bmp", "characters")
        cut = cuts.CutRun(self.sess, self.tmp, strict=True)
        for pixels, good in ((363, False), (756, True)):
            cut.faults = []
            with mock.patch.object(screens, "lit_pixels", lambda *_a, n=pixels: n):
                cut.message(screens.LIST_WORDS, (98, 555))
            self.assertEqual(any("no words" in f for f in cut.faults), not good, cut.faults)

    def test_the_lobbys_news_is_no_refusal(self) -> None:
        cut = cuts.CutRun(self.sess, self.tmp, strict=True)
        cut.message = lambda *_a: None
        cut.picture = picture(self.tmp / "shown.png", "NEWS")
        picture(self.tmp / "_news.bmp", "NEWS")
        cut.refusal()
        self.assertEqual(len(cut.faults), 1)
        cut.faults = []
        picture(self.tmp / "shown.png", "full")
        cut.refusal()
        self.assertEqual(cut.faults, [])


class CutTests(FastCase):
    def setUp(self) -> None:
        super().setUp()
        self.cut = cuts.CutRun(self.sess, self.tmp, strict=True)
        self.cases = {c.id: c for c in phases.all_cut_cases()}

    def run_case(self, case_id: str, step) -> dict:
        case = self.cases[case_id]
        names = ("signing_in", "at_characters", "asking_for_game", "entering_game", "playing", "bnet_drops_in_game", "leaving")
        with contextlib.ExitStack() as stack:
            for name in names:
                stack.enter_context(mock.patch.object(self.cut, name, step))
            stack.enter_context(mock.patch.object(cuts, "ensure_at_title", lambda _s: True))
            return self.cut.run(case, 1)

    def test_only_the_expected_reason_is_good(self) -> None:
        self.assertEqual(cuts.reason_faults("bnet", [4], 4), [])
        internal = phases.XP_REASONS["INTERNAL"]
        for got in ([], [2], [4, 2]):
            self.assertTrue(cuts.reason_faults("bnet", got, 4), got)
            self.assertTrue(cuts.reason_faults("bnet", got, internal), got)
        text = "Realm: stub: realm ended, reason 3\nRealm: stub: bnet ended, reason 4\n"
        self.assertEqual(cuts.ended_reasons("bnet", text), [4])
        line = "Realm: the game ends, reason 4, detail 0\n"
        self.assertEqual(runner.game_end_faults(line, 4), [])
        for got in ("", line.replace("4,", "2,"), line + line.replace("4,", "2,")):
            self.assertTrue(runner.game_end_faults(got, 4), got)

    def test_the_channel_must_have_been_opened(self) -> None:
        self.assertIn("never opened", self.run_case("bnet_open_internal", lambda *_a: None)["faults"][0])

        def opens(*_a) -> None:
            self.sess.opened["bnet"] += 1

        self.assertTrue(self.run_case("bnet_open_internal", opens)["ok"])

    def test_a_question_that_was_not_sent_is_a_fault(self) -> None:
        with mock.patch.object(time, "monotonic", iter(range(0, 1000, 5)).__next__):
            with self.assertRaises(TimeoutError):
                self.cut.wait_sent("realm", "03", 0)
        with mock.patch.object(self.cut, "wait_sent", side_effect=TimeoutError("message 03 was never sent")) as wait:
            with self.assertRaises(TimeoutError):
                self.cut.ask("create_game")
            self.assertEqual(wait.call_args.args[:2], ("realm", "03"))

    def test_refusals_ask_first(self) -> None:
        log = cuts.StubLog(self.sess)
        self.cut.in_lobby = True
        for case_id in ("create_exists", "join_game_full"):
            with mock.patch.object(self.cut, "ask", side_effect=TimeoutError("never sent")):
                with self.assertRaises(TimeoutError):
                    self.cut.asking_for_game(self.cases[case_id], 0, log)

    def test_drops_are_the_stubs_own(self) -> None:
        for how in ("create", "join"):
            for channel in ("realm", "bnet"):
                case = self.cases[f"{how}_drop_{channel}"]
                self.assertRegex(case.stub_script, rf"\bdrop_{channel}=\d+:{case.expected_reason}\b")
                self.assertEqual((case.kind, case.channel), ("drop", channel))

    def playing(self, fill: str, log: str) -> list[str]:
        case = self.cases["game_playing_stall_full"]
        self.assertNotIn("drop_", case.stub_script)
        self.sess.answers["fill"] = fill
        self.sess.log, self.cut.case_log, self.cut.faults = log, 0, []
        with mock.patch.object(self.cut, "play_game"), mock.patch.object(self.cut, "message"):
            self.cut.playing(case, phases.XP_REASONS["LOST"], cuts.StubLog(self.sess))
        return self.cut.faults

    def test_the_queue_must_really_get_full(self) -> None:
        told, end = "Realm: the connection ends: net.client.send_full\n", "Realm: the game ends, reason 4, detail 0\n"
        self.assertEqual(self.playing("FILLED 321", told + end), [])
        self.assertTrue(self.playing("ERR not_full", told + end))
        self.assertTrue(self.playing("FILLED 321", end))
        self.assertTrue(self.playing("FILLED 321", told + end.replace("4,", "3,")))

    def test_the_game_must_be_visible_before_the_cut(self) -> None:
        self.sess.game = True
        runner.wait_game_hud(self.sess, self.tmp / "hud.bmp")
        self.sess.states["game"] = 3
        with self.assertRaisesRegex(RuntimeError, "before it was visible"):
            runner.wait_game_hud(self.sess, self.tmp / "hud.bmp")
        self.sess.game = False
        with self.assertRaises(TimeoutError):
            runner.wait_game_hud(self.sess, self.tmp / "hud.bmp", timeout=0.05)
        with mock.patch.object(self.cut, "to_lobby"), mock.patch.object(runner, "_lobby_enter_game"):
            with mock.patch.object(runner, "wait_game_hud", side_effect=TimeoutError("not visible")):
                with self.assertRaises(TimeoutError):
                    self.cut.playing(self.cases["game_playing_drop_lost"], 4, cuts.StubLog(self.sess))


class WholeRunTests(FastCase):
    """The runs themselves, with a game that does everything but the last step."""

    def test_broken_frames_want_the_way_back_to_the_title(self) -> None:
        end = "Realm: the game ends, reason 2, detail 0\n"

        def pressed(what) -> None:
            if what == "+0 key Return":
                self.sess.text = ""

        def enter(*_a, **_kw) -> None:
            self.sess.log += end
            self.sess.states["game"], self.sess.text = 2, ""

        def seen(*_a, **_kw) -> pathlib.Path:
            path = picture(self.tmp / "hud.bmp", "", game=True)
            self.sess.states["game"], self.sess.text = 3, "MESSAGE"
            return path

        self.sess.on_input = pressed
        with contextlib.ExitStack() as stack:
            for name, value in {
                "RealmSession": lambda **_kw: self.sess,
                "_signin_to_chars": mock.Mock(),
                "_chars_to_lobby": mock.Mock(),
                "_lobby_enter_game": enter,
                "wait_game_hud": seen,
            }.items():
                stack.enter_context(mock.patch.object(runner, name, value))
            back = stack.enter_context(mock.patch.object(runner, "_lobby_exit_to_title"))
            self.assertTrue((res := runner.run_broken_frames(self.tmp, self.tmp, self.tmp, runner.RunInfo()))["ok"], res)
            back.side_effect = RuntimeError("still in the lobby")
            res = runner.run_broken_frames(self.tmp, self.tmp, self.tmp, runner.RunInfo())
            self.assertFalse(res["ok"])
            self.assertIn("still in the lobby", res["faults"][0])

    def strace_run(self, *, leaves: bool, title: bool, told: bool = True) -> dict:
        self.sess = FakeSession(self.tmp)
        self.sess.text = "TITLE"

        def pressed(what) -> None:
            if what == runner.LOBBY_GO_XY:
                self.sess.game = True
            elif what == runner.ESC_SAVE_EXIT_XY and leaves:
                self.sess.game = False
            if what == runner.ESC_SAVE_EXIT_XY and told:
                self.sess.log += "Realm: stub: game closed\n"
            if what == runner.CHAR_EXIT_XY and not title:
                Image.new("RGB", (800, 600), (200, 200, 200)).save(self.tmp / "grey.bmp")
                self.sess.shot = lambda *_a, **_kw: self.tmp / "grey.bmp"

        self.sess.on_input = pressed
        good_trace = strace_check.analyze_strace_text(trace(StraceCheckTests.GOOD))
        with contextlib.ExitStack() as stack:
            stack.enter_context(mock.patch.object(runner, "RealmSession", lambda **_kw: self.sess))
            stack.enter_context(mock.patch.object(runner, "is_esc_menu", lambda _p: True))
            stack.enter_context(mock.patch.object(strace_check, "analyze_strace_file", lambda _p: good_trace))
            return runner.run_strace_realm_check(self.tmp, self.tmp, self.tmp, runner.RunInfo())

    def test_submit_signin_form_drives_username_password_fields(self) -> None:
        events: list[object] = []
        self.sess.on_input = events.append
        runner.submit_signin_form(self.sess, saved=False, username="Hero", password="pw", press_next=True)
        self.assertEqual(
            events,
            [runner.REALM_USER_FIELD_XY, "+0 type Hero", runner.REALM_PASS_FIELD_XY, "+0 type pw", runner.REALM_NEXT_XY],
        )
        events.clear()
        runner.submit_signin_form(self.sess, saved=True, password="pw", press_next=False)
        self.assertEqual(events, [runner.REALM_PASS_FIELD_XY, "+0 type pw"])
        self.assertFalse(hasattr(runner, "REALM_CHOOSER_LINK_XY"))
        with_wifi = self.tmp / "with_wifi"
        no_wifi = self.tmp / "no_wifi"
        with_wifi.write_bytes(b"xx\x00MULTIPLAYER\x00yy")
        no_wifi.write_bytes(b"xx\x00ONLINE REALM\x00yy")
        self.assertTrue(runner.has_wifi_play(with_wifi))
        self.assertFalse(runner.has_wifi_play(no_wifi))
        self.assertEqual(runner.RealmSession(binary=with_wifi, mpq_dir=self.tmp, run_dir=self.tmp).online_realm_xy, runner.TITLE_ONLINE_REALM_XY)
        self.assertEqual(runner.RealmSession(binary=no_wifi, mpq_dir=self.tmp, run_dir=self.tmp).online_realm_xy, runner.TITLE_MULTIPLAYER_XY)

    def test_plain_run_wants_save_and_exit_and_the_title(self) -> None:
        self.assertTrue((res := self.strace_run(leaves=True, title=True))["ok"], res)
        self.assertIn("SAVE AND EXIT", self.strace_run(leaves=False, title=True)["faults"][0])
        self.assertIn("SAVE AND EXIT", self.strace_run(leaves=True, title=True, told=False)["faults"][0])
        self.assertIn("the title did not come back", self.strace_run(leaves=True, title=False)["faults"][0])

    def test_a_silent_checker_is_not_clean(self) -> None:
        self.assertTrue(runner.RunInfo().finish(self.sess)["clean"])
        self.sess.is_asan = True
        res = runner.RunInfo().finish(self.sess)
        self.assertEqual((res["clean"], res["checker_build"]), (False, True))

    def test_the_mod_must_be_open(self) -> None:
        plain, mod = self.tmp / "plain", self.tmp / "mod"
        for folder in (plain, mod):
            folder.mkdir()
        (plain / "d2data.mpq").touch()
        (mod / "d2data.mpq").symlink_to(plain / "d2data.mpq")
        self.assertEqual(runner.mod_only_files(mod, plain), set())
        (mod / "Patch_D2.mpq").touch()
        self.assertEqual({p.name for p in runner.mod_only_files(mod, plain)}, {"Patch_D2.mpq"})

        def loop(opened: set[pathlib.Path]) -> dict:
            self.sess.open_files = lambda: opened
            self.sess.metrics = lambda: {}
            self.sess.states["realm"], self.sess.game = 0, True
            with contextlib.ExitStack() as stack:
                stack.enter_context(mock.patch.object(runner, "RealmSession", lambda **_kw: self.sess))
                for name in ("_signin_to_chars", "_chars_to_lobby", "_lobby_enter_game", "_leave_game_to_lobby", "_lobby_exit_to_title"):
                    stack.enter_context(mock.patch.object(runner, name))
                stack.enter_context(mock.patch.object(self.sess, "wait_inactive", lambda **_kw: True))
                return runner.run_play_loop(self.tmp, plain, self.tmp, runner.RunInfo(), cycles=1, seconds=0, mod_dir=mod)

        self.assertTrue((res := loop({(mod / "Patch_D2.mpq").resolve()}))["ok"], res)
        self.assertIn("the mod is not loaded", loop(set())["cycles"][0]["faults"][0])


class SessionTests(TempDirCase):
    def session(self, program: str) -> runner.RealmSession:
        game = self.tmp / "game.sh"
        game.write_text("#!/bin/sh\n" + program)
        game.chmod(0o755)
        (self.tmp / "mpq").mkdir()
        (self.tmp / "mpq" / "a.mpq").touch()
        sess = runner.RealmSession(binary=game, mpq_dir=self.tmp / "mpq", run_dir=self.tmp / "run")
        self.addCleanup(sess.stop, False)
        return sess

    def test_a_game_that_had_to_be_killed_is_not_good(self) -> None:
        sess = self.session("trap 'exit 0' TERM\necho up\nwhile :; do sleep 0.05; done\n")
        sess.start()
        sess.wait_log("up")
        self.assertNotEqual(sess.stop(timeout=0.2), 0)
        self.assertTrue(sess.forced_stop)

    def test_a_game_that_leaves_by_itself_is_good(self) -> None:
        sess = self.session("exit 0\n")
        sess.start()
        sess.proc.wait(timeout=5)
        self.assertEqual((sess.stop(), sess.forced_stop), (0, False))

    def test_a_relative_trace_path_is_the_callers(self) -> None:
        sess = runner.RealmSession(binary=self.tmp, mpq_dir=self.tmp, run_dir=self.tmp, strace_path=pathlib.Path("a.strace"))
        self.assertEqual(sess.strace_path, pathlib.Path.cwd() / "a.strace")

    def test_active_wants_a_plain_answer(self) -> None:
        sess = self.session("")
        for reply, want in (("ACTIVE 1", True), ("ACTIVE 0", False)):
            with mock.patch.object(sess, "ctl", lambda _c, reply=reply: reply):
                self.assertIs(sess.active(), want)
        for reply in ("", "ERR unknown", "ACTIVE", "ACTIVE 10"):
            with mock.patch.object(sess, "ctl", lambda _c, reply=reply: reply), self.assertRaises(RuntimeError):
                sess.active()

    def test_the_game_gets_no_folder_or_bus_of_the_owner(self) -> None:
        sess = self.session("env\n")
        sess.start()
        sess.proc.wait(timeout=5)
        env = dict(x.split("=", 1) for x in sess.read_log().splitlines() if "=" in x)
        run = str(self.tmp / "run")
        folders = ("HOME", "D2_REGISTRY", "XDG_RUNTIME_DIR", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME")
        for name in folders:
            self.assertTrue(env[name].startswith(run), f"{name}={env[name]}")
        for name in ("DBUS_SESSION_BUS_ADDRESS", "DBUS_SYSTEM_BUS_ADDRESS"):
            self.assertEqual(env[name], "disabled:")

    def test_only_folders_of_the_tool_are_emptied(self) -> None:
        run = self.tmp / "mine"
        run.mkdir()
        (run / "letter.txt").write_text("keep me")
        with self.assertRaises(RuntimeError):
            runner.prepare_run_dir(run)
        self.assertTrue((run / "letter.txt").is_file())
        runner.prepare_run_dir(self.tmp / "new")
        (self.tmp / "new" / "old_run.txt").touch()
        runner.prepare_run_dir(self.tmp / "new")
        self.assertFalse((self.tmp / "new" / "old_run.txt").exists())

    def test_single_player_plays_in_a_folder_of_its_own(self) -> None:
        with mock.patch.object(runner, "RealmSession", side_effect=InterruptedError) as made:
            with self.assertRaises(InterruptedError):
                runner.run_single_player_check(self.tmp, self.tmp, self.tmp / "out")
        self.assertEqual(made.call_args.kwargs["run_dir"], self.tmp / "out" / "proc")


class CommandLineTests(TempDirCase):
    def refused(self, *args: str) -> str:
        """What a call that has to end with 2 says; nothing may run."""
        err = io.StringIO()
        with mock.patch.object(runner, "_run", side_effect=AssertionError("it ran")), contextlib.redirect_stderr(err):
            with self.assertRaises(SystemExit) as end:
                runner.main([*args, "--mpq", str(self.tmp), "--out", str(self.tmp / "out")])
        self.assertEqual(end.exception.code, 2)
        return err.getvalue()

    def test_wrong_selections_are_refused(self) -> None:
        tool = ["--ctl-bin", str(self.tmp / "game")]
        self.refused("cuts", *tool, "--cases", "no_such_case")
        self.refused("cuts", *tool, "--cases", "create_exists", "no_such_case")
        self.refused("cuts", *tool, "--cases")
        self.refused("cuts", *tool, "--phase", "no_such_phase")
        self.refused("cuts", *tool, "--phase", "bnet_open", "--cases", "create_exists")
        self.refused("walks", *tool, "no_such_walk")
        for number in ("0", "-1"):
            self.refused("play-loop", *tool, "--cycles", number)

    def test_strict_is_refused_where_it_cannot_work(self) -> None:
        self.assertIn("strict", self.refused("strace", "--bin", str(self.tmp / "game"), "--strict"))
        self.assertIn("strict", self.refused("walks", "--ctl-bin", str(self.tmp / "game"), "--strict"))

    def test_checker_runs_refuse_a_plain_binary(self) -> None:
        plain = self.tmp / "game"
        plain.write_bytes(b"plain")
        self.assertIn("no checker build", self.refused("offline-asan-baseline", "--bin", str(plain)))
        self.assertIn("no checker build", self.refused("cuts", "--ctl-bin", str(plain), "--offline-ubsan", str(plain)))

    def test_the_gate_stops_the_run(self) -> None:
        with mock.patch.object(runner, "gate_faults", lambda *_a: ["the source tree is dirty"]):
            self.assertIn("dirty", self.refused("cuts", "--ctl-bin", str(self.tmp / "game"), "--gate"))


class GateTests(TempDirCase):
    def setUp(self) -> None:
        super().setUp()
        self.repo, self.build = self.tmp / "repo", self.tmp / "build"
        self.repo.mkdir()
        self.build.mkdir()
        self.source, self.header = self.repo / "a.c", self.repo / "a.h"
        self.source.write_text('#include "a.h"\nint main(void) { return A; }\n')
        self.header.write_text("#define A 0\n")
        (self.build / "build.ninja").write_text(
            "rule cc\n  command = cc -MD -MF $out.d -c $in -o $out\n  deps = gcc\n  depfile = $out.d\n"
            "rule ld\n  command = cc $in -o $out\n"
            f"build a.o: cc {self.source}\nbuild game: ld a.o\n"
        )
        self.git("init", "-q")
        self.git("add", ".")
        self.git("-c", "user.name=t", "-c", "user.email=t", "commit", "-qm", "a")
        self.make()
        self.sha = self.git("rev-parse", "HEAD")

    def git(self, *args: str) -> str:
        return subprocess.run(["git", "-C", str(self.repo), *args], check=True, capture_output=True, text=True).stdout.strip()

    def make(self) -> None:
        subprocess.run(["ninja", "-C", str(self.build)], check=True, capture_output=True)

    def faults(self, sha: str | None = None) -> list[str]:
        return runner.gate_faults(self.repo, [self.build / "game"], self.sha if sha is None else sha)

    def test_a_clean_built_commit_is_let_through(self) -> None:
        self.assertEqual(self.faults(), [])

    def test_a_dirty_tree_is_refused(self) -> None:
        (self.repo / "new.txt").touch()
        self.assertIn("dirty", self.faults()[0])

    def test_a_binary_older_than_a_source_or_header_is_refused(self) -> None:
        later = (self.build / "game").stat().st_mtime + 10
        for changed in (self.source, self.header):
            was = changed.stat().st_mtime
            os.utime(changed, (later, later))
            self.assertIn("older than its source", self.faults()[0], changed.name)
            os.utime(changed, (was, was))
        self.assertEqual(self.faults(), [])

    def test_another_or_no_commit_is_refused(self) -> None:
        self.assertTrue(self.faults(""))
        self.assertTrue(self.faults("0" * 40))

    def test_a_missing_binary_or_build_is_refused(self) -> None:
        self.assertTrue(runner.gate_faults(self.repo, [self.build / "none"], self.sha))
        lone = self.tmp / "lone"
        shutil.copy(self.build / "game", lone)
        self.assertTrue(runner.gate_faults(self.repo, [lone], self.sha))


class WalkCatalogTests(unittest.TestCase):
    def test_all_31_walk_cases_present(self) -> None:
        expected = {
            "exit_offline", "chooser_back", "round_trip", "bnet_ends_in_game", "bnet_lost_in_game",
            "world_ends", "bnet_ends_at_chars", "realm_ends_at_chars", "bnet_ends_in_lobby",
            "bnet_closed_in_lobby", "bnet_lost_in_lobby", "bnet_ends_before_list", "realm_ends_in_lobby",
            "create_refused", "join_refused", "create_unanswered", "join_unanswered", "join_timeout",
            "bnet_ends_in_profile", "realm_ends_loading", "realm_refused", "realm_hangs", "hero_refused",
            "panel_after_chars", "warlock", "phone_twice",
            "old_reason", "warlock_select",
            "realm_silent_loading_exit", "game_ends_join_wait", "two_ends_then_game",
        }
        self.assertEqual(set(walks.CASES.keys()), expected)


if __name__ == "__main__":
    unittest.main()
