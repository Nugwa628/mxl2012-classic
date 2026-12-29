#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Evidence-based ASAN/UBSAN log classifier using git blame (a) and an offline 60s baseline (b)."""

from __future__ import annotations

import argparse
import json
import pathlib
import re
import subprocess
from collections import Counter
from typing import Callable

DEFAULT_BASELINE_COMMIT = "a33ad3943"

# The three known AddressSanitizer sites: (function, file, line, error); git blame must say that the line is old.
KNOWN_ASAN_SITES: frozenset[tuple[str, str, int, str]] = frozenset({
    ("D2Win::Src::D2Comp::AllocTxtEverythingItems", "Source/D2Win/Src/D2Comp.cpp", 4124, "global-buffer-overflow"),
    ("D2Win::Src::D2WinFont::sDrawWideString", "Source/D2Win/Src/D2WinFont.cpp", 404, "stack-buffer-overflow"),
    ("D2Win::Src::D2WinFont::sDrawWideStringWithDrawMode", "Source/D2Win/Src/D2WinFont.cpp", 467, "stack-buffer-overflow"),
})

# Old function-pointer casts that only the realm's path reaches, with their whole message; git blame must say that the line is old.
REALM_PATH_UPSTREAM_CASTS: frozenset[tuple[str, int, str]] = frozenset({
    (
        "Source/Bnclient/BNNews.cpp",
        164,
        "call to function D2Multi::ChatDlg::EnqueueClearMessage() through pointer to incorrect function type 'void (*)()'",
    ),
    (
        "Source/D2Launch/Src/CharSel.cpp",
        1681,
        "call to function Bnclient::BnSend::BnetLoadAndReturn() through pointer to incorrect function type 'void *(*)()'",
    ),
    (
        "Source/D2Launch/Src/MainMenus.cpp",
        7753,
        "call to function Bnclient::BnSend::SendQueryRealms2() through pointer to incorrect function type 'void *(*)(int)'",
    ),
    (
        "Source/D2MCPClient/Src/ToMCP.cpp",
        813,
        "call to function D2MCPClient::McpConnect::ReceiveJoinGame(MCPPacketSrv0x04*, unsigned int) through pointer to incorrect function type 'int (*)(char *, unsigned int)'",
    ),
    (
        "Source/D2MCPClient/Src/ToMCP.cpp",
        858,
        "call to function D2MCPClient::McpConnect::IncomingSetD2GSJoinResultAndSignal(char*) through pointer to incorrect function type 'int (*)(char *, unsigned int)'",
    ),
    (
        "Source/D2Multi/Src/ComCallback.cpp",
        1013,
        "call to function Bnclient::DequeueMessage(int*, void*) through pointer to incorrect function type 'int (*)(int *, void *)'",
    ),
})

# Our own file's known draw callback, which has the type that D2WinMain wants of every control.
OURS_KNOWN_CASTS: frozenset[tuple[str, int, str]] = frozenset({
    (
        "Source/D2Launch/Src/RealmScreens.cpp",
        477,
        "call to function D2Win::Src::D2WinImage::Draw(D2WinImage*) through pointer to incorrect function type 'int (*)(D2ControlStrc *)'",
    ),
})

# Exact nine audited upstream sites traced in the c230be5e2 rehearsal; valid ONLY while git blame says the line is old.
AUDITED_OLD_SITES: frozenset[tuple[str, int, str]] = frozenset({
    (
        "Source/Bnclient/net_sid.cpp",
        115,
        "shift exponent 32 is too large for 32-bit type 'int'",
    ),
    (
        "Source/D2CMP/Src/LRUCache.cpp",
        229,
        "call to function D2CMP::SpriteCacheLRURemoveCacheEntryCallback(D2LRUCacheNodeStrc*) through pointer to incorrect function type 'void (*)(void *)'",
    ),
    (
        "Source/D2CMP/Src/SpriteCache.cpp",
        1112,
        "call to function D2CMP::SRC::SpriteCache::ReleaseHashEntry(D2GfxHashEntryStrc*) through pointer to incorrect function type 'void (*)(void *)'",
    ),
    (
        "Source/D2Win/Src/D2Comp.cpp",
        4124,
        "index 255 out of bounds for type 'D2CompCharacterCompositeItemStrc[255]'",
    ),
    (
        "Source/D2Win/Src/D2WinButton.cpp",
        420,
        "call to function D2Multi::OOGUtilities::MCPPrepareGameCreatePacket(D2ControlStrc*) through pointer to incorrect function type 'int (*)(D2ControlMsg *)'",
    ),
    (
        "Source/D2Win/Src/D2WinEditBox.cpp",
        922,
        "call to function D2Multi::OOGUtilities::SendPasswordPacket(unsigned int, unsigned int, char*) through pointer to incorrect function type 'int (*)(D2WinEditBox *, int, char *)'",
    ),
    (
        "Source/D2Win/Src/D2WinMain.cpp",
        699,
        "call to function D2Win::Src::D2WinImage::Draw(D2WinImage*) through pointer to incorrect function type 'int (*)(D2ControlStrc *)'",
    ),
    (
        "Source/D2Win/Src/D2WinMain.cpp",
        1353,
        "call to function D2Multi::OOGUtilities::JoinOrCreateGame(unsigned int) through pointer to incorrect function type 'int (*)(int)'",
    ),
    (
        "Source/StormMac/Win32Posix/KernelThreads.cpp",
        73,
        "call to function D2MCPClient::McpConnect::ThreadHandler() through pointer to incorrect function type 'unsigned int (*)(void *)'",
    ),
})

REALM_TABLES_ERROR_RE = re.compile(r"(?:Realm: tables:|a game without all of the engine's tables)")
# scmd.halt: a halt of the engine that HostMessages caught. The connection ends well, but the engine wanted to stop.
CRASH_OR_ASSERT_RE = re.compile(r"\[CRASH\]|\[HALT\]|\bscmd\.halt\b|Assertion .* failed", re.I)
CHECKER_LINE_RE = re.compile(r"runtime error:|(?:Address|Leak|UndefinedBehavior)Sanitizer|==ABORTING")
UBSAN_LINE_RE = re.compile(r"^(?P<path>.+?):(?P<line>\d+):(?P<col>\d+):\s+runtime error:\s+(?P<msg>.+)$")
ASAN_ERROR_RE = re.compile(r"ERROR:\s+AddressSanitizer:\s+(?P<kind>.+)$")
ASAN_FRAME0_RE = re.compile(r"#0\s+0x[0-9a-fA-F]+\s+in\s+(?P<func>[^(]+)\([^)]*\)\s+(?P<path>\S+?):(?P<line>\d+)(?::\d+)?")

BlameFn = Callable[[str, int], tuple[bool, str | None]]


def normalize_repo_path(raw_path: str) -> str:
    p = raw_path.strip().replace("\\", "/")
    for marker in ("Source/", "xplay/"):
        idx = p.find(marker)
        if idx >= 0:
            return p[idx:]
    if p.startswith("./"):
        p = p[2:]
    return p


def make_git_blame_checker(
    repo_dir: pathlib.Path,
    built_commit: str = "HEAD",
    baseline_commit: str = DEFAULT_BASELINE_COMMIT,
) -> BlameFn:
    """Returns a cached (rel_path, line) -> (in_baseline, blame_sha) checker using git blame + merge-base."""
    blame_cache: dict[tuple[str, int], tuple[bool, str | None]] = {}
    anc_cache: dict[str, bool] = {}
    repo_str = str(repo_dir)

    def _is_ancestor(sha: str) -> bool:
        if sha in anc_cache:
            return anc_cache[sha]
        proc = subprocess.run(
            ["git", "-C", repo_str, "merge-base", "--is-ancestor", sha, baseline_commit],
            capture_output=True,
            text=True,
        )
        ok = proc.returncode == 0
        anc_cache[sha] = ok
        return ok

    def _check(rel_path: str, line: int) -> tuple[bool, str | None]:
        key = (rel_path, line)
        if key in blame_cache:
            return blame_cache[key]
        if line <= 0:
            blame_cache[key] = (False, None)
            return False, None
        proc = subprocess.run(
            ["git", "-C", repo_str, "blame", "-L", f"{line},{line}", "--porcelain", built_commit, "--", rel_path],
            capture_output=True,
            text=True,
        )
        if proc.returncode != 0 or not proc.stdout:
            blame_cache[key] = (False, None)
            return False, None
        first = proc.stdout.splitlines()[0].split()
        sha = first[0] if first else ""
        if len(sha) != 40 or set(sha) == {"0"}:
            blame_cache[key] = (False, None)
            return False, None
        in_base = _is_ancestor(sha)
        blame_cache[key] = (in_base, sha)
        return in_base, sha

    return _check


def extract_ubsan_sites(log_text: str) -> dict[tuple[str, int, str], int]:
    """Counts unique (rel_path, line, msg) undefined-behaviour sites in a log."""
    counts: Counter[tuple[str, int, str]] = Counter()
    for raw in log_text.splitlines():
        m = UBSAN_LINE_RE.match(raw.strip())
        if not m:
            continue
        rel = normalize_repo_path(m.group("path"))
        line = int(m.group("line"))
        msg = m.group("msg").strip()
        counts[(rel, line, msg)] += 1
    return dict(counts)


def save_offline_baseline(
    out_path: pathlib.Path,
    *,
    built_commit: str,
    baseline_commit: str,
    log_text: str,
    meta: dict | None = None,
) -> dict:
    sites_map = extract_ubsan_sites(log_text)
    sites = [
        {"file": f, "line": ln, "kind": msg, "count": cnt}
        for (f, ln, msg), cnt in sorted(sites_map.items())
    ]
    payload = {
        "built_commit": built_commit,
        "baseline_commit": baseline_commit,
        "site_count": len(sites),
        "sites": sites,
        "meta": meta or {},
    }
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(payload, indent=2), encoding="utf-8")
    return payload


def load_offline_baseline(path: pathlib.Path) -> set[tuple[str, int, str]]:
    data = json.loads(path.read_text(encoding="utf-8"))
    sites = {(s["file"], int(s["line"]), s["kind"]) for s in data.get("sites", [])}
    if not sites:
        raise ValueError(f"{path} holds no site: the checker did not report, or this is no offline record")
    return sites


def classify_sanitizer_log(
    log_text: str,
    *,
    repo_dir: pathlib.Path | None = None,
    built_commit: str = "HEAD",
    baseline_commit: str = DEFAULT_BASELINE_COMMIT,
    offline_sites: set[tuple[str, int, str]] | None = None,
    blame_fn: BlameFn | None = None,
) -> dict:
    """Classifies all tables/crash/ASAN/UBSAN reports under the evidence-based (a)+(b) rule."""
    if blame_fn is None:
        if repo_dir is not None:
            blame_fn = make_git_blame_checker(repo_dir, built_commit=built_commit, baseline_commit=baseline_commit)
        else:
            blame_fn = lambda _f, _l: (False, None)
    offline_set = offline_sites or set()

    ubsan_counts: Counter[tuple[str, int, str]] = Counter()
    asan_counts: Counter[tuple[str, str, int, str]] = Counter()
    table_lines: list[str] = []
    crash_lines: list[str] = []
    unmatched_lines: list[str] = []
    summaries_due = {"AddressSanitizer": 0, "UndefinedBehaviorSanitizer": 0}

    lines = log_text.splitlines()
    for i, raw in enumerate(lines):
        line = raw.strip()
        if not line:
            continue
        if REALM_TABLES_ERROR_RE.search(line):
            table_lines.append(line)
            continue
        if CRASH_OR_ASSERT_RE.search(line):
            crash_lines.append(line)
            continue
        m_ub = UBSAN_LINE_RE.match(line)
        if m_ub:
            rel = normalize_repo_path(m_ub.group("path"))
            ubsan_counts[(rel, int(m_ub.group("line")), m_ub.group("msg").strip())] += 1
            summaries_due["UndefinedBehaviorSanitizer"] += 1
            continue
        m_as = ASAN_ERROR_RE.search(line)
        if m_as:
            err_kind = m_as.group("kind").split(" on address ")[0].strip()
            func, rel, lineno = "<unknown>", "<unknown>", 0
            summaries_due["AddressSanitizer"] += 1
            for nxt in lines[i + 1 : i + 10]:
                if ASAN_ERROR_RE.search(nxt):
                    break
                mf = ASAN_FRAME0_RE.search(nxt)
                if mf:
                    func = mf.group("func").strip()
                    rel = normalize_repo_path(mf.group("path"))
                    lineno = int(mf.group("line"))
                    break
            asan_counts[(func, rel, lineno, err_kind)] += 1
            continue
        m_sum = re.match(r"SUMMARY: (\w+Sanitizer):", line)
        if m_sum and summaries_due.get(m_sum.group(1), 0) > 0:
            summaries_due[m_sum.group(1)] -= 1
        elif CHECKER_LINE_RE.search(line):
            unmatched_lines.append(line)

    known: list[dict] = []
    known_realm_casts: list[dict] = []
    known_ours_casts: list[dict] = []
    audited: list[dict] = []
    known_asan: list[dict] = []
    to_look_at: list[dict] = []

    for txt in table_lines:
        to_look_at.append({
            "category": "tables",
            "file": None,
            "line": None,
            "kind": txt,
            "count": 1,
            "in_baseline": None,
            "seen_offline": None,
            "blame_sha": None,
            "reason": "realm_tables_failure",
        })

    for txt in crash_lines:
        to_look_at.append({
            "category": "crash",
            "file": None,
            "line": None,
            "kind": txt,
            "count": 1,
            "in_baseline": None,
            "seen_offline": None,
            "blame_sha": None,
            "reason": "crash_or_assertion",
        })

    for txt in unmatched_lines:
        to_look_at.append({
            "category": "checker",
            "file": None,
            "line": None,
            "kind": txt,
            "count": 1,
            "in_baseline": False,
            "seen_offline": False,
            "blame_sha": None,
            "reason": "unmatched_checker_line",
        })

    # AddressSanitizer: only the three exact sites, with their own error and on an old line; never excused by (a)+(b).
    for (func, rel, lineno, err_kind), cnt in sorted(asan_counts.items()):
        in_base, sha = blame_fn(rel, lineno) if rel != "<unknown>" else (False, None)
        if (func, rel, lineno, err_kind) in KNOWN_ASAN_SITES and in_base:
            known_asan.append({
                "function": func,
                "file": rel,
                "line": lineno,
                "kind": err_kind,
                "count": cnt,
            })
        else:
            to_look_at.append({
                "category": "asan",
                "function": func,
                "file": rel,
                "line": lineno,
                "kind": f"AddressSanitizer: {err_kind}",
                "count": cnt,
                "in_baseline": in_base,
                "seen_offline": False,
                "blame_sha": sha[:9] if sha else None,
                "reason": "asan_not_in_three_known_sites",
            })

    # UndefinedBehaviorSanitizer: proven known iff (a) old in baseline AND (b) seen offline,
    # OR exact old realm-only function-pointer cast, OR our own RealmScreens draw call.
    for (rel, lineno, msg), cnt in sorted(ubsan_counts.items()):
        in_base, sha = blame_fn(rel, lineno)
        seen_off = (rel, lineno, msg) in offline_set
        sha_short = sha[:9] if sha else None
        entry = {
            "category": "ubsan",
            "file": rel,
            "line": lineno,
            "kind": msg,
            "count": cnt,
            "in_baseline": in_base,
            "seen_offline": seen_off,
            "blame_sha": sha_short,
        }
        if in_base and seen_off:
            known.append(entry)
            continue
        if (rel, lineno, msg) in OURS_KNOWN_CASTS:
            known_ours_casts.append(entry)
            continue
        if (rel, lineno, msg) in REALM_PATH_UPSTREAM_CASTS and in_base:
            known_realm_casts.append(entry)
            continue
        if (rel, lineno, msg) in AUDITED_OLD_SITES and in_base:
            audited.append(entry)
            continue
        if not in_base and not seen_off:
            entry["reason"] = "new_line_and_not_seen_offline"
        elif not in_base:
            entry["reason"] = "new_line_not_in_baseline"
        else:
            entry["reason"] = "old_line_not_seen_offline"
        to_look_at.append(entry)

    return {
        "ok": len(to_look_at) == 0,
        "built_commit": built_commit,
        "baseline_commit": baseline_commit,
        "offline_site_count": len(offline_set),
        "known_count": len(known),
        "known_realm_casts_count": len(known_realm_casts),
        "known_ours_casts_count": len(known_ours_casts),
        "audited_count": len(audited),
        "known_asan_count": len(known_asan),
        "to_look_at_count": len(to_look_at),
        "known": known,
        "known_realm_casts": known_realm_casts,
        "known_ours_casts": known_ours_casts,
        "audited": audited,
        "known_asan": known_asan,
        "to_look_at": to_look_at,
    }


def format_to_look_at(items: list[dict]) -> list[str]:
    out: list[str] = []
    for it in items:
        loc = f"{it['file']}:{it['line']}" if it.get("file") else it.get("category", "err")
        out.append(
            f"{loc} [{it['category']}] (n={it['count']}, old={it['in_baseline']}, offline={it['seen_offline']}, {it['reason']}): {it['kind']}"
        )
    return out


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Classify ASAN/UBSAN log using git blame (a) and offline baseline (b).")
    ap.add_argument("--log", type=pathlib.Path, required=True)
    ap.add_argument("--repo", type=pathlib.Path, required=True)
    ap.add_argument("--built-commit", default="HEAD")
    ap.add_argument("--baseline-commit", default=DEFAULT_BASELINE_COMMIT)
    ap.add_argument("--offline-ubsan", type=pathlib.Path, default=None)
    ns = ap.parse_args(argv)
    offline_sites = load_offline_baseline(ns.offline_ubsan) if ns.offline_ubsan else set()
    rep = classify_sanitizer_log(
        ns.log.read_text(encoding="utf-8", errors="replace"),
        repo_dir=ns.repo,
        built_commit=ns.built_commit,
        baseline_commit=ns.baseline_commit,
        offline_sites=offline_sites,
    )
    print(json.dumps(rep, indent=2))
    return 0 if rep["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
