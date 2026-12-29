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
import sanitizer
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
        rep = sanitizer.classify_sanitizer_log(log, blame_fn=lambda f, l: (False, None))
        self.assertTrue(rep["ok"], rep)
        self.assertEqual(rep["known_asan_count"], 3)
        self.assertEqual(rep["to_look_at_count"], 0)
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
        log_ok = f"Source/D2Launch/Src/MainMenus.cpp:6254:65: runtime error: {msg}\n"
        rep_old = sanitizer.classify_sanitizer_log(log_ok, blame_fn=lambda f, l: (True, "a" * 40))
        self.assertTrue(rep_old["ok"], rep_old)
        self.assertEqual(rep_old["known_realm_casts_count"], 1)
        # Same file:line but blamed to a NEW commit -> must fail.
        rep_new = sanitizer.classify_sanitizer_log(log_ok, blame_fn=lambda f, l: (False, "b" * 40))
        self.assertFalse(rep_new["ok"])
        self.assertEqual(rep_new["to_look_at_count"], 1)
        # Our own RealmScreens.cpp:477 draw call goes in known_ours_casts; moved line 476 fails.
        ours_ok = "Source/D2Launch/Src/RealmScreens.cpp:477:5: runtime error: call to function D2Win::Src::D2WinImage::Draw(D2WinImage*) through pointer to incorrect function type 'int (*)(D2ControlStrc *)'\n"
        rep_ours = sanitizer.classify_sanitizer_log(ours_ok, blame_fn=lambda f, l: (False, "c" * 40))
        self.assertTrue(rep_ours["ok"], rep_ours)
        self.assertEqual(rep_ours["known_ours_casts_count"], 1)
        ours_moved = ours_ok.replace(":477:", ":476:")
        self.assertFalse(sanitizer.classify_sanitizer_log(ours_moved, blame_fn=lambda f, l: (False, "c" * 40))["ok"])

    def test_catches_realm_tables_failure_unfiltered(self) -> None:
        log = "Realm: tables: kind 3: missing rows\nRealm: tables: sounds.txt: missing\n"
        hits, rep = runner.filter_sanitizer_hits(log, blame_fn=lambda f, l: (True, "a" * 40))
        self.assertFalse(rep["ok"])
        self.assertEqual(len(hits), 2)

    def test_real_git_blame_distinguishes_old_and_new_lines(self) -> None:
        repo = runner.DEFAULT_REPO_DIR
        checker = sanitizer.make_git_blame_checker(repo, built_commit="de7c79800", baseline_commit="a33ad3943")
        old_ok, old_sha = checker("Source/D2Win/Src/D2WinFont.cpp", 404)
        self.assertTrue(old_ok, f"expected old line in a33ad3943, got sha={old_sha}")
        new_ok, new_sha = checker("Source/D2Client/Game/Game.cpp", 2718)
        self.assertFalse(new_ok, f"expected new line in old file after a33ad3943, got sha={new_sha}")
        # Verify all 9 audited sites are indeed old on de7c79800.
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


class WalkCatalogTests(unittest.TestCase):
    def test_all_34_walk_cases_present(self) -> None:
        expected = {
            "exit_offline", "chooser_back", "round_trip", "bnet_ends_in_game", "bnet_lost_in_game",
            "world_ends", "bnet_ends_at_chars", "realm_ends_at_chars", "bnet_ends_in_lobby",
            "bnet_closed_in_lobby", "bnet_lost_in_lobby", "bnet_ends_before_list", "realm_ends_in_lobby",
            "create_refused", "join_refused", "create_unanswered", "join_unanswered", "join_timeout",
            "bnet_ends_in_profile", "realm_ends_loading", "realm_refused", "realm_hangs", "hero_refused",
            "panel_after_chars", "owner_hint", "owner_hint_640", "warlock", "phone_twice",
            "unknown_device", "old_reason", "warlock_select",
            "realm_silent_loading_exit", "game_ends_join_wait", "two_ends_then_game",
        }
        self.assertEqual(set(walks.CASES.keys()), expected)


if __name__ == "__main__":
    unittest.main()
