# mxl2012-pocket

**A Diablo II 1.14d Median XL client for Android and desktop, built for our Median XL realm.**

`mxl2012-pocket` runs the rebuilt Diablo II: Lord of Destruction 1.14d engine natively (not an emulator and not a stream) and connects directly to our Median XL realm over QUIC so Android and desktop 1.14d players can play in the same games alongside Diablo II: Resurrected Median XL players.

## Bring your own game and mod files

This repository and its builds contain **no game data and no mod data**. Nothing from Blizzard Entertainment or Median XL is included or offered here.

To play, you need your own legally owned copy of:

- **Diablo II with Lord of Destruction, version 1.14d** (`.mpq` archives)
- **Median XL (classic 1.14d data files)** (`patch_d2.mpq`)

On Android, open `mxl2012-pocket` to copy your files over local Wi-Fi from your PC browser or from a folder on your phone, SD card, or USB stick.

## Built for this realm

- **Separate app beside D2Pocket:** `mxl2012-pocket` uses its own Android application ID (`com.d2pocket.mxl2012pocket`) and its own private data folder. It installs cleanly alongside D2Pocket (`com.d2pocket.app`) and never reads or modifies D2Pocket's files or saves.
- **Play on this realm:** Connects directly to the Median XL realm over QUIC with in-process item, state, and Page-6 charm-tab translation so shared heroes work across classic 1.14d and D2R clients.
- **Offline and local Wi-Fi play stay intact:** Single-player saves, mods, controller/touch play, bigger stash, and local Wi-Fi play remain available just as in D2Pocket 0.4.1.
- **Desktop and Android:** Supports Android (`arm64-v8a`, `x86_64`) as well as Linux and Windows desktop builds sharing the controller code (mouse, keyboard, and controller on desktop; touch and controller on Android).

## Build it yourself (Android)

You need the Android SDK, NDK `27.2.12479018`, JDK 17+, CMake, Ninja, Rust `1.99.1` with targets `aarch64-linux-android` and `x86_64-linux-android`, SDL `3.4.12` built for both ABIs, and Mbed TLS `4.1.2` (for local Wi-Fi play):

```sh
export ANDROID_SDK_ROOT=/path/to/android-sdk
android/get-mbedtls.sh "$ANDROID_SDK_ROOT/mbedtls-4.1.2"
export D2_MBEDTLS_DIR="$ANDROID_SDK_ROOT/mbedtls-4.1.2"
android/build-apk.sh
```

Debug builds are signed with the Android debug key only. Release builds (`android/build-apk.sh --release`) refuse the C++ stub and placeholders, produce a non-debuggable APK, and require `D2_SOURCE_URL`, `D2_REALM_HOST`, `D2_REALM_TRUST`, and a build-time signing keystore (`D2_RELEASE_KEYSTORE`, `D2_RELEASE_KEY_ALIAS`, and passwords; never auto-created and never D2Pocket's signing key). The display name and application ID are configured in one place: [`android/app-identity.properties`](android/app-identity.properties).

## License & Corresponding Source

`mxl2012-pocket` is free software licensed as a whole under the **GNU Affero General Public License v3.0 or later** (`AGPL-3.0-or-later`); see [`LICENSE`](LICENSE).

- The MIT notices of **D2Pocket** and **Redivivus**, third-party C/C++ libraries, SDL3, Mbed TLS, and all linked Rust crates are preserved in [`NOTICE`](NOTICE), with full third-party licence texts bundled in [`THIRD_PARTY_LICENSES.txt`](THIRD_PARTY_LICENSES.txt) (regenerated from `3rdparty/` and `xplay/Cargo.lock` via `android/gen-third-party-licenses.py`).
- **Corresponding Source:** The complete matching source code and build scripts for every release are offered at no charge under AGPLv3 Sections 6 and 13. The public source address is configured from the single `D2_SOURCE_URL` build setting (or `app.sourceUrl` in [`android/app-identity.properties`](android/app-identity.properties) once the repository is public), which populates [`android/SOURCE_OFFER.txt`](android/SOURCE_OFFER.txt), the Android **About** page, and the C++ menus. Release builds refuse to build unless `D2_SOURCE_URL` is set to a valid public URL.
- Crate license compliance is checked with `cargo deny` using [`android/deny.toml`](android/deny.toml).

Diablo, Diablo II, Lord of Destruction, Diablo II: Resurrected, and Blizzard Entertainment are trademarks of Blizzard Entertainment, Inc. This project is not affiliated with or endorsed by Blizzard Entertainment.
