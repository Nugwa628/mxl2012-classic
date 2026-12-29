# SPDX-License-Identifier: AGPL-3.0-or-later
"""What the notices say about a crate's licence, and the features they are made with."""
import sys

# The optional crates that only the desktop builds link.
DESKTOP_FEATURES = ["--features", "xplay-ffi/owner-file"]

# Crates without a declared licence, by name and exact source. deny-desktop.toml gives the same reason.
PERMITTED = {
    (
        "bnet-crypt-vm",
        "git+https://github.com/5andr0/bnet-crypt-vm"
        "?rev=96e7a214d3f0045e78b83444143362ba996cf1da#96e7a214d3f0045e78b83444143362ba996cf1da",
    ): "no licence declared by its author; used with the author's permission, "
    "as stated by the project owner on 29 Dec 2026",
}


def permission(pkg):
    return PERMITTED.get((pkg["name"], pkg.get("source")))


def licence(pkg):
    declared = pkg.get("license") or pkg.get("license_file") or permission(pkg)
    if not declared:
        sys.exit(f"FAIL: {pkg['name']} {pkg['version']} declares no licence and has no entry in crate_licences.py")
    return declared
