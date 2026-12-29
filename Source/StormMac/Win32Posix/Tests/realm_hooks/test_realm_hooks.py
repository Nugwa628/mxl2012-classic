#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Offline unit and fault-injection tests for the realm_hooks suite (proving every check can fail)."""

from __future__ import annotations

import pathlib
import sys
import unittest

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import baseline
import phases
import runner
import strace_check
import walks


class StraceCheckTests(unittest.TestCase):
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
        ])
        rep = strace_check.analyze_strace_text(sample)
        self.assertTrue(rep["ok"], rep)
        self.assertEqual(rep["forbidden_count"], 0)
        self.assertEqual(rep["allowed_count"], 10)

    def test_catches_af_inet_socket_connect_and_send(self) -> None:
        sample = "\n".join([
            "2001 socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP) = 7",
            '2001 sendto(7, "x", 1, 0, {sa_family=AF_INET, sin_port=htons(7), sin_addr=inet_addr("198.51.100.10")}, 16) = 1',
        ])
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
        ])
        rep = strace_check.analyze_strace_text(sample)
        self.assertFalse(rep["ok"])
        self.assertEqual(rep["forbidden_count"], 4)

    def test_catches_unfinished_resumed_connect(self) -> None:
        sample = "\n".join([
            "[pid  401] socket(AF_INET, SOCK_STREAM, IPPROTO_TCP) = 11",
            '[pid  401] connect(11, {sa_family=AF_INET, sin_port=htons(6112), <unfinished ...>',
            "[pid  402] socketpair(AF_UNIX, SOCK_STREAM, 0, [12, 13]) = 0",
            '[pid  401] <... connect resumed>sin_addr=inet_addr("127.0.0.1")}, 16) = 0',
        ])
        rep = strace_check.analyze_strace_text(sample)
        self.assertFalse(rep["ok"])
        self.assertEqual(rep["forbidden_count"], 2)

    def test_live_strace_catches_real_socket(self) -> None:
        res = strace_check.self_test_detects_socket()
        self.assertTrue(res["ok"], res)
        self.assertTrue(res["clean"]["ok"])
        self.assertFalse(res["dirty"]["ok"])
        self.assertGreaterEqual(res["dirty"]["forbidden_count"], 2)


class BaselineCompareTests(unittest.TestCase):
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
            "wifi_python": {"ok": True, "ran": 77},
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
    def test_catches_real_asan_and_ubsan_errors(self) -> None:
        log = "\n".join([
            "==123==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x1234",
            "    #0 in D2Net::SRC::Client::HandlePacket Source/D2Net/Src/Client.cpp:210",
            "Source/D2MCPClient/ToMCP.cpp:99:5: runtime error: signed integer overflow",
        ])
        hits, _ = runner.filter_sanitizer_hits(log)
        self.assertGreaterEqual(len(hits), 2)

    def test_allows_only_documented_upstream_and_ours_function_casts(self) -> None:
        log = "\n".join([
            "Source/StormMac/Win32Posix/Runtime.cpp:19:9: runtime error: call to function Fog::Src::LogManager::InitCriticalSection(void*) through pointer to incorrect function type 'void (*)(void *)'",
            "SUMMARY: UndefinedBehaviorSanitizer: undefined-behavior Source/StormMac/Win32Posix/Runtime.cpp:19:9",
            "Source/D2Launch/Src/MainMenus.cpp:6252:65: runtime error: call to function Bnclient::BnSend::BnetLoadAndReturn() through pointer to incorrect function type 'void *(*)()'",
            "SUMMARY: UndefinedBehaviorSanitizer: undefined-behavior Source/D2Launch/Src/MainMenus.cpp:6252:65",
            "Source/D2Launch/Src/RealmScreens.cpp:476:5: runtime error: call to function D2Win::Src::D2WinImage::Draw(D2WinImage*) through pointer to incorrect function type 'int (*)(D2ControlStrc *)'",
            "SUMMARY: UndefinedBehaviorSanitizer: undefined-behavior Source/D2Launch/Src/RealmScreens.cpp:476:5",
        ])
        hits, allowed = runner.filter_sanitizer_hits(log)
        self.assertEqual(hits, [])
        self.assertEqual(len(allowed), 6)
        self.assertFalse(runner.UPSTREAM_SANITIZER_ALLOW_RE.search("D2Launch/Src/RealmScreens.cpp:476:"))
        self.assertTrue(runner.OURS_SANITIZER_ALLOW_RE.search("Source/D2Launch/Src/RealmScreens.cpp:476:5: runtime error: call to function D2Win::Src::D2WinImage::Draw(D2WinImage*) through pointer to incorrect function type 'int (*)(D2ControlStrc *)'"))

    def test_catches_moved_realm_screens_line_and_new_casts(self) -> None:
        log = "\n".join([
            "Source/D2Launch/Src/RealmScreens.cpp:439:5: runtime error: call to function D2Win::Src::D2WinImage::Draw(D2WinImage*) through pointer to incorrect function type 'int (*)(D2ControlStrc *)'",
            "Source/D2Net/Src/RealmGame.cpp:50:5: runtime error: call to function FooBar() through pointer to incorrect function type 'void (*)(void *)'",
            "SUMMARY: UndefinedBehaviorSanitizer: undefined-behavior Source/D2Net/Src/RealmGame.cpp:50:5",
        ])
        hits, allowed = runner.filter_sanitizer_hits(log)
        self.assertEqual(len(hits), 3)
        self.assertEqual(allowed, [])

    def test_catches_realm_tables_failure_unfiltered(self) -> None:
        log = "Realm: tables: kind 3: missing rows\nRealm: tables: sounds.txt: missing\n"
        hits, allowed = runner.filter_sanitizer_hits(log)
        self.assertEqual(hits, ["Realm: tables: kind 3: missing rows", "Realm: tables: sounds.txt: missing"])
        self.assertEqual(allowed, [])


class WalkCatalogTests(unittest.TestCase):
    def test_all_32_walk_cases_present(self) -> None:
        expected = {
            "exit_offline", "chooser_back", "round_trip", "bnet_ends_in_game", "bnet_lost_in_game",
            "world_ends", "bnet_ends_at_chars", "realm_ends_at_chars", "bnet_ends_in_lobby",
            "bnet_closed_in_lobby", "bnet_lost_in_lobby", "bnet_ends_before_list", "realm_ends_in_lobby",
            "create_refused", "join_refused", "create_unanswered", "join_unanswered", "realm_ends_loading",
            "realm_refused", "realm_hangs", "hero_refused", "panel_after_chars", "owner_hint",
            "owner_hint_640", "warlock", "phone_twice", "unknown_device", "old_reason", "warlock_select",
            "realm_silent_loading_exit", "game_ends_join_wait", "two_ends_then_game",
        }
        self.assertEqual(set(walks.CASES.keys()), expected)


if __name__ == "__main__":
    unittest.main()
