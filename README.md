# Median XL 2012 Classic (`mxl2012-classic`)

[![License: AGPL v3+](https://img.shields.io/badge/License-AGPL%20v3%2B-blue.svg)](LICENSE)
[![Latest Release](https://img.shields.io/github/v/release/Nugwa628/mxl2012-classic?include_prereleases&label=Release)](https://github.com/Nugwa628/mxl2012-classic/releases/latest)
[![Platforms](https://img.shields.io/badge/Platforms-Windows%20%7C%20Linux%20%7C%20Android-darkred.svg)](#platform-support)

**Native Diablo II 1.14d cross-play client for Median XL 2012 — play on Windows, Linux, and Android alongside Diablo II: Resurrected players on the same realm.**

`mxl2012-classic` (Android app: `mxl2012-pocket`) runs the rebuilt Diablo II: Lord of Destruction 1.14d engine natively — not an emulator and not a stream — and connects over QUIC to the Median XL 2012 realm with live in-process item, state, and Page-6 charm-inventory translation. You can log into the same account, play the same heroes, and party or trade in the same games with **Diablo II: Resurrected** players.

---

## Highlights

- **True D2R ↔ Classic 1.14d Cross-Play**
  - Connects directly to the live Median XL 2012 realm over QUIC (`0xE8` classic sign-in with Username + Password — no D2R ownership check required for Classic).
  - Shared accounts, shared characters, shared games, party play, trading, and live **Page-6 10×6 Charm Inventory** synced with D2R.
- **Desktop OpenGL Widescreen by Default**
  - Native **OpenGL `1068×600` widescreen** in-game (with clean `800×600` menus) enabled by default on **Windows** and **Linux**, with `-4:3` / `-nowide` and `-nogl` fallbacks available.
- **Built-In Quality-of-Life Features**
  - **Inventory & Shopping:** Page-6 10×6 Charm Inventory + charm-bonus summary, Ctrl/Shift quick-move, auto-gold pickup, **Vendor Refresh** button on the shop screen, and opt-in **Server Belt Auto-Refill**.
  - **Tooltips & HUD:** **Item Level (`ilvl`)** in tooltips, always-show **HP/MP orb numbers**, **Automap Area Level (`alvl`)**, persistent **HUD clock** & **FPS/Ping** toggles, basic loot filter presets, and Great Rune letters.
  - **Controls & Mobile:** Mouse/keyboard + native **Gamepad** support on both Linux and Android; customizable **Android touch controls** including an in-game **Chat** button & on-screen keyboard support.
  - **Extensible Mod Channels (`0xEC`):** Shared protocol seam for server-backed realm QoL features (including a server-gated 5-tab Dev Menu for authorized testing accounts).
- **Android Standalone App (`com.d2pocket.mxl2012pocket`)**
  - Installs cleanly alongside D2Pocket (`com.d2pocket.app`) using its own private app ID and data directory — never touches D2Pocket's files or saves.
  - Includes **in-app update notices**, **one-tap SHA-256-verified Median XL 2012 v005 patch download**, local Wi-Fi browser file import, offline single-player, bigger offline shared stash, and local Wi-Fi multiplayer.

---

## Quick Start

### Bring Your Own Game Files

This repository and its release packages contain **zero Blizzard game files and zero Median XL mod archives**.

To play, you need your own legally owned copy of **Diablo II: Lord of Destruction 1.14d** (the 8 base `.mpq` archives: `d2char.mpq`, `d2data.mpq`, `d2exp.mpq`, `d2music.mpq`, `d2sfx.mpq`, `d2speech.mpq`, `d2xmusic.mpq`, `d2xtalk.mpq`).

### Desktop (Windows & Linux) — Recommended: Unified Launcher

The easiest way to play on Windows or Linux is the **Median XL 2012 Unified Launcher** (available from [Nugwa628 on GitHub](https://github.com/Nugwa628)):

1. Download and run the **Unified Launcher** and flip the switch beside **Play** to **Classic**.
2. Point Classic Settings at your local Diablo II 1.14d folder containing the 8 base `.mpq` files.
3. Click **Download Patch** / **Install** — the launcher downloads and SHA-256-verifies both the Classic client and the Median XL 2012 v005 `Patch_D2.mpq` automatically, keeping Classic installs, settings, and saves cleanly separate from D2R.
4. Click **Play** and sign in or create a realm account in-game.

*(Standalone `.zip` packages for Windows x64 and Linux x64 are also attached to every release on the [Releases page](https://github.com/Nugwa628/mxl2012-classic/releases).)*

### Android (Standalone App)

1. Download the signed universal APK (`arm64-v8a` + `x86_64`) from [Releases](https://github.com/Nugwa628/mxl2012-classic/releases/latest).
2. Open the app and import your 8 Diablo II 1.14d `.mpq` files from local storage, SD card, USB, or over local Wi-Fi from your PC browser.
3. Use the built-in **Download Median XL 2012 Patch (v005)** button in setup/mods to fetch and SHA-256-verify `Patch_D2.mpq` (or import your own copy).
4. Launch the game and connect to the Median XL 2012 realm (or play offline / over local Wi-Fi).

---

## Platform Support

| Platform | Architecture | Status | Distribution |
|---|---|---|---|
| **Windows** | `x86_64` | Supported (Wyrd code-signed) | Unified Launcher & Release `.zip` |
| **Linux** | `x86_64` | Supported | Unified Launcher & Release `.zip` |
| **Android** | `arm64-v8a` + `x86_64` (API 26+) | Supported (Standalone app) | Signed Universal `.apk` |
| **macOS** | `arm64` / `x86_64` | Planned (post-first beta) | Feed & build layout ready |

### Useful Desktop Launch Flags

- Default: **OpenGL + `1068×600` widescreen** (no flags needed)
- `-w`: Run in a window
- `-4:3` or `-nowide`: Classic `800×600` aspect ratio
- `-nogl`: Force the software 2D renderer
- `-ns`: Mute audio on startup

---

## Building From Source

All builds expect a matching sibling `../d2-proto` checkout (pinned to the revision recorded in each release's `manifest.json`).

### Linux (`x86_64`)

Requires Clang 19, CMake, Ninja, SDL3, and Rust (`1.99.1`):

```sh
cmake -S . -B build-linux -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/linux-clang.cmake \
  -DD2_CLANG_SUFFIX=-19 -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DD2_XPLAY=rust -DD2_RELEASE_BUILD=ON \
  -DD2_SOURCE_URL=https://github.com/Nugwa628/mxl2012-classic \
  -DD2_REALM_HOST=<realm-host:port> \
  -DD2_REALM_TRUST=<realm-leaf-cert-sha256>
cmake --build build-linux --target d2_modern
desktop/package-linux.sh build-linux out-linux
```

### Windows (`x86_64` Cross-Build via Zig)

Uses Zig `0.17.0`, `cargo-zigbuild`, `cmake/desktop-zig.cmake`, and cross-built Windows SDL3 (`3.4.12`), packaged via `desktop/package-windows.sh`. See [`tools/build-classic-release.sh`](tools/build-classic-release.sh) for the complete reproducible multi-platform release invocation.

### Android (`arm64-v8a` + `x86_64`)

Requires Android SDK, NDK `27.2.12479018`, JDK 17+, CMake, Ninja, Rust `1.99.1` (`aarch64-linux-android`, `x86_64-linux-android`), SDL `3.4.12` for both ABIs, and Mbed TLS `4.1.2` (for local Wi-Fi play):

```sh
export ANDROID_SDK_ROOT=/path/to/android-sdk
android/get-mbedtls.sh "$ANDROID_SDK_ROOT/mbedtls-4.1.2"
export D2_MBEDTLS_DIR="$ANDROID_SDK_ROOT/mbedtls-4.1.2"
android/build-apk.sh --xplay=rust
```

Debug builds are signed with the Android debug key only. Release builds (`android/build-apk.sh --release --xplay=rust`) refuse stubs and placeholders, produce a non-debuggable APK, and require `D2_SOURCE_URL`, `D2_REALM_HOST`, `D2_REALM_TRUST`, and a dedicated signing keystore (`D2_RELEASE_KEYSTORE`, `D2_RELEASE_KEY_ALIAS`, and password files — never `debug.keystore` and never D2Pocket's key). App identity is configured in [`android/app-identity.properties`](android/app-identity.properties).

### Tests & License Checks

```sh
cd xplay && cargo test --locked --offline
cargo deny --manifest-path xplay/Cargo.toml --locked --offline --config android/deny.toml check licenses bans sources
cargo deny --manifest-path xplay/Cargo.toml --locked --offline --config android/deny-desktop.toml check licenses bans sources
```

---

## Architecture Overview

- **`Source/` & `Redivivus/`** — Rebuilt native 1.14d C++ engine, OpenGL/software 2D renderer, desktop & Android input/touch/gamepad layers, and Wave 1 QoL UI panels.
- **`xplay/`** — Pure-AGPL Rust cross-play library (`xplay-core`, `xplay-items`, `xplay-world`, `xplay-net`, `xplay-ffi`) handling QUIC transport, TLS certificate pinning, `0xE8` classic sign-in, D2R ↔ 1.14d packet/item/state translation, and `0xEC` mod-channel routing over C ABI v3 (`xplay/include/d2_xplay_client.h`).
- **`android/`** — Standalone Android app wrapper, setup/import UI, update-notice checker, and SHA-256-verified Median v005 patch downloader.
- **`tools/` & `desktop/`** — Multi-platform release packaging (`build-classic-release.sh`), CDN feed/manifest generator (`gen-classic-feeds.py`), and desktop bundlers.

---

## License, Credits & Corresponding Source

This project is free software licensed as a whole under the **GNU Affero General Public License v3.0 or later (`AGPL-3.0-or-later`)**; see [`LICENSE`](LICENSE).

- Built upon the MIT-licensed work of **D2Pocket** and **Redivivus**, plus third-party C/C++ libraries, SDL3, Mbed TLS, and Rust crates. All upstream attributions and notices are preserved in [`NOTICE`](NOTICE), with full third-party licence texts in [`THIRD_PARTY_LICENSES.txt`](THIRD_PARTY_LICENSES.txt) (checked via `android/gen-third-party-licenses.py`).
- **Corresponding Source:** The complete matching source code and build scripts for every release are publicly available here at no charge under AGPLv3 Sections 6 and 13 (`D2_SOURCE_URL` populates [`android/SOURCE_OFFER.txt`](android/SOURCE_OFFER.txt), the Android **About** screen, and desktop menus).
- **Median XL 2012** by Brother Laz.

*Diablo, Diablo II, Lord of Destruction, Diablo II: Resurrected, and Blizzard Entertainment are trademarks of Blizzard Entertainment, Inc. This project is not affiliated with or endorsed by Blizzard Entertainment.*
