#!/bin/bash
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# build.sh OUT [NAME...]: the layer's file, save and mod tests as Windows programs, OUT/<NAME>.exe, with zig (ZIG names another one).
# They need no window and no game files; run them on Windows, or with wine. RestoreTest and ModLibraryTest take a part as argument
# ("part 3 32", "Faults"). AS_NTFS=0: a folder with open files in it can be renamed, as Wine allows and Windows does not.
# UNITS names a folder whose units are taken instead of the layer's own, to see that a test fails without the thing it tests.
set -u
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
LAYER=$(cd "$HERE/../.." && pwd)
ROOT=$(cd "$LAYER/../../.." && pwd)
FLAGS=(-target x86_64-windows-gnu -std=gnu++17 -DD2_BACKEND_POSIX=1 -DD2_MAC_CARBON=0 -D_USER32_ -D_GDI32_ -D_WIN32_WINNT=0x0A00
    -DD2_TARGET_CLIENT=1 '-DD2_APP_NAME="mxl2012-pocket"' '-DD2_APP_ID="com.d2pocket.mxl2012pocket"' -DWINDOWS_FILES_AS_NTFS="${AS_NTFS:-1}"
    -include "$ROOT/Source/D2Headers/D2Arch.h" -I"$ROOT" -I"$HERE" -g -O1 -fwrapv -fno-strict-aliasing -fno-sanitize=undefined
    -Wno-everything)
ALL="WindowsFilesTest WindowsSavesTest CrtTest MpqDirTest StashFileTest RestoreTest ModLibraryTest CharacterMoveTest PhoneSetupSavesTest"

units() {
    case $1 in
        StashFileTest) echo StashFile PhoneSetupFiles ;;
        RestoreTest | ModLibraryTest | WindowsSavesTest | PhoneSetupSavesTest)
            echo ModLibrary PhoneSetupFiles PhoneSetupSaves PhoneSetupWords StashFile ;;
        CharacterMoveTest) echo CharacterMove ModLibrary PhoneSetupFiles PhoneSetupSaves StashFile ;;
    esac
}

# Which of the units' calls the test answers itself (TestCalls.h).
calls() {
    case $1 in
        StashFileTest) echo 1 ;;
        RestoreTest) echo 2 ;;
        *) echo 0 ;;
    esac
}

objects() {
    local u c
    c=$(calls "$1")
    for u in WindowsFiles KernelWindows KernelPaths KernelRegistry KernelProfile Shell; do echo "$u"; done
    for u in KernelCrt $(units "$1"); do echo "$u.$c"; done
    case $1 in Windows*) ;; *) echo TestHost ;; esac
    [ "$1" != PhoneSetupSavesTest ] || echo PhoneSetupSavesMain
    echo "$1"
}

compile() {
    local name=${1%.[012]} from=$LAYER flags=() c
    case $1 in
        Shell) flags=(-DD2_WIN32POSIX_HEADLESS=1) ;;
        *.[12]) flags=(-include "$HERE/TestHost.h" -DWINDOWS_TEST_CALLS="${1##*.}") ;;
        TestHost | PhoneSetupSavesMain) from=$HERE ;;
        Windows*Test) from=$LAYER/Tests ;;
        *Test)
            from=$LAYER/Tests
            flags=(-include "$HERE/TestHost.h" -DWINDOWS_TEST_MAIN=1)
            [ "$1" != MpqDirTest ] || flags+=(-DWINDOWS_TEST_DRIVES=1)
            c=$(calls "$1")
            [ "$c" = 0 ] || flags+=(-DWINDOWS_TEST_CALLS="$c")
            ;;
    esac
    [ -z "${UNITS:-}" ] || [ ! -f "$UNITS/$name.cpp" ] || from=$UNITS
    "${ZIG:-zig}" c++ "${FLAGS[@]}" -I"$LAYER" "${flags[@]}" -c -o "$OUT/objects/$1.o" "$from/$name.cpp"
}

link() {
    local files=() o
    for o in $(objects "$1"); do files+=("$OUT/objects/$o.o"); done
    "${ZIG:-zig}" c++ -target x86_64-windows-gnu -o "$OUT/$1.exe" "${files[@]}" -lole32 -lshell32 -ladvapi32 -luuid -Wl,--stack,8388608
}

case $1 in
    -compile) compile "$2"; exit ;;
    -link) link "$2" && echo "built $2"; exit ;;
esac
OUT=$1
shift
[ $# -gt 0 ] || set -- $ALL
mkdir -p "$OUT/objects"
OUT=$(cd "$OUT" && pwd)
export OUT
for t in "$@"; do objects "$t"; done | sort -u | xargs -P "${JOBS:-6}" -I{} "$0" -compile {} && printf '%s\n' "$@" | xargs -P "${JOBS:-6}" -I{} "$0" -link {}
