#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Offline tests of tools/gen-classic-feeds.py."""
import contextlib
import hashlib
import importlib.util
import io
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True
SPEC = importlib.util.spec_from_file_location("gen_classic_feeds", Path(__file__).with_name("gen-classic-feeds.py"))
gen = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(gen)

VERSION = "classic-beta-1.0.0"
HOST = "realm.example.com:6112"
CLIENT, PROTO, TRUST, CERT = "a" * 40, "b" * 40, "c" * 64, "d" * 64
MPQS = ["d2char.mpq", "d2data.mpq", "d2exp.mpq", "d2music.mpq",
        "d2sfx.mpq", "d2speech.mpq", "d2xmusic.mpq", "d2xtalk.mpq"]
PATCH_SHA = "5a9da6ea9aa0cf229a011407a1ece89f56652fb7079c4328ffb4e6b7696b1f9b"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def make_zip(path, members, modes=None):
    with zipfile.ZipFile(path, "w") as zf:
        for name, data in members.items():
            info = zipfile.ZipInfo("placeholder")
            info.filename = info.orig_filename = name
            info.external_attr = (modes or {}).get(name, stat.S_IFREG | 0o644) << 16
            zf.writestr(info, data)
    return path


class Base(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.dir = Path(temp.name)
        self.out = self.dir / "out"
        self.windows = make_zip(self.dir / "w.zip", {"mxl2012-pocket.exe": b"MZwin", "SDL3.dll": b"MZsdl"})
        self.linux = make_zip(self.dir / "l.zip", {"diablo2": b"\x7fELF", "libSDL3.so.0": b"so", "helper": b"#!"},
                              {"helper": stat.S_IFREG | 0o755})
        self.apk = make_zip(self.dir / "a.apk", {"AndroidManifest.xml": b"x", "lib/x86_64/libmain.so": b"1",
                                                 "lib/arm64-v8a/libmain.so": b"2"})

    def run_gen(self, *extra, windows=True, linux=True, apk=True, overrides=True):
        argv = ["--version", VERSION, "--out-dir", str(self.out), "--client-rev", CLIENT,
                "--d2-proto-rev", PROTO, "--realm-trust", TRUST, "--realm-host", HOST, "--published-at", "2026-12-30T12:00:00Z"]
        if windows:
            argv += ["--windows-zip", str(self.windows)]
        if linux:
            argv += ["--linux-zip", str(self.linux)]
        if apk:
            argv += ["--android-apk", str(self.apk)]
            if overrides:
                argv += ["--android-version-code", "2", "--android-version-name", "1.0.0-beta.1",
                         "--android-signing-cert-sha256", CERT]
        err = io.StringIO()
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
            code = gen.main(argv + list(extra))
        return code, err.getvalue()

    def load(self, relative):
        return json.loads((self.out / relative).read_bytes())

    def manifest(self):
        return self.load(f"classic/releases/{VERSION}/manifest.json")


class Generation(Base):
    def test_manifest_and_feeds(self):
        code, err = self.run_gen("--copy-artifacts")
        self.assertEqual(code, 0, err)
        manifest = self.manifest()
        notes = f"https://github.com/Nugwa628/mxl2012-classic/releases/tag/{VERSION}"
        patch = {"id": "median-v005", "filename": "Patch_D2.mpq", "path": "classic/patches/median-v005/Patch_D2.mpq",
                 "size": 168375551, "sha256": PATCH_SHA}
        self.assertEqual({k: v for k, v in manifest.items() if k != "platforms"}, {
            "schemaVersion": 1, "product": "median-xl-2012-classic", "name": "Median XL 2012 Classic (1.14d)",
            "version": VERSION, "tag": VERSION, "publishedAt": "2026-12-30T12:00:00Z",
            "sourceUrl": "https://github.com/Nugwa628/mxl2012-classic", "releaseNotesUrl": notes,
            "revisions": {"client": CLIENT, "d2Proto": PROTO},
            "realm": {"host": HOST, "trustSha256": TRUST},
            "requiredBaseMpqs": MPQS, "patch": patch})
        base = f"classic/releases/{VERSION}/mxl2012-classic-{VERSION}-"
        self.assertEqual(sorted(manifest["platforms"]), ["android-universal", "linux-x64", "windows-x64"])
        self.assertEqual(manifest["platforms"]["linux-x64"], {
            "archivePath": base + "linux-x64.zip", "size": self.linux.stat().st_size,
            "sha256": sha(self.linux.read_bytes()), "exe": "diablo2", "files": [
                {"path": "diablo2", "size": 4, "sha256": sha(b"\x7fELF"), "executable": True},
                {"path": "helper", "size": 2, "sha256": sha(b"#!"), "executable": True},
                {"path": "libSDL3.so.0", "size": 2, "sha256": sha(b"so")}]})
        windows = manifest["platforms"]["windows-x64"]
        self.assertEqual(windows["exe"], "mxl2012-pocket.exe")
        self.assertEqual(windows["files"], [
            {"path": "SDL3.dll", "size": 5, "sha256": sha(b"MZsdl")},
            {"path": "mxl2012-pocket.exe", "size": 5, "sha256": sha(b"MZwin")}])
        apk_sha, apk_size = sha(self.apk.read_bytes()), self.apk.stat().st_size
        self.assertEqual(manifest["platforms"]["android-universal"], {
            "versionCode": 2, "versionName": "1.0.0-beta.1", "apkPath": base + "android.apk", "size": apk_size,
            "sha256": apk_sha, "abis": ["arm64-v8a", "x86_64"], "signingCertSha256": CERT})
        manifest_sha = sha((self.out / f"classic/releases/{VERSION}/manifest.json").read_bytes())
        for channel in ("stable", "test"):
            self.assertEqual(self.load(f"classic/channels/{channel}.json"), {
                "schemaVersion": 1, "product": "median-xl-2012-classic", "channel": channel, "version": VERSION,
                "publishedAt": "2026-12-30T12:00:00Z", "manifest": f"classic/releases/{VERSION}/manifest.json",
                "manifestSha256": manifest_sha, "releaseNotesUrl": notes, "patch": patch,
                "android": {"versionCode": 2, "versionName": "1.0.0-beta.1", "path": base + "android.apk",
                            "size": apk_size, "sha256": apk_sha, "downloadPageUrl": notes}})
        sums = (self.out / f"classic/releases/{VERSION}/SHA256SUMS.txt").read_text()
        for platform, source in (("windows-x64.zip", self.windows), ("linux-x64.zip", self.linux),
                                 ("android.apk", self.apk)):
            self.assertEqual((self.out / (base + platform)).read_bytes(), source.read_bytes())
            self.assertIn(f"{sha(source.read_bytes())}  mxl2012-classic-{VERSION}-{platform}\n", sums)
        self.assertIn(f"{manifest_sha}  manifest.json\n", sums)

    def test_one_channel_without_android_or_copies(self):
        code, err = self.run_gen("--channels", "test", apk=False)
        self.assertEqual(code, 0, err)
        self.assertFalse((self.out / "classic/channels/stable.json").exists())
        self.assertNotIn("android", self.load("classic/channels/test.json"))
        self.assertEqual(list(self.out.rglob("*.zip")), [])

    def test_macos_slots(self):
        arm = make_zip(self.dir / "ma.zip", {"mxl2012-pocket": b"m1"})
        x64 = make_zip(self.dir / "mx.zip", {"diablo2": b"m2"})
        code, err = self.run_gen("--macos-arm64-zip", str(arm), "--macos-x64-zip", str(x64))
        self.assertEqual(code, 0, err)
        platforms = self.manifest()["platforms"]
        self.assertEqual(platforms["macos-arm64"]["exe"], "mxl2012-pocket")
        self.assertEqual(platforms["macos-x64"]["exe"], "diablo2")
        self.assertTrue(platforms["macos-x64"]["files"][0]["executable"])
        self.assertTrue(platforms["macos-arm64"]["archivePath"].endswith("-macos-arm64.zip"))
        self.assertEqual(self.run_gen()[0], 0)
        self.assertFalse({"macos-arm64", "macos-x64"} & set(self.manifest()["platforms"]))

    def test_android_metadata_from_sdk_tools(self):
        tools = self.dir / "sdk/build-tools/35.0.0"
        tools.mkdir(parents=True)
        (tools / "aapt2").write_text("#!/bin/sh\necho \"package: name='a.b' versionCode='7' versionName='3.2.1'\"\n")
        (tools / "apksigner").write_text(f"#!/bin/sh\necho 'Signer #1 certificate SHA-256 digest: {CERT}'\n")
        for tool in tools.iterdir():
            tool.chmod(0o755)
        with mock.patch.dict(os.environ, {"ANDROID_SDK_ROOT": str(self.dir / "sdk")}):
            code, err = self.run_gen(overrides=False)
        self.assertEqual(code, 0, err)
        android = self.manifest()["platforms"]["android-universal"]
        self.assertEqual((android["versionCode"], android["versionName"], android["signingCertSha256"]),
                         (7, "3.2.1", CERT))

    def test_android_metadata_without_tools_fails(self):
        with mock.patch.dict(os.environ, {"PATH": str(self.dir), "ANDROID_SDK_ROOT": ""}):
            code, err = self.run_gen(overrides=False)
        self.assertEqual(code, 1)
        self.assertIn("aapt2 not found", err)

    def test_missing_executable(self):
        code, err = self.run_gen("--linux-exe", "absent")
        self.assertEqual(code, 1)
        self.assertIn("'absent' is not in the archive", err)

    def test_bad_revision(self):
        code, err = self.run_gen("--client-rev", "A" * 40)
        self.assertEqual(code, 1)
        self.assertIn("--client-rev", err)


class Refusals(Base):
    def refused(self, members, reason, modes=None):
        for kind in ("zip", "apk"):
            bad = make_zip(self.dir / f"bad.{kind}", members, modes)
            flag = "--windows-zip" if kind == "zip" else "--android-apk"
            code, err = self.run_gen(flag, str(bad))
            self.assertEqual(code, 1, f"{kind}: {members}")
            self.assertIn(reason, err)
            self.assertFalse(self.out.exists())

    def test_mpq_name(self):
        self.refused({"data/Patch_D2.MPQ": b"x"}, "MPQ file name")

    def test_mpq_magic(self):
        for data in (b"MPQ\x1a....", b"MPQ\x1b....", bytes(1024) + b"MPQ\x1a"):
            self.refused({"innocent.bin": data}, "MPQ magic bytes")

    def test_traversal(self):
        for name, reason in (("../evil", "traversal"), ("a/../../evil", "traversal"), ("/abs/path", "absolute"),
                             ("foo\\bar", "backslash"), ("nul\0name", "NUL")):
            self.refused({name: b"x"}, reason)

    def test_mpq_magic_deep_in_member(self):
        for offset in (4096, 4608, gen.CHUNK, gen.CHUNK + 512):
            self.refused({"innocent.bin": bytes(offset) + b"MPQ\x1a"}, "MPQ magic bytes")

    def test_mpq_magic_across_short_reads(self):
        class Short(io.BytesIO):
            def read(self, size=-1):
                return super().read(333)

        data = bytes(4608) + b"MPQ\x1a" + bytes(100)
        self.assertEqual(gen.hash_stream(Short(data)), (len(data), sha(data), True))
        self.assertFalse(gen.hash_stream(Short(bytes(4609) + b"MPQ\x1a"))[2])

    def test_symlink(self):
        self.refused({"link": b"target"}, "symlink", {"link": stat.S_IFLNK | 0o777})


class Urls(Base):
    def test_refused_urls_are_not_echoed(self):
        for url in ("https://user:secret@example.com/repo", "https://host/repo?token=abc", "https://host/repo#frag",
                    "https://@host/repo", "http://host/repo", "https:///repo", "https://ho st/repo",
                    "https://localhost/repo", "https://127.0.0.1/repo", "https://[::1]/repo", "https://todo.example/repo",
                    "https://host:secret/repo", "https://[secret/repo"):
            for flag in ("--source-url", "--release-notes-url"):
                code, err = self.run_gen(flag, url)
                self.assertEqual(code, 1, url)
                self.assertIn(f"invalid {flag} (value not shown)", err)
                self.assertNotIn(url, err)
                self.assertNotIn("secret", err)
                self.assertFalse(self.out.exists())


class Outputs(Base):
    def test_predictable_temp_symlink_is_not_followed(self):
        victim = self.dir / "victim"
        victim.write_bytes(b"keep")
        channel = self.out / "classic/channels"
        channel.mkdir(parents=True)
        (channel / "stable.json.tmp").symlink_to(victim)
        code, err = self.run_gen("--copy-artifacts")
        self.assertEqual(code, 0, err)
        self.assertEqual(victim.read_bytes(), b"keep")
        self.assertEqual(stat.S_IMODE((channel / "stable.json").stat().st_mode), 0o644)
        self.assertEqual([p.name for p in self.out.rglob(".*.tmp")], [])

    def test_apk_allows_case_differing_aapt2_names_while_desktop_refuses(self):
        self.apk = make_zip(self.dir / "aapt2.apk", {
            "lib/arm64-v8a/libmain.so": b"arm",
            "lib/x86_64/libmain.so": b"x64",
            "res/ZR.png": b"upper",
            "res/zr.png": b"lower",
        })
        code, err = self.run_gen()
        self.assertEqual(code, 0, err)
        self.windows = make_zip(self.dir / "dup.zip", {
            "mxl2012-pocket.exe": b"exe",
            "Readme.txt": b"a",
            "readme.txt": b"b",
        })
        code, err = self.run_gen()
        self.assertEqual(code, 1)
        self.assertIn("duplicate member", err)


class PatchFile(Base):
    OTHER = ("--patch-id", "test-patch", "--patch-path", "classic/patches/test-patch/Patch_D2.mpq",
             "--patch-size", "11", "--patch-sha256", sha(b"patch bytes"))

    def test_locked_patch_refuses_overrides(self):
        for flag, value in (("--patch-size", "11"), ("--patch-sha256", "e" * 64),
                            ("--patch-filename", "Other.mpq"), ("--patch-path", "classic/patches/x/Patch_D2.mpq")):
            code, err = self.run_gen(flag, value)
            self.assertEqual(code, 1, flag)
            self.assertIn(f"{flag} contradicts the locked median-v005", err)
            self.assertFalse(self.out.exists())

    def test_verified_patch(self):
        patch = self.dir / "patch"
        patch.write_bytes(b"patch bytes")
        code, err = self.run_gen("--patch-file", str(patch), *self.OTHER)
        self.assertEqual(code, 0, err)
        self.assertEqual(self.manifest()["patch"]["size"], 11)

    def test_corrupt_patch(self):
        patch = self.dir / "patch"
        patch.write_bytes(b"patch bytez")
        code, err = self.run_gen("--patch-file", str(patch), *self.OTHER)
        self.assertEqual(code, 1)
        self.assertIn("does not match", err)
        self.assertFalse(self.out.exists())


class WarlockOverlay(Base):
    def test_omitted_by_default_for_backward_compat(self):
        code, err = self.run_gen()
        self.assertEqual(code, 0, err)
        self.assertNotIn("warlockOverlay", self.manifest())
        self.assertNotIn("warlockOverlay", self.load("classic/channels/stable.json"))

    def test_derived_from_file(self):
        overlay = self.dir / "warlock_overlay.mpq"
        data = b"MPQ\x1aoverlay-payload"
        overlay.write_bytes(data)
        code, err = self.run_gen("--warlock-overlay-file", str(overlay))
        self.assertEqual(code, 0, err)
        expected = {
            "id": "warlock-v1",
            "filename": "warlock_overlay.mpq",
            "path": "classic/patches/warlock-v1/warlock_overlay.mpq",
            "size": len(data),
            "sha256": sha(data),
            "required": True,
        }
        self.assertEqual(self.manifest()["warlockOverlay"], expected)
        self.assertEqual(self.load("classic/channels/stable.json")["warlockOverlay"], expected)
        self.assertEqual(self.load("classic/channels/test.json")["warlockOverlay"], expected)
        self.assertFalse((self.out / expected["path"]).exists())

    def test_copy_artifacts_stages_overlay_mpq(self):
        overlay = self.dir / "warlock_overlay.mpq"
        data = b"MPQ\x1astaged-overlay-payload"
        overlay.write_bytes(data)
        code, err = self.run_gen(
            "--copy-artifacts",
            "--warlock-overlay-file", str(overlay),
            "--warlock-overlay-id", "warlock-1.0.2",
        )
        self.assertEqual(code, 0, err)
        meta = self.manifest()["warlockOverlay"]
        self.assertEqual(meta["path"], "classic/patches/warlock-1.0.2/warlock_overlay.mpq")
        staged = self.out / meta["path"]
        self.assertTrue(staged.is_file())
        self.assertEqual(staged.read_bytes(), data)
        self.assertEqual(staged.stat().st_size, meta["size"])
        self.assertEqual(sha(staged.read_bytes()), meta["sha256"])

    def test_build_classic_release_wires_overlay_flags_and_quarantine(self):
        tools_dir = Path(__file__).resolve().parent
        ws = self.dir / "ws"
        repo = ws / "client"
        proto = ws / "d2-proto"
        (repo / "tools").mkdir(parents=True)
        (repo / "android").mkdir(parents=True)
        proto.mkdir(parents=True)
        for name in ("build-classic-release.sh", "gen-classic-feeds.py", "check-quarantine.py", "quarantine-sha256.txt"):
            shutil.copy2(tools_dir / name, repo / "tools" / name)
        (repo / "LICENSE-GPL-3.0.txt").write_bytes(b"gpl\n")
        (repo / "NOTICE").write_bytes(b"notice\n")
        (repo / "android/app-identity.properties").write_text("app.displayName=mxl2012-pocket\n")
        for script in ("gen-rust-notices.py", "gen-third-party-licenses.py"):
            (repo / "android" / script).write_text("import sys; sys.exit(0)\n")
        for r in (proto, repo):
            subprocess.run(["git", "init", "-q"], cwd=r, check=True)
            subprocess.run(["git", "config", "core.hooksPath", "/dev/null"], cwd=r, check=True)
            subprocess.run(["git", "config", "user.email", "test@example.com"], cwd=r, check=True)
            subprocess.run(["git", "config", "user.name", "Test"], cwd=r, check=True)
            if r == proto:
                (r / "README").write_text("proto\n")
            subprocess.run(["git", "add", "."], cwd=r, check=True)
            subprocess.run(["git", "commit", "-q", "-m", "init"], cwd=r, check=True)
        client_sha = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=repo, text=True).strip()
        offer = f"https://github.com/Nugwa628/mxl2012-classic\nSource commit: {client_sha}\n".encode()
        mac_zip = make_zip(self.dir / "mac.zip", {
            "diablo2": b"macho",
            "LICENSE-GPL-3.0.txt": b"gpl\n",
            "NOTICE": b"notice\n",
            "SOURCE_OFFER.txt": offer,
        })
        overlay = self.dir / "warlock_overlay.mpq"
        overlay_data = b"MPQ\x1arelease-script-overlay"
        overlay.write_bytes(overlay_data)
        out = self.dir / "release-out"
        proc = subprocess.run([
            "bash", str(repo / "tools/build-classic-release.sh"),
            "--tag", "classic-beta-1.0.2",
            "--out-dir", str(out),
            "--platforms", "macos-arm64",
            "--macos-arm64-zip", str(mac_zip),
            "--source-commit", client_sha,
            "--realm-host", HOST,
            "--realm-trust", TRUST,
            "--warlock-overlay-file", str(overlay),
            "--warlock-overlay-id", "warlock-1.0.2",
            "--skip-cargo-deny",
            "--offline",
        ], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        staged = out / "classic/patches/warlock-1.0.2/warlock_overlay.mpq"
        self.assertTrue(staged.is_file())
        self.assertEqual(staged.read_bytes(), overlay_data)
        manifest = json.loads((out / "classic/releases/classic-beta-1.0.2/manifest.json").read_bytes())
        self.assertEqual(manifest["warlockOverlay"]["sha256"], sha(overlay_data))
        self.assertEqual(manifest["warlockOverlay"]["id"], "warlock-1.0.2")

    def test_explicit_metadata_and_optional_flag(self):
        digest = sha(b"overlay-v2")
        code, err = self.run_gen(
            "--warlock-overlay-id", "warlock-1.0.2",
            "--warlock-overlay-path", "classic/patches/warlock-1.0.2/warlock_overlay.mpq",
            "--warlock-overlay-size", "10",
            "--warlock-overlay-sha256", digest,
            "--warlock-overlay-optional",
        )
        self.assertEqual(code, 0, err)
        expected = {
            "id": "warlock-1.0.2",
            "filename": "warlock_overlay.mpq",
            "path": "classic/patches/warlock-1.0.2/warlock_overlay.mpq",
            "size": 10,
            "sha256": digest,
            "required": False,
        }
        self.assertEqual(self.manifest()["warlockOverlay"], expected)
        self.assertEqual(self.load("classic/channels/stable.json")["warlockOverlay"], expected)

    def test_corrupt_overlay_file_rejected(self):
        overlay = self.dir / "warlock_overlay.mpq"
        overlay.write_bytes(b"actual bytes")
        code, err = self.run_gen(
            "--warlock-overlay-file", str(overlay),
            "--warlock-overlay-size", "12",
            "--warlock-overlay-sha256", "e" * 64,
        )
        self.assertEqual(code, 1)
        self.assertIn("does not match", err)
        self.assertFalse(self.out.exists())

    def test_invalid_overlay_args_rejected(self):
        for extra, reason in (
            (("--warlock-overlay-id", "warlock-v2"), "requires --warlock-overlay-file"),
            (("--warlock-overlay-size", "0", "--warlock-overlay-sha256", "a" * 64), "must be positive"),
            (("--warlock-overlay-size", "10", "--warlock-overlay-sha256", "not-hex"), "--warlock-overlay-sha256"),
            (("--warlock-overlay-filename", "other.mpq", "--warlock-overlay-size", "10",
              "--warlock-overlay-sha256", "a" * 64), "must be 'warlock_overlay.mpq'"),
            (("--warlock-overlay-path", "../evil.mpq", "--warlock-overlay-size", "10",
              "--warlock-overlay-sha256", "a" * 64), "--warlock-overlay-path"),
        ):
            code, err = self.run_gen(*extra)
            self.assertEqual(code, 1, extra)
            self.assertIn(reason, err)
            self.assertFalse(self.out.exists())


if __name__ == "__main__":
    unittest.main()
