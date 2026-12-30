#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Signs Windows .exe/.dll files as Wyrd (Azure Artifact Signing) and verifies them.

The signing tools (artifact_signing.py, sign_launcher.py) and the account file live outside this repository.
"""
import argparse
import hashlib
import json
import os
import shlex
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

FACTS = ("signer", "issuer", "timestamp", "timestampValid", "chainValid")


class SignError(Exception):
    pass


def load_tools(folder):
    missing = [n for n in ("artifact_signing.py", "sign_launcher.py") if not (folder / n).is_file()]
    if missing:
        raise SignError(f"signing tools dir has no {', '.join(missing)}")
    sys.dont_write_bytecode = True
    sys.path.insert(0, str(folder.resolve()))
    import artifact_signing
    import sign_launcher
    return artifact_signing, sign_launcher


def prepare(tools, account_json):
    """(command template, environment with the token); nothing of the account or token is printed."""
    signer = tools.default_signer()
    try:
        account = tools.load_account(account_json)
    except Exception as e:
        raise SignError(f"cannot load the signing account file ({type(e).__name__})") from None
    problems = tools.check(account, signer=signer)
    if problems:
        raise SignError("signing check failed: " + "; ".join(problems))
    env = dict(os.environ)
    if signer == "jsign":
        env[tools.TOKEN_ENV] = tools.access_token(account)
    return tools.sign_command(account, signer), env


def verify(tools, path):
    facts = tools.verify(path, signer=tools.default_signer())
    problems = list(tools.problems_of(facts))
    if facts.get("exit") != 0:
        problems.append(f"verification tool exit {facts.get('exit')}")
    return facts, problems


def record(name, path, facts, problems, unsigned=None, same=None):
    data = path.read_bytes()
    return {
        "name": name,
        "size": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "unsignedSize": None if unsigned is None else len(unsigned),
        "unsignedSha256": None if unsigned is None else hashlib.sha256(unsigned).hexdigest(),
        "same_program": same,
        "osslsigncode_exit": facts.get("exit"),
        **{k: facts.get(k) for k in FACTS},
        "problems": problems,
    }


def sign_one(tools, launcher, command, env, source, staged):
    unsigned = source.read_bytes()
    shutil.copyfile(source, staged)
    os.chmod(staged, 0o755)
    argv = [part.replace("{file}", str(staged)) for part in shlex.split(command, posix=os.name != "nt")]
    if os.name == "nt":
        argv = [part.strip('"') for part in argv]
    r = subprocess.run(argv, env=env, capture_output=True, text=True, errors="replace")
    if r.returncode:
        output = f"{r.stdout}\n{r.stderr}"
        token = env.get(tools.TOKEN_ENV)
        if token:
            output = output.replace(token, "***")
        raise SignError(f"signing {source.name} failed (exit {r.returncode}): {output.strip()[-600:]}")
    facts, problems = verify(tools, staged)
    same = bool(launcher.same_program(unsigned, staged.read_bytes()))
    if not same:
        problems.append("the signed file is not the same program as the unsigned one")
    if problems:
        raise SignError(f"verification of {source.name} failed: {'; '.join(problems)}")
    return record(source.name, staged, facts, problems, unsigned, same)


def sign_all(tools, launcher, args):
    command, env = prepare(tools, args.account_json)
    if args.out_dir:
        args.out_dir.mkdir(parents=True, exist_ok=True)
    records, staged_files, folders = [], [], []
    try:
        for source in args.files:
            parent = args.out_dir or source.parent
            folder = Path(tempfile.mkdtemp(prefix=".sign-", dir=parent.resolve()))
            folders.append(folder)
            staged = folder / source.name
            records.append(sign_one(tools, launcher, command, env, source, staged))
            staged_files.append((staged, parent / source.name))
        # Nothing is replaced until every file has signed and verified.
        for staged, target in staged_files:
            os.replace(staged, target)
    finally:
        for folder in folders:
            shutil.rmtree(folder, ignore_errors=True)
    return records


def verify_all(tools, args):
    records = []
    for source in args.files:
        facts, problems = verify(tools, source.resolve())
        records.append(record(source.name, source, facts, problems))
    return records


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--signing-tools-dir", type=Path, default=os.environ.get("WYRD_SIGNING_TOOLS_DIR"))
    ap.add_argument("--account-json", type=Path, default=os.environ.get("WYRD_SIGNING_ACCOUNT_JSON"))
    ap.add_argument("--out-dir", type=Path)
    ap.add_argument("--receipt", type=Path)
    ap.add_argument("--verify-only", action="store_true")
    ap.add_argument("files", type=Path, nargs="+")
    args = ap.parse_args(argv)
    try:
        if not args.signing_tools_dir:
            raise SignError("set --signing-tools-dir or WYRD_SIGNING_TOOLS_DIR")
        for f in args.files:
            if not f.is_file() or f.suffix.lower() not in (".exe", ".dll"):
                raise SignError(f"{f.name}: not an existing .exe or .dll file")
        if args.out_dir and len({f.name.lower() for f in args.files}) != len(args.files):
            raise SignError("two files share a name; they would overwrite each other in --out-dir")
        if not args.verify_only and not (args.account_json and args.account_json.is_file()):
            raise SignError("set --account-json or WYRD_SIGNING_ACCOUNT_JSON to an existing file")
        tools, launcher = load_tools(args.signing_tools_dir)
        try:
            records = verify_all(tools, args) if args.verify_only else sign_all(tools, launcher, args)
        except tools.SigningError as e:
            raise SignError(str(e)) from None
        if args.receipt:
            args.receipt.parent.mkdir(parents=True, exist_ok=True)
            args.receipt.write_text(json.dumps(records, indent=2) + "\n", encoding="utf-8")
    except (SignError, OSError) as e:
        print(f"sign-windows-wyrd: {e}", file=sys.stderr)
        return 1
    failed = False
    for r in records:
        if r["problems"]:
            failed = True
            print(f"sign-windows-wyrd: {r['name']}: {'; '.join(r['problems'])}", file=sys.stderr)
        else:
            print(f"sign-windows-wyrd: {r['name']}: {'verified' if args.verify_only else 'signed'}, "
                  f"signer {r['signer']}, timestamp {r['timestamp']}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
