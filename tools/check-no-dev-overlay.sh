#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Fails if a finished program or library names the development overlay variable.
set -euo pipefail

[[ $# -gt 0 ]] || { echo "Usage: $0 FILE..." >&2; exit 2; }

failed=0
for f in "$@"; do
    if [[ ! -f "$f" || ! -r "$f" ]]; then
        echo "ERROR: cannot read $f" >&2
        failed=1
        continue
    fi
    found=0
    LC_ALL=C grep -a -q -F -e 'D2_DEV_OVERLAY_MPQ' -- "$f" || found=$?
    case "$found" in
        0) echo "ERROR: $f names D2_DEV_OVERLAY_MPQ" >&2; failed=1 ;;
        1) ;;
        *) echo "ERROR: cannot scan $f" >&2; failed=1 ;;
    esac
done
exit "$failed"
