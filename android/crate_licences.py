# SPDX-License-Identifier: AGPL-3.0-or-later
"""What the notices say about a crate's licence."""
import sys

# Crates without a declared licence, by name and exact source, and why each may be used. None now.
PERMITTED = {}


def licence(pkg):
    declared = pkg.get("license") or pkg.get("license_file") or PERMITTED.get((pkg["name"], pkg.get("source")))
    if not declared:
        sys.exit(f"FAIL: {pkg['name']} {pkg['version']} declares no licence and has no entry in crate_licences.py")
    return declared
