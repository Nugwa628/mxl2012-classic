#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Declarative phase matrix, XP_REASON catalog, and broken-frame vectors for realm hooks testing."""

from __future__ import annotations

from dataclasses import dataclass

# Mirrors xplay/include/d2_xplay_client.h XP_REASON_* values and RealmWords.cpp titles.
XP_REASONS: dict[str, tuple[int, str]] = {
    "INTERNAL": (1, "Something went wrong"),
    "PROTOCOL": (2, "Unexpected realm reply"),
    "CLOSED": (3, "Disconnected"),
    "LOST": (4, "Connection lost"),
    "NO_NETWORK": (10, "No internet connection"),
    "NO_ADDRESS": (11, "Realm unavailable"),
    "NO_ANSWER": (12, "Realm unavailable"),
    "CERTIFICATE": (13, "Connection blocked for safety"),
    "CLASSIC_OFF": (20, "Realm closed to classic clients"),
    "CLIENT_TOO_OLD": (21, "Update needed"),
    "UNAVAILABLE": (22, "Realm unavailable"),
    "BAD_CODE": (30, "Code not accepted"),
    "BAD_PROOF": (31, "Could not verify your login"),
    "UNKNOWN_DEVICE": (32, "Sign in again"),
    "NAME_TAKEN": (33, "Name already taken"),
    "INVALID_NAME": (34, "Invalid account name"),
    "RATE_LIMITED": (35, "Too many tries"),
    "BANNED": (36, "Account closed"),
    "OWNER_PROOF_STALE": (37, "Refresh needed on your PC"),
    "ACCOUNT_IN_USE": (38, "Already signed in"),
    "NOT_ALLOWED": (39, "Action not allowed"),
    "TOO_MANY_DEVICES": (40, "Too many linked devices"),
    "BAD_PASSWORD": (41, "Wrong account or password"),
    "OWNER_FILE_BROKEN": (42, "Could not read login file"),
    "OWNER_REFUSED": (43, "Ownership could not be verified"),
    "NO_SAVED_LOGIN": (44, "Sign in again"),
    "STORAGE": (45, "Could not save login"),
    "OWNER_FILE_OLD": (46, "Login file needs a refresh"),
    "OTHER_OWNER": (47, "Wrong copy of the game"),
    "NO_ENDPOINT": (60, "Could not enter game"),
    "TICKET": (61, "Could not enter game"),
    "WARLOCK": (62, "Warlock"),
    "AREA": (63, "Character location not supported"),
    "MODS": (64, "Different mod version"),
    "SEAT_PROOF": (65, "Could not verify your login"),
    "GAME_FULL": (66, "Game is full"),
    "GAME_OVER": (67, "Game has ended"),
    "REVOKED": (68, "Session ended"),
    "NEEDS_EXPANSION": (69, "Expansion required"),
    "NOT_TRANSLATABLE": (70, "Unexpected realm reply"),
    "TOO_SLOW": (71, "Connection fell behind"),
    "PAGE": (72, "Unsupported character items"),
}


@dataclass(frozen=True)
class CutCase:
    id: str
    phase: str
    channel: str
    kind: str
    stub_script: str
    expected_reason: str
    expected_title: str
    allow_retry: bool
    runnable_today: bool
    waits_for: tuple[str, ...] = ()
    timeout_s: float = 20.0
    notes: str = ""


@dataclass(frozen=True)
class BrokenFrameCase:
    id: str
    description: str
    frame_hex: str
    expected_reason: str = "PROTOCOL"
    waits_for: tuple[str, ...] = ("hooks", "hooksb", "lobby")


def _bnet_open_cases() -> list[CutCase]:
    cases: list[CutCase] = [
        CutCase(
            id="bnet_open_hang",
            phase="bnet_open",
            channel="bnet",
            kind="hang",
            stub_script="delay=20 hang=bnet limit=1200",
            expected_reason="NO_ANSWER",
            expected_title=XP_REASONS["NO_ANSWER"][1],
            allow_retry=True,
            runnable_today=True,
        ),
        CutCase(
            id="bnet_open_storage",
            phase="bnet_open",
            channel="bnet",
            kind="reason",
            stub_script="delay=20 storage=0",
            expected_reason="STORAGE",
            expected_title=XP_REASONS["STORAGE"][1],
            allow_retry=True,
            runnable_today=True,
        ),
        CutCase(
            id="bnet_open_internal",
            phase="bnet_open",
            channel="bnet",
            kind="reason",
            stub_script="delay=20 sign_in=INTERNAL",
            expected_reason="INTERNAL",
            expected_title=XP_REASONS["INTERNAL"][1],
            allow_retry=True,
            runnable_today=True,
        ),
    ]
    bnet_reasons = [
        ("BAD_CODE", "sign_in=BAD_CODE", True),
        ("BAD_PROOF", "sign_in=BAD_PROOF", True),
        ("UNKNOWN_DEVICE", "sign_in=UNKNOWN_DEVICE", True),
        ("NAME_TAKEN", "sign_in=NAME_TAKEN", True),
        ("INVALID_NAME", "sign_in=INVALID_NAME", True),
        ("RATE_LIMITED", "sign_in=RATE_LIMITED:30", True),
        ("BANNED", "sign_in=BANNED", False),
        ("OWNER_PROOF_STALE", "sign_in=OWNER_PROOF_STALE", True),
        ("ACCOUNT_IN_USE", "sign_in=ACCOUNT_IN_USE", True),
        ("NOT_ALLOWED", "sign_in=NOT_ALLOWED", False),
        ("TOO_MANY_DEVICES", "sign_in=TOO_MANY_DEVICES", False),
        ("BAD_PASSWORD", "sign_in=BAD_PASSWORD", True),
        ("OWNER_FILE_BROKEN", "sign_in=OWNER_FILE_BROKEN", True),
        ("OWNER_REFUSED", "sign_in=OWNER_REFUSED", True),
        ("NO_SAVED_LOGIN", "sign_in=NO_SAVED_LOGIN", True),
        ("OWNER_FILE_OLD", "sign_in=OWNER_FILE_OLD", True),
        ("OTHER_OWNER", "sign_in=OTHER_OWNER", True),
        ("CLASSIC_OFF", "sign_in=CLASSIC_OFF", False),
        ("CLIENT_TOO_OLD", "sign_in=CLIENT_TOO_OLD", False),
        ("UNAVAILABLE", "sign_in=UNAVAILABLE", True),
        ("NO_NETWORK", "sign_in=NO_NETWORK", True),
        ("NO_ADDRESS", "sign_in=NO_ADDRESS", True),
        ("CERTIFICATE", "sign_in=CERTIFICATE", False),
        ("CLOSED", "sign_in=CLOSED", True),
        ("LOST", "sign_in=LOST", True),
        ("PROTOCOL", "sign_in=PROTOCOL", True),
    ]
    for reason, word, retry in bnet_reasons:
        cases.append(
            CutCase(
                id=f"bnet_open_{reason.lower()}",
                phase="bnet_open",
                channel="bnet",
                kind="reason",
                stub_script=f"delay=20 {word}",
                expected_reason=reason,
                expected_title=XP_REASONS[reason][1],
                allow_retry=retry,
                runnable_today=True,
            )
        )
    return cases


def _realm_open_cases() -> list[CutCase]:
    return [
        CutCase(
            id="realm_open_hang",
            phase="realm_open",
            channel="realm",
            kind="hang",
            stub_script="delay=20 hang=realm limit=1200",
            expected_reason="NO_ANSWER",
            expected_title=XP_REASONS["NO_ANSWER"][1],
            allow_retry=True,
            runnable_today=True,
        ),
        CutCase(
            id="realm_open_unavailable",
            phase="realm_open",
            channel="realm",
            kind="reason",
            stub_script="delay=20 realm=UNAVAILABLE",
            expected_reason="UNAVAILABLE",
            expected_title=XP_REASONS["UNAVAILABLE"][1],
            allow_retry=True,
            runnable_today=True,
        ),
        CutCase(
            id="realm_open_closed",
            phase="realm_open",
            channel="realm",
            kind="reason",
            stub_script="delay=20 realm=CLOSED",
            expected_reason="CLOSED",
            expected_title=XP_REASONS["CLOSED"][1],
            allow_retry=True,
            runnable_today=True,
        ),
        CutCase(
            id="realm_open_lost",
            phase="realm_open",
            channel="realm",
            kind="reason",
            stub_script="delay=20 realm=LOST",
            expected_reason="LOST",
            expected_title=XP_REASONS["LOST"][1],
            allow_retry=True,
            runnable_today=True,
        ),
        CutCase(
            id="realm_open_protocol",
            phase="realm_open",
            channel="realm",
            kind="reason",
            stub_script="delay=20 realm=PROTOCOL",
            expected_reason="PROTOCOL",
            expected_title=XP_REASONS["PROTOCOL"][1],
            allow_retry=True,
            runnable_today=True,
        ),
        CutCase(
            id="realm_open_drop",
            phase="realm_open",
            channel="realm",
            kind="drop",
            stub_script="delay=20 drop_realm=0:LOST",
            expected_reason="LOST",
            expected_title=XP_REASONS["LOST"][1],
            allow_retry=True,
            runnable_today=True,
        ),
        CutCase(
            id="realm_open_bnet_drop",
            phase="realm_open",
            channel="bnet",
            kind="drop",
            stub_script="delay=20 drop_bnet=5:REVOKED",
            expected_reason="REVOKED",
            expected_title=XP_REASONS["REVOKED"][1],
            allow_retry=False,
            runnable_today=True,
        ),
    ]


def _lobby_and_game_cut_cases() -> list[CutCase]:
    wait_bnet = ("hooksb", "lobby")
    wait_all = ("hooks", "hooksb", "lobby")
    cases: list[CutCase] = [
        CutCase("char_list_drop_realm", "char_list", "realm", "drop", "delay=20 drop_realm=600:LOST", "LOST", XP_REASONS["LOST"][1], True, False, wait_bnet),
        CutCase("char_list_drop_bnet", "char_list", "bnet", "drop", "delay=20 drop_bnet=600:REVOKED", "REVOKED", XP_REASONS["REVOKED"][1], False, False, wait_bnet),
        CutCase("char_list_mcp07_warlock", "char_list", "realm", "reason", "delay=20 mcp07=0x7a", "NOT_ALLOWED", XP_REASONS["NOT_ALLOWED"][1], False, False, wait_bnet),
        CutCase("create_bad_name", "create_game", "realm", "reason", "delay=20 mcp03=0x1e", "NOT_ALLOWED", XP_REASONS["NOT_ALLOWED"][1], True, False, wait_bnet),
        CutCase("create_exists", "create_game", "realm", "reason", "delay=20 mcp03=0x1f", "NOT_ALLOWED", XP_REASONS["NOT_ALLOWED"][1], True, False, wait_bnet),
        CutCase("create_drop_realm", "create_game", "realm", "drop", "delay=20 drop_realm=800:CLOSED", "CLOSED", XP_REASONS["CLOSED"][1], True, False, wait_bnet),
        CutCase("create_drop_bnet", "create_game", "bnet", "drop", "delay=20 drop_bnet=800:LOST", "LOST", XP_REASONS["LOST"][1], True, False, wait_bnet),
        CutCase("join_no_such_game", "join_game", "realm", "reason", "delay=20 mcp04=0x2a", "GAME_OVER", XP_REASONS["GAME_OVER"][1], True, False, wait_bnet),
        CutCase("join_wrong_password", "join_game", "realm", "reason", "delay=20 mcp04=0x29", "NOT_ALLOWED", XP_REASONS["NOT_ALLOWED"][1], True, False, wait_bnet),
        CutCase("join_game_full", "join_game", "realm", "reason", "delay=20 mcp04=0x2b", "GAME_FULL", XP_REASONS["GAME_FULL"][1], True, False, wait_bnet),
        CutCase("join_drop_realm", "join_game", "realm", "drop", "delay=20 drop_realm=800:LOST", "LOST", XP_REASONS["LOST"][1], True, False, wait_bnet),
        CutCase("join_drop_bnet", "join_game", "bnet", "drop", "delay=20 drop_bnet=800:LOST", "LOST", XP_REASONS["LOST"][1], True, False, wait_bnet),
        CutCase("game_open_hang", "game_open", "game", "hang", "delay=20 hang=game limit=1500", "NO_ANSWER", XP_REASONS["NO_ANSWER"][1], True, False, wait_all),
    ]
    game_open_reasons = [
        "NO_ENDPOINT", "TICKET", "WARLOCK", "AREA", "MODS", "SEAT_PROOF",
        "GAME_FULL", "GAME_OVER", "REVOKED", "NEEDS_EXPANSION", "NOT_TRANSLATABLE",
        "TOO_SLOW", "PAGE", "PROTOCOL", "CLOSED", "LOST", "INTERNAL", "NO_NETWORK", "CERTIFICATE",
    ]
    for reason in game_open_reasons:
        cases.append(
            CutCase(
                id=f"game_open_{reason.lower()}",
                phase="game_open",
                channel="game",
                kind="reason",
                stub_script=f"delay=20 game={reason}",
                expected_reason=reason,
                expected_title=XP_REASONS[reason][1],
                allow_retry=reason not in ("CERTIFICATE", "WARLOCK", "AREA", "PAGE", "MODS", "REVOKED", "NEEDS_EXPANSION"),
                runnable_today=False,
                waits_for=wait_all,
            )
        )
    cases.extend([
        CutCase("game_wait_af00_drop_lost", "game_wait_af00", "game", "drop", "delay=20 drop_game=0:LOST", "LOST", XP_REASONS["LOST"][1], True, False, wait_all),
        CutCase("game_wait_af00_drop_closed", "game_wait_af00", "game", "drop", "delay=20 drop_game=0:CLOSED", "CLOSED", XP_REASONS["CLOSED"][1], True, False, wait_all),
        CutCase("game_loading_drop_lost", "game_loading", "game", "drop", "delay=20 drop_game=80:LOST", "LOST", XP_REASONS["LOST"][1], True, False, wait_all),
        CutCase("game_loading_drop_revoked", "game_loading", "game", "drop", "delay=20 drop_game=80:REVOKED", "REVOKED", XP_REASONS["REVOKED"][1], False, False, wait_all),
        CutCase("game_playing_drop_lost", "game_playing", "game", "drop", "delay=20 seconds=60 drop_game=2500:LOST", "LOST", XP_REASONS["LOST"][1], True, False, wait_all),
        CutCase("game_playing_drop_closed", "game_playing", "game", "drop", "delay=20 seconds=60 drop_game=2500:CLOSED", "CLOSED", XP_REASONS["CLOSED"][1], True, False, wait_all),
        CutCase("game_playing_drop_revoked", "game_playing", "game", "drop", "delay=20 seconds=60 drop_game=2500:REVOKED", "REVOKED", XP_REASONS["REVOKED"][1], False, False, wait_all),
        CutCase("game_playing_drop_game_over", "game_playing", "game", "drop", "delay=20 seconds=2", "GAME_OVER", XP_REASONS["GAME_OVER"][1], True, False, wait_all),
        CutCase("game_playing_drop_too_slow", "game_playing", "game", "drop", "delay=20 seconds=60 drop_game=2500:TOO_SLOW", "TOO_SLOW", XP_REASONS["TOO_SLOW"][1], True, False, wait_all),
        CutCase("game_playing_drop_not_translatable", "game_playing", "game", "drop", "delay=20 seconds=60 drop_game=2500:NOT_TRANSLATABLE", "NOT_TRANSLATABLE", XP_REASONS["NOT_TRANSLATABLE"][1], True, False, wait_all),
        CutCase("game_playing_stall_full", "game_playing", "game", "drop", "delay=20 seconds=60 stall=1", "LOST", XP_REASONS["LOST"][1], True, False, wait_all, notes="XP_E_FULL ends game"),
        CutCase("game_playing_bnet_drop_survives", "game_playing", "bnet", "drop", "delay=20 seconds=60 drop_bnet=2500:LOST", "NONE", "", True, False, wait_all, notes="BNET end must not end GAME"),
        CutCase("game_background_lost", "game_background", "game", "drop", "delay=20 seconds=60", "LOST", XP_REASONS["LOST"][1], True, False, wait_all, notes="xp_notify(bg) + drop_game + xp_notify(fg)"),
        CutCase("game_leaving_drop_no_hang", "game_leaving", "game", "drop", "delay=20 seconds=60", "CLOSED", XP_REASONS["CLOSED"][1], True, False, wait_all, notes="drop during 0x69 leave must not hang 10s"),
    ])
    return cases


def all_cut_cases() -> list[CutCase]:
    return _bnet_open_cases() + _realm_open_cases() + _lobby_and_game_cut_cases()


def broken_frame_cases() -> list[BrokenFrameCase]:
    """Malformed game frames injected via xp_stub_receive(XP_CHANNEL_GAME, ...) while playing."""
    return [
        BrokenFrameCase("bf_truncated_01", "Truncated 0x01 GameFlags (2 bytes instead of 8)", "0100"),
        BrokenFrameCase("bf_trailing_8f", "0x8F Pong with extra trailing byte (34 bytes instead of 33)", "8f" + "00" * 33),
        BrokenFrameCase("bf_second_af00", "Second AF 00 in running game (must fault, not reset page6)", "af00"),
        BrokenFrameCase("bf_af01_compressed", "AF 01 compressed mode forbidden on realm", "af01"),
        BrokenFrameCase("bf_opcode_2b", "0x2B stash tab opcode forbidden on realm", "2b" + "00" * 15),
        BrokenFrameCase("bf_opcode_b3", "0xB3 save write opcode forbidden on realm", "b301000000000000"),
        BrokenFrameCase("bf_opcode_ae", "0xAE warden opcode forbidden on realm", "ae0000"),
        BrokenFrameCase("bf_opcode_b5", "Opcode >= 0xB5 out of 1.14d table", "b50000"),
        BrokenFrameCase("bf_opcode_ff", "Opcode 0xFF invalid on game channel", "ff000000"),
        BrokenFrameCase("bf_ec_short_header", "0xEC shorter than 5-byte header", "ec0600"),
        BrokenFrameCase("bf_ec_wrong_channel", "0xEC channel 7 instead of XP_PAGES_CHANNEL (6)", "ec070002000000"),
        BrokenFrameCase("bf_ec_payload_over_224", "0xEC payload size 225 (> 224 max)", "ec0600e100" + "00" * 225),
        BrokenFrameCase("bf_ec_length_mismatch", "0xEC header states 16 bytes but frame has 2", "ec060010000102"),
        BrokenFrameCase("bf_26_unterminated", "0x26 Chat without two NUL-terminated strings", "2601000200000000000041424344"),
        BrokenFrameCase("bf_5b_single_nul", "0x5B PlayerJoined missing second NUL terminator", "5b24000100000000414243000000000000000000000000000100ffff0000000000004142"),
        BrokenFrameCase("bf_9c_mismatch", "0x9C ItemAction length byte mismatch", "9c0020010000000000"),
        BrokenFrameCase("bf_9c_over_252", "0x9C ItemAction length 253 (> 252 max)", "9c00fd" + "00" * 250),
        BrokenFrameCase("bf_9d_too_short", "0x9D ItemActionOwned shorter than minimum", "9d00080102030405"),
    ]


def phase_summary() -> dict:
    cuts = all_cut_cases()
    runnable = [c for c in cuts if c.runnable_today]
    waiting = [c for c in cuts if not c.runnable_today]
    frames = broken_frame_cases()
    by_phase: dict[str, dict[str, int]] = {}
    for c in cuts:
        entry = by_phase.setdefault(c.phase, {"total": 0, "runnable_today": 0, "waiting": 0})
        entry["total"] += 1
        if c.runnable_today:
            entry["runnable_today"] += 1
        else:
            entry["waiting"] += 1
    return {
        "cut_cases_total": len(cuts),
        "cut_cases_runnable_today": len(runnable),
        "cut_cases_waiting": len(waiting),
        "broken_frame_cases": len(frames),
        "by_phase": by_phase,
    }


if __name__ == "__main__":
    import json
    print(json.dumps(phase_summary(), indent=2))
