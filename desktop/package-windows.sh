#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# The Windows zip (no installer) from a build made with cmake/desktop-zig.cmake.
#   package-windows.sh [--allow-stub] BUILD_DIR OUT_DIR
# It takes a release build only (--allow-stub: a test build too, also with the scripted realm library; the name says so), and refuses Wi-Fi play, folders of
# this computer inside the programs, a console program, and DLLs that neither lie in the zip nor belong to Windows.
set -euo pipefail

die() { echo "ERROR: $*" >&2; exit 1; }
allow_stub=0; args=()
for arg in "$@"; do
    if [[ "$arg" == --allow-stub ]]; then allow_stub=1; else args+=("$arg"); fi
done
[[ ${#args[@]} -eq 2 ]] || { echo "Usage: $0 [--allow-stub] BUILD_DIR OUT_DIR" >&2; exit 1; }
build="$(realpath "${args[0]}")"
repo="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)"
mkdir -p "${args[1]}"; out="$(realpath "${args[1]}")"
name="$(awk -F= '/^app\.displayName=/{print $2}' "$repo/android/app-identity.properties")"
[[ -n "$name" ]] || die "no app.displayName in android/app-identity.properties"
exe="$name.exe"
[[ -f "$build/$exe" ]] || die "$build/$exe is not there; build the target d2_modern first"
[[ -f "$build/SDL3.dll" ]] || die "SDL3.dll does not lie beside $exe"

stage="$(mktemp -d)"; trap 'rm -rf "$stage"' EXIT
cp "$build/$exe" "$build/SDL3.dll" "$stage/"
suffix=
programs=("$stage/$exe"); [[ ! -f "$build/d2_xplay_client.dll" ]] || programs+=("$build/d2_xplay_client.dll")
if grep -aFq "stub: a scripted realm" "${programs[@]}"; then
    [[ $allow_stub -eq 1 ]] || die "refusing to pack the scripted realm library (--allow-stub for a test zip)"
    suffix=-stub
else
    [[ -f "$build/d2_xplay_client.dll" ]] || die "d2_xplay_client.dll does not lie beside $exe"
    cp "$build/d2_xplay_client.dll" "$stage/"
fi
kind="$("$repo/desktop/source-offer.sh" "$build" "$stage/$exe" "$stage/SOURCE_OFFER.txt" $allow_stub)"
if [[ "$kind" == release ]]; then
    "$repo/tools/check-no-dev-overlay.sh" "${programs[@]}" || die "refusing to pack release binary with the development overlay"
fi
[[ $kind == release || -n "$suffix" ]] || suffix=-test
cp "$repo/LICENSE" "$repo/LICENSE-GPL-3.0.txt" "$repo/NOTICE" "$repo/THIRD_PARTY_LICENSES.txt" "$stage/"
sed "s/@NAME@/$name/g" "$repo/desktop/README-windows.txt" > "$stage/README-windows.txt"
sed -i 's/\r*$/\r/' "$stage"/*.txt "$stage/LICENSE" "$stage/NOTICE"

# Wi-Fi play talks about phones and can't use a mod folder the player picked: the desktop zips go without it.
! grep -aFq "All phones need the same Wi-Fi" "$stage/$exe" || die "refusing to pack a build with Wi-Fi play (leave out D2_MBEDTLS_DIR)"

python3 -I - "$stage" "$exe" "${HOME:-/home/}" "$repo" "$build" <<'PY'
import pathlib, re, struct, sys
stage, exe = pathlib.Path(sys.argv[1]), sys.argv[2]
private = [p for p in ["/home/", "/d2work", "/storage/", "/mnt/", "/media/", "/root/", *sys.argv[3:]] if len(p) > 1]
# What every Windows 10 has. The C library (ucrt) is one part of Windows since then.
system = {"kernel32", "user32", "gdi32", "advapi32", "shell32", "ole32", "oleaut32", "ws2_32", "winmm", "imm32", "version", "setupapi",
          "opengl32", "glu32", "bcrypt", "bcryptprimitives", "crypt32", "ntdll", "userenv", "secur32", "iphlpapi", "wintrust", "psapi", "ucrtbase"}
packed = {p.name.lower() for p in stage.glob("*.dll")}
bad = []
for f in [stage / exe, *sorted(stage.glob("*.dll"))]:
    d = f.read_bytes()
    pe = struct.unpack_from("<I", d, 0x3c)[0]
    machine, sections = struct.unpack_from("<HH", d, pe + 4)
    opt = pe + 24
    if d[pe:pe + 4] != b"PE\0\0" or machine != 0x8664 or struct.unpack_from("<H", d, opt)[0] != 0x20b:
        sys.exit(f"ERROR: {f.name} is not a 64-bit Windows file")
    if f.name == exe and struct.unpack_from("<H", d, opt + 68)[0] != 2:
        bad.append(f"{exe} opens a console window (subsystem)")
    if f.name == exe and b"activeCodePage" not in d:
        bad.append(f"{exe} has no UTF-8 manifest")
    table = opt + struct.unpack_from("<H", d, pe + 20)[0]
    secs = [struct.unpack_from("<IIII", d, table + 40 * i + 8) for i in range(sections)]
    def at(rva):
        for size, va, raw, off in secs:
            if va <= rva < va + max(size, raw):
                return off + rva - va
        sys.exit(f"ERROR: {f.name}: a broken import table")
    names = []
    for entry, size, name_at in ((1, 20, 12), (13, 32, 4)):  # the imports, and those that are loaded at their first use
        rva = struct.unpack_from("<I", d, opt + 112 + 8 * entry)[0]
        p = at(rva) if rva else None
        while p is not None and any(d[p:p + size]):
            n = at(struct.unpack_from("<I", d, p + name_at)[0])
            names.append(d[n:d.index(b"\0", n)].decode("ascii").lower())
            p += size
    for n in names:
        if n not in packed and n.removesuffix(".dll") not in system and not re.fullmatch(r"api-ms-win-(crt|core)-[a-z0-9-]+\.dll", n):
            bad.append(f"{f.name} needs {n}, which is neither in the zip nor part of Windows")
    for text in private:
        if text.encode() in d or text.encode("utf-16-le") in d:
            bad.append(f"{f.name} names a folder of this computer")
            break
if bad:
    sys.exit("ERROR: " + "; ".join(bad))
PY

zip="$out/$name$suffix-windows-x86_64.zip"
rm -f "$zip"
(cd "$stage" && zip -q -9 -X "$zip" ./*)
python3 -B "$repo/tools/check-quarantine.py" "$zip" || { rm -f "$zip"; exit 1; }
echo "Packed $zip ($(stat -c %s "$zip") bytes)"
