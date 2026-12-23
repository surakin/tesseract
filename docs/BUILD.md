# Building Tesseract (development)

How to set up a dev machine and build Tesseract from source to hack on it. For
producing distributable installers (`.exe`/`.msix`/`.dmg`/`.deb`/`PKGBUILD`),
see [PACKAGING.md](../PACKAGING.md) instead — that's also where the Windows
MSIX packaging (`cmake/Msix.cmake`, `msix-stage`/`msix-pack`/`msix-sign`
targets, `TESSERACT_MSIX_*` cache vars) is documented.

## Prerequisites

All targets require a C++20-capable compiler (`CMAKE_CXX_STANDARD` is set to 20
globally) — MSVC needs `/std:c++20` (the default with recent Visual Studio),
and GCC/Clang need a version with full C++20 support (defaulted comparison
operators, etc.).

### Linux / Qt6

```bash
sudo apt install qt6-base-dev qt6-multimedia-dev ninja-build cmake \
                 libopus-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev
# also requires a Rust toolchain: rustup
```

Notes on the less obvious deps:

- **jemalloc** is compiled in-tree by `tikv-jemalloc-sys` (needs only a C compiler + `make`, already
  present for the C++ build) — no system `libjemalloc` package. It is the process allocator on Linux
  by default; opt out with `-DTESSERACT_ENABLE_JEMALLOC=OFF`.
- **qt6-multimedia-dev** powers MSC3245 voice-message playback via `QMediaPlayer`.
- **libopus-dev** is the Opus codec library; it is linked directly by both the Qt6 and GTK4 shells.
- **libgstreamer1.0-dev + libgstreamer-plugins-base1.0-dev** back the shared toolkit's off-thread
  GStreamer pipeline (animated-image and video decode, camera capture, screen capture, MatrixRTC
  call video) in both the Qt6 and GTK4 builds.
- No Go, Perl, or CMake-for-aws-lc toolchain is needed. `aws-lc-sys` (rustls's crypto provider) is
  built in-tree by its default cc builder from a C compiler alone — see *Build internals*.
  FFmpeg/`libavutil` is likewise not a build dep — `gst_hw_probe.cpp` only
  `dlopen`s a versioned `libavutil.so.N` at runtime (if present) to mute gst-libav's probe noise,
  and degrades silently when it is absent.
- **libsecret-1-dev** is optional but recommended on Linux: without it, session tokens fall back to
  plaintext storage. Install with `sudo apt install libsecret-1-dev`.
- **libwayland-dev + qt6-base-private-dev** are optional for the Qt6 build: together they enable
  xdg-activation-v1 Wayland window activation (correct window raising from notifications/links on
  Wayland compositors). The build degrades gracefully without them — xdg-activation is simply
  omitted. Install with `sudo apt install libwayland-dev qt6-base-private-dev`.
- For **GTK4** builds also install: `libgtk-4-dev`
  (the gstreamer packages above are already included; gst-plugins-base delivers the Opus decoder at runtime).
- The GTK4 system tray is a pure StatusNotifierItem D-Bus implementation, so no
  appindicator/GTK3 package is needed.

### macOS / AppKit

```bash
brew install ninja cmake resvg   # resvg renders the app icon; without Homebrew: cargo install resvg
xcode-select --install   # Xcode Command Line Tools
# Rust toolchain + native macOS targets (pick the one matching the preset):
#   rustup toolchain install stable
#   rustup target add aarch64-apple-darwin   # Apple Silicon
#   rustup target add x86_64-apple-darwin    # Intel
```

No Go or Perl toolchain is needed (see the note under the Linux prerequisites above).

libopus is not taken from Homebrew: its bottle targets the build machine's own
macOS, and dyld refuses to load it below that version. The first configure
fetches libopus v1.5.2 (network access needed) and builds it for the 13.3
deployment target into `build/<preset>/opus/` (`cmake/MacOpus.cmake`); later
configures reuse it. To use your own build instead, export `OPUS_LIB_DIR` to a
directory holding `libopus.dylib` and `pkgconfig/opus.pc` (single-arch presets only).

#### Developer ID signing (DMG)

By default the app and DMG are ad-hoc signed. Cache variables (ui/macos/CMakeLists.txt):

- `TESSERACT_MAC_CODESIGN_IDENTITY`: e.g. `Developer ID Application: Name (TEAMID)`. Signs the app with the hardened runtime and `ui/macos/Tesseract.entitlements.in`, and the DMG. The entitlements grant microphone, camera and location, which the hardened runtime otherwise blocks.
- `TESSERACT_MAC_DEVID_PROVISIONING_PROFILE`: Developer ID `.provisionprofile` embedded in the bundle. Needs the identity above and `TESSERACT_MAC_TEAM_ID`, which then add the `application-identifier` and team entitlements. Without it the DMG has no data-protection keychain access and keeps sessions in the login keychain, which the App Store edition cannot read; with it both editions share one keychain and sessions carry over.
- `TESSERACT_MAC_NOTARIZE_PROFILE`: `notarytool` keychain profile; enables the `notarize` target and requires the identity above.
- `TESSERACT_MAC_NOTARIZE_KEYCHAIN`: optional keychain file holding that profile (`--keychain`); empty = default keychain.

Locally: run `xcrun notarytool store-credentials tesseract-notary` once, then

```bash
cmake --preset macos-appkit-arm64-release \
  -DTESSERACT_MAC_CODESIGN_IDENTITY="Developer ID Application: Name (TEAMID)" \
  -DTESSERACT_MAC_NOTARIZE_PROFILE=tesseract-notary
cmake --build build/macos-appkit-arm64-release --target package notarize
```

CI (`.github/workflows/package.yml`, both macOS jobs) signs and notarizes when all of these are set, and builds the ad-hoc DMG otherwise: secrets `TESSERACT_MAC_DEVELOPER_ID_P12` (base64 .p12 with the certificate, key and intermediate), `TESSERACT_MAC_DEVELOPER_ID_P12_PASSWORD`, `APPSTORE_API_KEY_ID`, `APPSTORE_API_ISSUER_ID`, `APPSTORE_API_KEY_P8`, and repository variable `TESSERACT_MAC_CODESIGN_IDENTITY`.

### Windows / Win32

Requires Visual Studio (or the standalone Build Tools) with the "Desktop
development with C++" workload, plus Ninja, CMake, and a Rust toolchain
(`rustup`).

`cmake --preset windows-debug` works from a plain terminal — no Developer
Command Prompt needed. `cmake/MsvcAutoVcvars.cmake` locates the MSVC install
via `vswhere` and applies its `vcvarsall.bat x64` environment before
`project()` runs, since the Ninja generator (unlike the Visual Studio
generators) doesn't activate MSVC on its own. It's a no-op if a dev shell is
already active or `cl.exe` is already on `PATH`, so running from a Developer
Command Prompt still works exactly as before.

### Windows from Linux (compile check)

The `windows-xwin-*` presets cross-compile the Win32 build from Linux with
`clang-cl` + `lld-link` against the MSVC ABI. They use a Microsoft CRT and
Windows SDK downloaded by [xwin](https://github.com/Jake-Shadle/xwin). The
whole stack builds and links, including the calls stack. This catches
Win32-shell compile and link errors without a Windows machine. Release
artifacts are still built natively on Windows CI.

```bash
# Arch: clang lld llvm; Debian/Ubuntu: clang clang-tools lld llvm
cmake/toolchains/xwin-setup.sh --accept-license   # once; ~1.1 GB download
cmake --preset windows-xwin-debug
cmake --build build/windows-xwin-debug            # → ui/windows/Tesseract.exe
```

The setup script installs `xwin` and the `x86_64-pc-windows-msvc` Rust target,
then unpacks the CRT and SDK into `~/.cache/xwin/splat`. Set `XWIN_ROOT` to use
another location. Running it means accepting Microsoft's license for those
components. The script also restores the mixed-case C++/WinRT header names that
xwin leaves out, and creates a venv with `resvg-py` for the icon generator.

The target is MSVC rather than MinGW because `webrtc-sys` links LiveKit's
prebuilt `libwebrtc`, and that library only ships built with MSVC. Notes:

- On this path, the root `CMakeLists.txt` gives Cargo its settings through
  environment variables. It does not write `.cargo/config.toml`, so your own
  config is left alone.
- MSIX packaging is skipped.
- `tesseract_tests.exe` also builds. With Wine registered as a binfmt
  handler, Catch2's test discovery runs it during the build. Wine has no
  DirectComposition, so tests that create a D2D canvas fail under Wine. Don't
  use `ctest` here as a pass/fail signal.

## Calls / MatrixRTC

Native voice and video calls via LiveKit/WebRTC are built by default on every
platform — there is no opt-in flag.

**Linux** — one extra package beyond the base prerequisites above:

```bash
sudo apt install libxtst-dev libxcb-composite0-dev libxcb-xfixes0-dev  # Ubuntu/Debian
# sudo dnf install libXtst-devel libxcb-devel                           # Fedora/RHEL
```

`libxtst-dev` provides XTest/XRecord headers required by livekit-webrtc's Linux
screen-capture backend; the XCB ones are used to share a single window under X11.
The tests for that need `Xvfb` and are skipped without it.

**macOS** — no extra `brew install` needed. All required frameworks
(CoreAudio, CoreMedia, CoreVideo, IOKit, IOSurface, Metal, VideoToolbox) are part of
the Xcode SDK. ScreenCaptureKit (screen sharing) is weak-linked and requires macOS
12.3 or later; it is silently absent and screen sharing is disabled on older versions.
`opus` is already listed in the base prerequisites above.

**Windows** — no extra prerequisites beyond the standard toolchain.

**First-build download** — `cargo build` downloads a prebuilt `libwebrtc.a`
(~150 MB) during the first build on every platform. Internet access is
required. Subsequent builds use the cached copy.

## Presets

All presets live in `CMakePresets.json`:

`windows-debug`, `windows-release`, `windows-xwin-debug`,
`windows-xwin-release` (Linux host, see above), `linux-debug`, `linux-release`,
`linux-tidy` and `windows-xwin-tidy` (clang-tidy databases, below),
`macos-appkit-arm64-debug`, `macos-appkit-arm64-release`,
`macos-appkit-x86_64-debug`, `macos-appkit-x86_64-release`,
`macos-appkit-appstore` (universal Mac App Store, below).

The `linux-*` presets configure and build both the GTK4 and Qt6 UIs from a
single configure (`TESSERACT_UI=linux`), producing
`ui/linux-qt/tesseract` and `ui/linux-gtk/tesseract` side by side in the same
build tree. This dual-backend mode is dev-only — its `install`/`package`
targets are disabled since both backends would otherwise fight over the same
install destinations; reconfigure with a single-backend `-DTESSERACT_UI=`
override (below) to install or package.

**Override UI selection:** `-DTESSERACT_UI=gtk|qt6|win32|macos|linux`
(`linux` builds both GTK4 and Qt6; otherwise auto-detected from platform).
Pass this alongside a `linux-*` preset (e.g. `-DTESSERACT_UI=qt6`) to build
and install/package a single Linux backend instead of both.

**Compiler:** on Linux/BSD, `clang`/`clang++` are preferred over GCC when both
are installed (`-DTESSERACT_PREFER_CLANG=OFF` opts out). An explicit
`CC`/`CXX`, `-DCMAKE_CXX_COMPILER=` or a toolchain file always wins. An
existing build directory keeps its cached compiler, so switch with
`cmake --preset <name> --fresh`.

### macOS release stripping and symbolication

Release builds on macOS compile with `-gline-tables-only` (C++ and Rust). After
linking, `dsymutil` writes `<build>/ui/macos/Tesseract.app.dSYM`, then
`strip -x` drops local symbols from `Tesseract.app/Contents/MacOS/Tesseract`
(before codesigning, so the DMG ships the stripped binary). Keep the `.dSYM`
for every build you distribute: it is the only way to symbolicate that build's
crash reports. CI keeps it as a workflow artifact (`Tesseract-<version>-<arch>.dSYM.zip`,
90 days), not a release asset.

Both steps are controlled by `TESSERACT_MAC_STRIP`, which defaults to ON only
under GitHub Actions. Local builds make no dSYM and keep the executable
unstripped; pass `-DTESSERACT_MAC_STRIP=ON` to get CI's behaviour. An existing
build directory keeps its cached value, so reconfigure it with
`-DTESSERACT_MAC_STRIP=OFF` if it was configured before this default changed.

The App Store `.pkg` additionally embeds Apple `.symbols` (generated from the
dSYM with `xcrun symbols`) through `productbuild`'s undocumented
`--symbolication` option, so App Store Connect can symbolicate crash reports
itself. Keep the `.dSYM` anyway in case it doesn't.

To symbolicate a crash log by hand, match the UUID (`dwarfdump -u`) and use
the load address from the report header (or the crash log's binary image
list):

```bash
atos -o Tesseract.app.dSYM/Contents/Resources/DWARF/Tesseract \
     -arch arm64 -l <load address> <frame addresses>
```

## Mac App Store

`-DTESSERACT_MAC_APP_STORE=ON` (or the `macos-appkit-appstore` preset, a
universal arm64 + x86_64 build) builds the sandboxed App Store edition: App Sandbox entitlements
(`ui/macos/Tesseract-AppStore.entitlements.in`), App Store signing, no
self-update checks, and a one-time move of an existing DMG install's data into
the sandbox container (`ui/macos/container-migration.plist`; the data is moved,
so a DMG install on the same Mac starts empty afterwards). It cannot be combined
with `TESSERACT_ENABLE_CRASH_HANDLER`.

The universal preset needs both Rust targets (`rustup target add
aarch64-apple-darwin x86_64-apple-darwin`). One build tree holds both
architectures: Corrosion builds the arm64 Rust archive, a custom target builds
the x86_64 one, and the two are `lipo`'d together
(`cmake/MacUniversal.cmake`), so expect roughly double the disk footprint of a
single-arch build. libopus is built once per architecture and `lipo`'d into
a universal dylib; `OPUS_LIB_DIR` is ignored here.

Cache variables:

- `TESSERACT_MAC_APPSTORE_APP_IDENTITY`: "Apple Distribution: Foo (TEAMID)".
- `TESSERACT_MAC_APPSTORE_INSTALLER_IDENTITY`: "3rd Party Mac Developer Installer: Foo (TEAMID)".
- `TESSERACT_MAC_PROVISIONING_PROFILE`: path to the `.provisionprofile`, embedded in the bundle.
- `TESSERACT_MAC_TEAM_ID`: prefix of the `application-identifier` entitlement (also used by the DMG build, see above).
- `TESSERACT_MAC_BUILD_NUMBER`: `CFBundleVersion`; App Store Connect rejects a repeated one (default: the project version).

With none of the identities set, the build signs ad-hoc with the sandbox
entitlements only, which is enough to test sandbox behaviour locally without
certificates. With the app identity, profile and team id set, the bundle is
signed for distribution; adding the installer identity defines the
`appstore-pkg` target, which runs `productbuild` and `pkgutil --check-signature`
to produce `Tesseract-<version>-appstore.pkg` in the build directory. CMake
stops there: CI validates and uploads it (`package.yml` `macos-appstore`,
`publish-release.yml` `appstore`, which needs a tag-push `package.yml` run).
For a TestFlight build without tagging, run Build Platform with
`macos_appstore_upload`. `ITSAppUsesNonExemptEncryption` in the
Info.plist must match your export-compliance answer in App Store Connect.

## Static analysis (clang-tidy)

`.clang-tidy` holds the check set. clang-tidy needs real translation units, so
it uses its own build tree: the `linux-tidy` preset (and `windows-xwin-tidy` for
the Win32 shell) turns off unity builds and PCH, otherwise
`compile_commands.json` lists `Unity/` stubs instead of sources.

```bash
scripts/clang-tidy.py                                   # all of client/, ui/, tests/cpp/
scripts/clang-tidy.py ui/shared/views --checks='bugprone-*'
scripts/clang-tidy.py --preset windows-xwin-tidy ui/windows
```

The script configures the preset, builds only the generated headers (cxx
bridge, icons, XDG protocol), runs `run-clang-tidy` and writes `raw.txt` and a
de-duplicated `summary.txt` (counts per check and directory) to
`build/<preset>/clang-tidy/`. `--fix` applies fix-its; run it on a clean tree and
review the diff. Non-unity builds also surface missing `#include`s that unity
batching and PCH hide, reported as `clang-diagnostic-error`.

The tree is kept at zero findings and gated twice: the `clang_tidy_check` ctest
(only registered in a non-unity, non-PCH tree, so
`ctest --test-dir build/linux-tidy -R clang_tidy_check`; it assumes the generated
headers exist, i.e. the tree has been built) and the `clang-tidy` CI workflow
(`.github/workflows/tidy.yml`, pinned to LLVM 23). The Win32 shell is checked
locally with `windows-xwin-tidy`. Disable a check only in `.clang-tidy`, with the
reason in its header comment.

## Build internals

- **Corrosion** (the CMake↔Cargo bridge) is fetched automatically via
  `FetchContent` — no global install needed.
- **SQLite** is compiled in-tree via matrix-sdk's `bundled-sqlite` feature.
- **TLS** uses rustls — no system OpenSSL required. Its crypto provider (`aws-lc-rs`) compiles its
  C/asm sources in-tree with `aws-lc-sys`'s default cc-based builder: a C compiler is the only
  requirement (no CMake, Go, Perl, or — on non-Windows — NASM). On Windows/MSVC the root
  `CMakeLists.txt` sets `AWS_LC_SYS_PREBUILT_NASM=1` so the vendored prebuilt NASM objects are used
  instead of a local NASM install.
- **OAuth callback** — the RFC 8252 loopback redirect listener is matrix-sdk's own `local-server`
  feature (axum-based); Tesseract runs no separate HTTP server of its own.
- **Allocator** — on Linux the SDK links jemalloc as a `#[global_allocator]`,
  built with `unprefixed_malloc_on_supported_platforms` so it also interposes
  `malloc`/`free` for the C++ side (Qt/GTK, bundled SQLite, GStreamer). It is
  configured with `background_thread:true,dirty_decay_ms:5000,muzzy_decay_ms:5000`
  so freed pages are returned to the OS instead of piling up in glibc arenas.
  Gated on `TESSERACT_ENABLE_JEMALLOC` (default `ON`, Linux only — inert on
  macOS/Windows).

### Link strategy

The three archives (`tesseract_sdk_bridge_cxx`, `tesseract_client`,
`tesseract_sdk_ffi-static`) have a circular dependency through the FFI. They are
linked with `WHOLE_ARCHIVE` to guarantee all symbols are present regardless of
link order.

### Build-directory size

- **Cargo incremental compilation** is off by default for the Rust SDK crate.
  Its cache costs several GB per build directory, and cargo never deletes the
  cache of a superseded configuration (any env/flag change starts a fresh
  one). `-DTESSERACT_CARGO_INCREMENTAL=ON` turns it back on for faster
  rebuilds while iterating on `sdk/src/*.rs`.
- **Rust LTO** is off by default, except in the `macos-appkit-appstore` preset
  (`thin`). `-DTESSERACT_RUST_LTO=ON` builds the Rust SDK crate with fat LTO in
  release builds, cutting its archive from ~800 MB to ~100 MB per copy at the
  cost of a much slower, more memory-hungry Rust build. `-DTESSERACT_RUST_LTO=thin`
  uses thin LTO with one codegen unit per crate, which builds in parallel across crates.
- **Compressed debug info** (Linux): object files build with `-gz=zlib` and
  executables link with `--compress-debug-sections=zlib`. Every UI and test
  executable carries the whole Rust archive's debug info, so this roughly
  halves Debug executables. gdb, lldb and addr2line read it transparently.
- **Stale cargo artifacts** still accumulate under `<build>/cargo/build/` when
  the crate's configuration changes, as old `libtesseract_sdk_ffi-<hash>.a`
  copies (~2 GB each in Debug). Delete all but the newest, or use
  `cargo sweep`.

### CI Rust cache

Every workflow job that builds Rust caches its Cargo output with
`Swatinem/rust-cache`. A failed job saves nothing, so a cache never holds the
output of a half-finished build. The key is the job id (or `shared-key`), the
toolchain and a hash of `Cargo.lock`; a saved key is never overwritten, and a
new `Cargo.lock` falls back to the latest cache of the same job.

A run can only restore caches saved on its own ref or on the default branch
(`development`), so PRs and tag builds start from whatever `development` holds.
`prime-rust-cache.yml` runs nightly on `development` and builds only the Rust
SDK (`cargo-build_tesseract_sdk_ffi`, no C++) for every build type that uses
the cache, to keep that cache warm. Its jobs mirror their consumers' job ids or
`shared-key`, `workspaces` target dir, toolchain and CMake configure arguments;
the key only matches when all of these do, so update it together with any of
`compile-check.yml`, `package.yml`, `build-platform.yml` and `test.yml`.
`update-screenshots.yml` uses its own keys and is not primed.

### Warnings are errors

First-party C/C++/Objective-C++ targets (`client/`, `ui/`, `tests/`) build with
`-Wall -Wextra -Werror` (`/W4 /WX` on MSVC and clang-cl), in every
configuration; `cmake/Warnings.cmake` applies it and skips third-party code.
`-Wmissing-field-initializers` and its designated-initializer variant are off.
The Rust crate denies warnings through `[workspace.lints.rust]` in
`Cargo.toml`. A newer compiler that adds warnings can be built with
`-DTESSERACT_WARNINGS_AS_ERRORS=OFF`, which keeps the C++ warnings visible but
not fatal (the Rust `deny` stays).

### Feature options

`-DTESSERACT_ENABLE_SILENT_RECOVERY_SETUP=OFF` (default `ON`) brings back the
encryption setup dialog for accounts without recovery. With it on, Tesseract
sets recovery up by itself, keeps the key in the OS secure storage until the
user saves it, reminds them to save it, and unlocks a re-signed-in device with
the stored key.

`-DTESSERACT_ENABLE_REQUEST_LOG=ON` (default `OFF`) compiles in a debugging
aid, the homeserver request timing log (the Rust `request_log` Cargo feature,
which the option drives). It stays inert until the app is launched with
`TESSERACT_REQUEST_LOG=1` (writes `request_timings.log` beside the account
stores) or `TESSERACT_REQUEST_LOG=<file>`: one line per request (time, method,
endpoint, status, duration, requests in flight, sizes) and a per-endpoint
summary every 10 s.

`-DTESSERACT_ENABLE_SERVER_BROWSER=OFF` (default `ON`) removes the login view's
"Find a server" browser, the community homeserver list it fetches, and the
`Client::load_server_list` API (and the Rust `server_browser` Cargo feature,
which the option drives). "Create an account" with an empty homeserver
field then goes straight to the default homeserver (matrix.org).

`-DTESSERACT_ENABLE_SMOKE_MODE=ON` (default `OFF`; needs
`TESSERACT_ENABLE_LEGACY_LOGIN=ON`) adds the `--smoke-test=<result.json>`
launch option used by the smoke workflow, see [Smoke test](#smoke-test). Keep
it off for release builds.

`-DTESSERACT_WITH_ENGINE=ON` (default `OFF`; temporary, for the 3D call room experiment, a very early
prototype: see [3d/README.md](3d/README.md); a build with it still keeps the feature off until
Settings → Advanced → Experimental → "Enable 3D calls" is ticked) clones the 3D engine from
`TESSERACT_ENGINE_GIT_REPOSITORY` at `TESSERACT_ENGINE_GIT_TAG` (default
a pinned engine commit; `main` also works), builds it as a shared library in
`<build>/engine/` with the engine's own build tool `vsebuild` and puts its SDK in
`<build>/engine-sdk/` (`cmake/Engine.cmake`, `cmake/BuildEngine.cmake`). The `engine_load` ctest loads it and checks its ABI.

The engine's own prerequisites are in its `BUILD.md`; it needs Clang 18 or GCC 13 or newer on Linux (x86-64 only). Two more
matter on a fresh machine: on Windows the **Vulkan SDK** (set `ENGINE_VULKAN_SDK` or `VULKAN_SDK`, or install it under
`C:\VulkanSDK\`; without it the engine builds its Direct3D 12 backend only), and on every platform `slangc` **exactly
v2026.18.2** on `PATH` (or `ENGINE_SLANGC`), which re-mints the shaders (without it the engine uses its committed outputs). The CI workflows install
both through `.github/actions/engine-tools`. A universal macOS build compiles the engine once per architecture; on Apple silicon
the x86-64 one needs Rosetta 2.

### Unity builds and precompiled headers

`-DTESSERACT_UNITY_BUILD=OFF` (default `ON`) disables CMake's unity build
(`CMAKE_UNITY_BUILD`), which batches several `.cpp` files per translation unit
to cut redundant header parsing across a full build. Combined with the
existing `-DTESSERACT_ENABLE_PCH=OFF` toggle (default `ON`, see the option's
comment in the root `CMakeLists.txt`), both can be turned off independently to
debug a build issue that might stem from batching (a leaked macro, an
unexpectedly reordered `#include`) rather than being a real code error. A
few source files are excluded from unity batching via
`SKIP_UNITY_BUILD_INCLUSION` where merging them provides no benefit or is
untested (e.g. `ui/shared/tk/svg.cpp`'s single-header-library implementation
block, and the two Qt6 files that `#include` their own AUTOMOC-generated
`.moc`).

## Tests

- The cxx bridge is excluded from the Rust test build via `#[cfg(not(test))]`, so
  `cargo test -p tesseract-sdk-ffi` needs no C++ toolchain.
- Catch2 is fetched automatically. Each `TEST_CASE` is registered as a separate
  ctest test. The `tesseract_tests` executable links the full stack (Rust SDK +
  bridge + client lib) with the same `WHOLE_ARCHIVE` pattern as the UI targets.

See [CLAUDE.md](../CLAUDE.md) for the day-to-day configure/build/test command loop.

### Smoke test

`.github/workflows/smoke.yml` runs the real app against a throwaway Synapse:
each shell is launched five times on one isolated profile. Phase `fresh`
signs in with a password, syncs, shows a message another user sent, sends a
reply in a plain room and another in an encrypted room; the server confirms the
plain reply arrived, the encrypted one arrived only as `m.room.encrypted`, and
the app registered one device. Phase `features` relaunches on the stored
session, opens the seeded room and checks the events the bot posted, the
room-list previews and unread counts, and the edits, deletes, reactions, replies,
pins, uploads, read receipt, new room and `/dm` the app sends; the server
confirms each action, and the app stays signed in. Phase `restore` starts without credentials and
must come back signed in from the stored session, exchange a new ping and
reply, then sign out; the server confirms the device is gone. Phase
`signed-out` must show the login view and stay signed out. Phase `sso` signs
in through single sign-on: the app writes its sign-in URL to a file, `run.py`
walks the redirect chain by hand (`sso_browser.py`), the app must sync, sign
out, and leave no device and no login token in its log. After `fresh`,
`run.py` also requires every `session.json` in the profile to hold only the
`{"v":2}` marker, so a session that fell back to plaintext instead of the OS
secret store fails the run. The Linux job turns the accessibility bridge on
and unlocks a real keyring (`linux_session.sh`). All three jobs gate. The app
only accepts `https://` homeservers, so CI makes a throwaway CA
(`make_ca.py`), trusts it in the OS store and serves Synapse with a
certificate it signed.

- App side: build with `-DTESSERACT_ENABLE_SMOKE_MODE=ON`;
  `ui/shared/app/SmokeDirector.h` runs the steps of the phase picked by
  `TESSERACT_SMOKE_PHASE` (`fresh` by default, `features`, `restore`, `signed-out`, `sso`) and
  writes `{ok, failed_step, error, step_ms}` to the `--smoke-test=` file.
  Inputs come from `TESSERACT_SMOKE_HOMESERVER`, `_USER`, `_PASSWORD`
  (`fresh` only), `_ROOM_ID`, `_PING`, `_PONG` and, for `fresh`,
  `_E2EE_ROOM_ID` and `_E2EE_PONG`; `features` takes `TESSERACT_SMOKE_FEATURES_FILE`
  (the manifest `run.py` writes to `<root>/features.json`); `sso` takes `_HOMESERVER` and
  `TESSERACT_SMOKE_SSO_URL_FILE` (where the app writes the sign-in URL).
- Server side: `scripts/ci/smoke/` (Python standard library only, Synapse pinned
  in `requirements.txt`): `synapse_up.py` starts Synapse plus a
  fake OpenID provider (`mock_oidc.py`, `http://127.0.0.1:8449`, registered as
  the "Smoke SSO" identity provider; needs the `matrix-synapse[oidc]` extra,
  already in `requirements.txt`), `run.py` seeds a user and rooms, runs one
  shell through the five phases and checks the server after each.
  `ctest -R smoke_scripts_unittest` runs the harness's offline Python tests. `--isolate` keeps the app off a real profile: `xdg` / `windows`
  point its config/data/cache variables into the work dir; `profile` (macOS)
  uses `--profile=` instead, since a relocated `HOME` leaves macOS without a
  login keychain and the first keychain write blocks on a dialog.
- To try it by hand, follow the steps in `smoke.yml`'s Linux job: make the CA,
  trust it (`update-ca-certificates` / `security add-trusted-cert` /
  `certutil -addstore Root`), start Synapse, then run `run.py ... -- <app>`.
  Linux and macOS run Synapse natively; Windows runs it inside WSL2, with WSL's
  firewall and localhost relay turned off and a `netsh` port proxy from
  `127.0.0.1:8448` (Synapse) and `8449` (fake provider) to the distro, and Synapse and the app in one step so the
  distro stays up.
