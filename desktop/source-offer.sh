#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Writes SOURCE_OFFER.txt for a desktop zip with the source address and commit its program was built with, and says "release" or "test".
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
commit="test build (not for release)"
if [[ $kind == release ]]; then
    repo="$(dirname -- "${BASH_SOURCE[0]}")/.."
    commit="$(sed -n 's/^D2_SOURCE_COMMIT:[A-Z]*=//p' "$cache")"
    head="$(git --no-optional-locks -C "$repo" rev-parse HEAD)" || die "cannot read HEAD of the source tree"
    [[ "$commit" =~ ^[0-9a-f]{40}$ && "$commit" == "$head" ]] ||
        die "release build requires D2_SOURCE_COMMIT=$head (HEAD), not '$commit'"
    changes="$(git --no-optional-locks -C "$repo" status --porcelain)" || die "cannot read the state of the source tree"
    [[ -z "$changes" ]] || die "release build refused: the source tree has uncommitted changes"
    host="$(sed -n 's/^D2_REALM_HOST:[A-Z]*=//p' "$cache")"
    trust="$(sed -n 's/^D2_REALM_TRUST:[A-Z]*=//p' "$cache")"
    gradle="$(dirname -- "${BASH_SOURCE[0]}")/../android/app/build.gradle"
    ver="$(sed -n 's/^ *versionName *= *"\([0-9A-Za-z.-]*\)" *$/\1/p' "$gradle")"
    [[ -n "$host" && -n "$ver" && "$ver" != "1.14d" ]] || die "release build missing valid host or app version"
    [[ "$trust" =~ ^[0-9a-fA-F]{64}$ && ! "$trust" =~ ^0+$ ]] ||
        die "release build requires a non-zero 64-hex SHA-256 fingerprint in D2_REALM_TRUST"
    ! grep -aFq "UNCONFIGURED-SOURCE-URL" "$program" || die "release program contains UNCONFIGURED-SOURCE-URL placeholder"
    grep -aFq -- "D2_RELEASE_BUILD=1;host=${host};version=${ver};" "$program" ||
        die "release program missing positive release marker (host=${host}, version=${ver})"
fi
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
[[ "$text" == *@D2_SOURCE_COMMIT@* ]] || die "no @D2_SOURCE_COMMIT@ in $template"
text="${text//@D2_SOURCE_COMMIT@/"$commit"}"
text="${text//@D2_SOURCE_URL@/"$url"}"
printf '%s\n' "${text//LICENSE-AGPL-3.0.txt/LICENSE}" > "$out"
echo "$kind"
