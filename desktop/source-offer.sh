#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Writes SOURCE_OFFER.txt for a desktop zip with the source address its program was built with, and says "release" or "test".
#   source-offer.sh BUILD_DIR PROGRAM OUT_FILE ALLOW_TEST(0|1)
set -euo pipefail
die() { echo "ERROR: $*" >&2; exit 1; }
build="$1"; program="$2"; out="$3"; allow_test="$4"
template="$(dirname -- "${BASH_SOURCE[0]}")/../android/SOURCE_OFFER.txt"
cache="$build/CMakeCache.txt"
[[ -f "$cache" ]] || die "$cache is not there: it says whether this is a release build"
kind=test
if grep -Eq '^D2_RELEASE_BUILD:[A-Z]+=(ON|1|TRUE|YES)$' "$cache"; then kind=release; fi
[[ $kind == release || $allow_test -eq 1 ]] ||
    die "not a release build (-DD2_RELEASE_BUILD=ON with D2_REALM_HOST, D2_REALM_TRUST and D2_SOURCE_URL; --allow-stub for a test zip)"
url="$(sed -n 's/^D2_SOURCE_URL:[A-Z]*=//p' "$cache")"
if [[ -n "$url" ]]; then
    grep -aFq -- "$url" "$program" || die "the program was not built with the source address $url"
elif [[ $kind == release ]]; then
    die "a release build without D2_SOURCE_URL"
else
    url="(no address: a test build, not for release)"
fi
text="$(cat "$template")"
[[ "$text" == *@D2_SOURCE_URL@* ]] || die "no @D2_SOURCE_URL@ in $template"
text="${text//@D2_SOURCE_URL@/"$url"}"
printf '%s\n' "${text//LICENSE-AGPL-3.0.txt/LICENSE}" > "$out"
echo "$kind"
