<div align="center">

<img src="docs/images/hero-banner.jpg" alt="Median XL 2012 — Diablo II: Resurrected & Classic 1.14d" width="760" />

# Median XL 2012 Classic

**Native Diablo II 1.14d cross-play client for Windows, Linux, and Android.**<br/>
*Same realm. Same accounts. Same heroes. Play alongside Diablo II: Resurrected players.*

[![Latest Release](https://img.shields.io/github/v/release/Nugwa628/mxl2012-classic?include_prereleases&style=for-the-badge&color=8b1e1e&label=Release)](https://github.com/Nugwa628/mxl2012-classic/releases/latest)
[![Platforms](https://img.shields.io/badge/Windows%20%7C%20Linux%20%7C%20Android-2b2520?style=for-the-badge&logo=windows&logoColor=d4a84b)](#platform-support)
[![Cross-Play](https://img.shields.io/badge/Cross--Play-D2R%20%E2%86%94%201.14d-5c3a1e?style=for-the-badge)](#highlights)
[![License: AGPL v3+](https://img.shields.io/badge/License-AGPL--3.0--or--later-1f4b6e?style=for-the-badge)](LICENSE)

[**Download Latest Release**](https://github.com/Nugwa628/mxl2012-classic/releases/latest) &nbsp;·&nbsp;
[**Quick Start**](#quick-start) &nbsp;·&nbsp;
[**Highlights**](#highlights) &nbsp;·&nbsp;
[**Platform Support**](#platform-support) &nbsp;·&nbsp;
[**Build From Source**](#building-from-source)

</div>

---

`mxl2012-classic` (Android app: `mxl2012-pocket`) runs the rebuilt **Diablo II: Lord of Destruction 1.14d** engine **natively** — not an emulator and not a stream — and connects directly to the live **Median XL 2012** realm over QUIC with real-time item, state, and Page-6 charm-inventory translation.

## Showcase

<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/images/unified-launcher.jpg" alt="Unified Launcher — D2R and Classic 1.14d Switch" /><br/>
      <sub><b>Unified Launcher (Windows &amp; Linux)</b> — switch between D2R &amp; Classic beside Play; auto-downloads your OS build &amp; verified Median v005 patch.</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/images/desktop-opengl-widescreen.jpg" alt="Desktop 1068x600 OpenGL Widescreen with Orb Numbers" /><br/>
      <sub><b>Desktop OpenGL Widescreen (1068×600)</b> — default on Windows &amp; Linux with rich lighting, always-show Life/Mana orb numbers, and HUD QoL.</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/images/page6-charms.jpg" alt="Page-6 10x6 Charm Inventory" /><br/>
      <sub><b>Cross-Play Page-6 Charm Inventory</b> — full 10×6 charm tab + bonus summary synced seamlessly with D2R characters on the live realm.</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/images/android-touch.jpg" alt="Android Standalone App with Touch Controls" /><br/>
      <sub><b>Native Android App</b> — customizable touch controls, full gamepad support, in-app update notices, and one-tap Median v005 patch download.</sub>
    </td>
  </tr>
</table>

---

## Highlights

- **True D2R ↔ Classic 1.14d Cross-Play**
  - Direct QUIC sign-in (`0xE8` Username + Password) — **no D2R ownership check required** to play Classic on the shared realm.
  - Same accounts, same heroes, same parties, trading, and live **Page-6 10×6 Charm Inventory** with D2R players.
- **Desktop OpenGL Widescreen by Default**
  - Native **OpenGL `1068×600` widescreen** in-game (with crisp `800×600` menus) out of the box on **Windows** and **Linux**, plus `-4:3` / `-nowide` and `-nogl` fallbacks.
- **Built-In Quality-of-Life Features**
  - **Inventory & Shopping:** Page-6 10×6 Charm Inventory + charm-bonus summary, Ctrl/Shift quick-move, auto-gold pickup, **Vendor Refresh** shop button, and opt-in **Server Belt Auto-Refill**.
  - **Tooltips & HUD:** **Item Level (`ilvl`)** on tooltips, always-show **HP/MP orb numbers**, **Automap Area Level (`alvl`)**, persistent **HUD clock** & **FPS/Ping** toggles, loot filter presets, and Great Rune letters.
  - **Input & Mobile:** Mouse/keyboard + native **Gamepad** support on both Linux and Android; customizable **Android touch controls** with an in-game **Chat** button and on-screen keyboard support.
  - **Extensible Mod Channels (`0xEC`):** Shared protocol seam for server-backed realm QoL features (including a server-gated 5-tab Dev Menu for authorized testing accounts).
- **Standalone Android App (`com.d2pocket.mxl2012pocket`)**
  - Installs cleanly beside D2Pocket (`com.d2pocket.app`) using its own app ID and private storage — never touches D2Pocket files or saves.
  - Built-in **update notices**, **one-tap SHA-256-verified Median XL 2012 v005 patch download**, Wi-Fi browser file import, offline single-player, bigger offline shared stash, and local Wi-Fi play.

---

## Quick Start

> [!IMPORTANT]
> **Bring your own Diablo II 1.14d game files.** This repository and its release packages contain **zero Blizzard game files and zero Median XL mod archives**.
>
> You need your own legally owned copy of **Diablo II: Lord of Destruction 1.14d** (the 8 base `.mpq` files: `d2char.mpq`, `d2data.mpq`, `d2exp.mpq`, `d2music.mpq`, `d2sfx.mpq`, `d2speech.mpq`, `d2xmusic.mpq`, `d2xtalk.mpq`).

### Desktop (Windows & Linux) — Recommended: Unified Launcher

Both the **Windows** (Wyrd code-signed) and **Linux** Unified Launchers are attached directly to every release on the [**Releases page**](https://github.com/Nugwa628/mxl2012-classic/releases/latest):

1. Download **`Median-XL-2012-Launcher.exe`** (Windows) or **`Median-XL-2012-Launcher-1.2.0-linux-x64`** (Linux, `chmod +x`).
2. Launch it and flip the switch beside **Play** to **Classic**.
3. Open **Settings** and point Classic at your local Diablo II 1.14d folder (the 8 base `.mpq` files).
4. Click **Install** / **Download Patch** — the launcher automatically detects your OS, downloads and SHA-256-verifies the matching Classic client + Median XL 2012 v005 `Patch_D2.mpq`, and handles future updates & repairs independently from D2R.
5. Click **Play** and sign in or create your realm account in-game.

> [!TIP]
> Prefer manual installation? Standalone `windows-x64.zip` and `linux-x64.zip` client archives are also attached to each release alongside `SHA256SUMS.txt`.

### Android (Standalone App)

1. Download **`mxl2012-classic-*-android.apk`** (`arm64-v8a` + `x86_64`) from [**Releases**](https://github.com/Nugwa628/mxl2012-classic/releases/latest).
2. Open the app and import your 8 Diablo II 1.14d `.mpq` files from local storage, SD card, USB, or over local Wi-Fi from your PC browser.
3. Tap **Download Median XL 2012 Patch (v005)** in Setup/Mods to download and SHA-256-verify `Patch_D2.mpq` automatically (or import your own copy).
4. Tap **Play** to join the live cross-play realm, play offline single-player, or host/join over local Wi-Fi.

---

## Platform Support

| Platform | Architecture | Status | How to Install |
|---|---|---|---|
| **Windows** | `x86_64` | Supported (Wyrd code-signed) | Unified Launcher `.exe` / `.7z` or standalone `.zip` |
| **Linux** | `x86_64` | Supported | Unified Launcher binary or standalone `.zip` |
| **Android** | `arm64-v8a` + `x86_64` (API 26+) | Supported (Standalone app) | Signed Universal `.apk` |
| **macOS** | `arm64` / `x86_64` | Planned (post-first beta) | CDN manifest & build matrix ready |

### Desktop Launch Flags

| Flag | Effect |
|---|---|
| *(none)* | **Default:** OpenGL renderer + `1068×600` in-game widescreen |
| `-w` | Run in a window |
| `-4:3` / `-nowide` | Classic `800×600` aspect ratio |
| `-nogl` | Software 2D renderer fallback |
| `-ns` | Mute audio on startup |

---

## Architecture Overview

| Directory | Purpose |
|---|---|
| `Source/` & `Redivivus/` | Native 1.14d C++ engine, OpenGL/software 2D renderer, desktop & Android touch/gamepad input, and Wave 1 QoL UI panels |
| `xplay/` | Pure-AGPL Rust cross-play library (`xplay-core`, `xplay-items`, `xplay-world`, `xplay-net`, `xplay-ffi`) — QUIC transport, TLS pinning, `0xE8` classic auth, D2R ↔ 1.14d translation, and `0xEC` mod-channel routing over C ABI v3 (`xplay/include/d2_xplay_client.h`) |
| `android/` | Standalone Android app wrapper, setup & Wi-Fi importer, CDN update notices, and SHA-256-verified Median v005 patch downloader |
| `tools/` & `desktop/` | Single-tag multi-platform release builder (`build-classic-release.sh`), CDN feed/manifest generator (`gen-classic-feeds.py`), and desktop packagers |

---

## Building From Source

All builds require a matching sibling `../d2-proto` checkout pinned to the commit recorded in each release's `manifest.json`.

<details>
<summary><b>Linux (x86_64)</b> — Clang 19, CMake, Ninja, SDL3, Rust 1.99.1</summary>

```sh
cmake -S . -B build-linux -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/linux-clang.cmake \
  -DD2_CLANG_SUFFIX=-19 -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DD2_XPLAY=rust -DD2_RELEASE_BUILD=ON \
  -DD2_SOURCE_URL=https://github.com/Nugwa628/mxl2012-classic \
  -DD2_SOURCE_COMMIT="$(git rev-parse HEAD)" \
  -DD2_REALM_HOST=<realm-host:port> \
  -DD2_REALM_TRUST=<realm-leaf-cert-sha256>
cmake --build build-linux --target d2_modern
desktop/package-linux.sh build-linux out-linux
```

</details>

<details>
<summary><b>Windows (x86_64 Cross-Build via Zig)</b> — Zig 0.17.0, cargo-zigbuild, Windows SDL3 3.4.12</summary>

Uses `cmake/desktop-zig.cmake` and `desktop/package-windows.sh`. See [`tools/build-classic-release.sh`](tools/build-classic-release.sh) for the complete reproducible multi-platform release invocation.

</details>

<details>
<summary><b>Android (arm64-v8a + x86_64)</b> — Android SDK, NDK 27.2.12479018, JDK 17+, SDL3 3.4.12, Mbed TLS 4.1.2</summary>

```sh
export ANDROID_SDK_ROOT=/path/to/android-sdk
android/get-mbedtls.sh "$ANDROID_SDK_ROOT/mbedtls-4.1.2"
export D2_MBEDTLS_DIR="$ANDROID_SDK_ROOT/mbedtls-4.1.2"
android/build-apk.sh --xplay=rust
```

Debug builds use the Android debug key only. Release builds (`android/build-apk.sh --release --xplay=rust`) refuse stubs and placeholders, produce a non-debuggable APK, and require `D2_SOURCE_URL`, `D2_SOURCE_COMMIT` (`git rev-parse HEAD` of a tree without uncommitted changes), `D2_REALM_HOST`, `D2_REALM_TRUST`, and a dedicated signing keystore (`D2_RELEASE_KEYSTORE`, `D2_RELEASE_KEY_ALIAS`, and password files — never `debug.keystore` and never D2Pocket's key). App identity is configured in [`android/app-identity.properties`](android/app-identity.properties).

</details>

<details>
<summary><b>Tests &amp; License Verification</b></summary>

```sh
cd xplay && cargo test --locked --offline
cargo deny --manifest-path xplay/Cargo.toml --locked --offline --config android/deny.toml check licenses bans sources
cargo deny --manifest-path xplay/Cargo.toml --locked --offline --config android/deny-desktop.toml check licenses bans sources
```

</details>

---

## License, Credits & Corresponding Source

This project is free software licensed as a whole under the **GNU Affero General Public License v3.0 or later (`AGPL-3.0-or-later`)**; see [`LICENSE`](LICENSE). Identified portions are licensed under **GPL-3.0 only** and are combined with it under Section 13 of both licences; see [`LICENSE-GPL-3.0.txt`](LICENSE-GPL-3.0.txt).

- Built upon the MIT-licensed work of **D2Pocket** and **Redivivus**, plus third-party C/C++ libraries, SDL3, Mbed TLS, and Rust crates. All upstream attributions and notices are preserved in [`NOTICE`](NOTICE), with full third-party licence texts in [`THIRD_PARTY_LICENSES.txt`](THIRD_PARTY_LICENSES.txt) (verified via `android/gen-third-party-licenses.py`).
- **Corresponding Source:** Complete matching source code and build scripts for every release are publicly available here at no charge under AGPLv3 Sections 6 and 13 (`D2_SOURCE_URL` populates [`android/SOURCE_OFFER.txt`](android/SOURCE_OFFER.txt), the Android **About** screen, and desktop menus).
- **Median XL 2012** by Brother Laz.

### Classic Warlock

Special thanks to **Legbreak** ([CaptainLegbreak](https://github.com/CaptainLegbreak)). Parts of the Classic Warlock and Reign of the Warlock client code — as well as the separately distributed open-source Classic Warlock art pack (excluding Blizzard-owned assets) — are adapted from his work and modified for this project:

- [Iblis-Engine](https://github.com/CaptainLegbreak/Iblis-Engine) (commit `515014b13e92bceeda884da80eb01051983c8fb1`), GNU General Public License v3.0
- [Iblis-2R-Debug](https://github.com/CaptainLegbreak/Iblis-2R-Debug) (commit `7b4dc083eff8a1782cb1411d35b40dcb6b419faf`), MIT

The GPL-3.0 parts remain under GPL-3.0 and are combined with this AGPL-3.0-or-later project under Section 13 of both licences; see [`LICENSE-GPL-3.0.txt`](LICENSE-GPL-3.0.txt) and [`NOTICE`](NOTICE).

Iblis-Engine builds on **D2MOO** by The Phrozen Keep community (MIT), **Iblis-Codex** by Legbreak (MIT), **SDL** by Sam Lantinga (zlib) and **zlib** by Jean-loup Gailly and Mark Adler (zlib).

<sub>Diablo, Diablo II, Lord of Destruction, Diablo II: Resurrected, and Blizzard Entertainment are trademarks of Blizzard Entertainment, Inc. This project is not affiliated with or endorsed by Blizzard Entertainment.</sub>
