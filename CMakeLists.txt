cmake_minimum_required(VERSION 3.30)

# Must run before project()/enable_language(): locates and applies the MSVC
# dev environment (vcvarsall) on Windows so the Ninja generator can find
# cl.exe et al. without a Developer Command Prompt. No-op off Windows or when
# already in a dev environment. See cmake/MsvcAutoVcvars.cmake.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/MsvcAutoVcvars.cmake)

# Picks clang over GCC on Linux when both are installed (see the file for the
# opt-outs). Must also run before project().
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/PreferClang.cmake)

project(Tesseract VERSION 0.9.12 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Generate version.h from the project() version so C++ code can read it
# without any hardcoding.  The output lands in the build tree so it is
# never accidentally committed.
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/client/include/tesseract/version.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/include/tesseract/version.h"
)

# Generate the Linux .desktop file with the project version substituted in,
# so X-AppImage-Version never drifts from project(... VERSION ...).  The Qt6
# and GTK shells install this generated copy (see their CMakeLists).
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/tesseract.desktop.in"
    "${CMAKE_CURRENT_BINARY_DIR}/packaging/tesseract.desktop"
    @ONLY
)

# RFC 2822 timestamp for the Debian changelog entry header.
string(TIMESTAMP PACKAGE_DATE "%a, %d %b %Y %H:%M:%S +0000" UTC)

# Debian changelog — generated to the build tree so the source tree stays
# clean; packaging/debian/rules copies it into debian/ during dpkg-buildpackage.
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/debian/changelog.in"
    "${CMAKE_CURRENT_BINARY_DIR}/packaging/debian/changelog"
    @ONLY
)

# Arch PKGBUILD — generated in-source so `cp packaging/arch/PKGBUILD .` works
# without needing to reference the build tree.
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/arch/PKGBUILD.in"
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/arch/PKGBUILD"
    @ONLY
)

# Flatpak manifest — generated in-source so `flatpak-builder ...
# packaging/flatpak/io.github.surakin.Tesseract.yml` works directly without
# needing to reference the build tree. Only the `tesseract` module's git
# `tag:` depends on the project version; everything else is static.
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/flatpak/io.github.surakin.Tesseract.yml.in"
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/flatpak/io.github.surakin.Tesseract.yml"
    @ONLY
)

# PACKAGING.md — generated in-source so it stays readable in the repo without
# requiring a build.  Edit PACKAGING.md.in; this file is overwritten by CMake.
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/PACKAGING.md.in"
    "${CMAKE_CURRENT_SOURCE_DIR}/PACKAGING.md"
    @ONLY
)

# winget manifests — generated to the build tree, unlike PACKAGING.md above.
# `winget validate`/`wingetcreate submit` don't filter by extension: they try
# to parse every file in the given directory as a manifest and refuse any
# subdirectory outright, so the directory handed to those tools must contain
# *only* the three manifest files — it can't also hold README.md or the .in
# templates the way packaging/winget/ does. Edit the .in files, not these.
foreach(_tesseract_winget_manifest
    Tesseract.Matrix.yaml
    Tesseract.Matrix.installer.yaml
    Tesseract.Matrix.locale.en-US.yaml
)
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/winget/${_tesseract_winget_manifest}.in"
        "${CMAKE_BINARY_DIR}/winget/${_tesseract_winget_manifest}"
        @ONLY
    )
endforeach()

# OBJCXX must be enabled at root scope; enabling it from a subdirectory leaves
# CMAKE_OBJCXX_COMPILE_OBJECT unset in CMake 4.x.
if(APPLE)
    enable_language(OBJCXX)

    # Corrosion adds the Rust library's `-lSystem` next to the one the compiler
    # driver already passes, and Xcode 15+'s ld warns about the duplicate. The
    # flag is unknown to the older ld, so only use it where the linker has it.
    include(CheckLinkerFlag)
    check_linker_flag(CXX "LINKER:-no_warn_duplicate_libraries"
        TESSERACT_LD_NO_WARN_DUPLICATE_LIBRARIES)
endif()

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
set(TESSERACT_UI "auto" CACHE STRING
    "UI backend to build: auto | win32 | gtk | qt6 | macos | linux (gtk+qt6 both)")

set(TESSERACT_GITHUB_REPO "surakin/tesseract" CACHE STRING
    "GitHub 'owner/repo' slug used for update checking (e.g. acme/tesseract). \
Leave empty to disable update checks.")

set(TESSERACT_AUR_PACKAGE "" CACHE STRING
    "AUR package name used for update checking via the AUR RPC API (e.g. tesseract-matrix). \
Mutually exclusive with TESSERACT_GITHUB_REPO — leave empty to disable AUR-based update checks.")

# Precompiled headers. A target's PCH is rebuilt (and every TU in it
# recompiled) whenever any header it contains changes, so the per-target PCH
# lists below hold ONLY stable, heavy system / third-party headers — never
# project or cxx-generated headers. Toggle off to debug PCH-related build
# issues or to profile minimal rebuilds.
option(TESSERACT_ENABLE_PCH "Use precompiled headers to speed up C++ builds" ON)

option(TESSERACT_ENABLE_LEGACY_LOGIN
    "Enable legacy username/password (m.login.password) login as a fallback for homeservers without OIDC/MAS"
    ON)

# The login view's "Find a server" browser (community homeserver list, fetched
# from the network). OFF removes it and the Client list API; sign-in then goes
# straight to the default homeserver (matrix.org) when the field is empty.
option(TESSERACT_ENABLE_SERVER_BROWSER
    "Enable the login view's \"Find a server\" browser (community homeserver list)"
    ON)

# Accounts without recovery get it set up without a dialog; the key is held in
# the OS secure storage until the user saves it. OFF restores the setup dialog.
option(TESSERACT_ENABLE_SILENT_RECOVERY_SETUP
    "Set up encryption recovery automatically and remind the user to save the key, instead of asking up front"
    ON)

# Experimental — off by default while the feature is staged. See the usage
# site below (near TESSERACT_ENABLE_LEGACY_LOGIN's corrosion_set_features
# call) for what turning it on actually wires up.
# Debugging aid: per-request timing log (see sdk/src/request_log.rs). Compiled in
# only when ON; it still does nothing until the app is launched with
# TESSERACT_REQUEST_LOG=1 (or a file path) in its environment.
option(TESSERACT_ENABLE_REQUEST_LOG
    "Compile in the homeserver request timing log (activated at run time by TESSERACT_REQUEST_LOG)"
    OFF)

option(TESSERACT_ENABLE_CRASH_HANDLER
    "Enable the optional local crash handler (writes a stack trace to disk if the app crashes; still opt-in per-user via Settings once built)"
    OFF)

# Mac App Store edition: App Sandbox entitlements, App Store signing and a
# signed .pkg (see cmake/AppStore.cmake and docs/BUILD.md). The crash handler
# writes outside the sandbox container, so the two are mutually exclusive.
option(TESSERACT_MAC_APP_STORE "Build a sandboxed Mac App Store edition (.pkg)" OFF)
if(TESSERACT_MAC_APP_STORE)
    if(NOT APPLE)
        message(FATAL_ERROR "TESSERACT_MAC_APP_STORE is only valid on macOS")
    endif()
    if(TESSERACT_ENABLE_CRASH_HANDLER)
        message(FATAL_ERROR
            "TESSERACT_MAC_APP_STORE cannot be combined with TESSERACT_ENABLE_CRASH_HANDLER")
    endif()
    # C++ only: GIF search sends one fixed Klipy customer_id instead of a
    # per-user hash (RoomPane).
    add_compile_definitions(TESSERACT_MAC_APP_STORE_ENABLED)
endif()

# Temporary (3D call room experiment): build the 3D engine from its own
# repository and expose its C API (cmake/Engine.cmake). Off by default: a build
# that turns it on still keeps the feature off until the user ticks "Enable 3D
# calls" in Settings -> Advanced.
option(TESSERACT_WITH_ENGINE
    "Build the 3D engine from its repository (experimental, cmake/Engine.cmake)"
    OFF)
if(TESSERACT_WITH_ENGINE)
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Engine.cmake)
endif()

# Route the process allocator through jemalloc. Linux-only (see the usage site
# below); ignored on macOS/Windows. On by default because stock glibc malloc
# retains freed memory aggressively under this app's thread count, inflating
# RSS far above the live heap.
option(TESSERACT_ENABLE_JEMALLOC
    "Route the process allocator through jemalloc (Linux only)"
    ON)

# Packaging builds (Flatpak in particular, which has no network access at
# configure time) don't run ctest, so there's no reason to FetchContent
# Catch2 or compile tests/ at all for them.
option(TESSERACT_BUILD_TESTS "Build the Catch2 C++ test suite (tests/)" ON)

# CI-only deterministic UI fixture used by the screenshot workflow.  Keep this
# off for every normal developer/package build so production binaries contain
# neither the demo data nor the screenshot command-line entry point.
option(TESSERACT_ENABLE_SCREENSHOT_MODE
    "Enable the deterministic screenshot fixture and capture entry point"
    OFF)
if(TESSERACT_ENABLE_SCREENSHOT_MODE)
    add_compile_definitions(TESSERACT_SCREENSHOT_MODE_ENABLED)
endif()

# CI-only end-to-end smoke run (smoke.yml): the real shell logs in to a
# homeserver, receives and sends a message, writes a result file and exits.
# Off for every normal developer/package build so production binaries carry
# neither the director nor the --smoke-test entry point. Needs password login.
option(TESSERACT_ENABLE_SMOKE_MODE
    "Enable the CI smoke-test entry point (--smoke-test)"
    OFF)
if(TESSERACT_ENABLE_SMOKE_MODE)
    if(NOT TESSERACT_ENABLE_LEGACY_LOGIN)
        message(FATAL_ERROR
            "TESSERACT_ENABLE_SMOKE_MODE needs TESSERACT_ENABLE_LEGACY_LOGIN=ON "
            "(the smoke run signs in with a password)")
    endif()
    add_compile_definitions(TESSERACT_SMOKE_MODE_ENABLED)
endif()

# Without libsecret or msgfmt a Linux build still succeeds, but stores sign-in
# tokens in a plain file and ships no translations. Release packaging turns this
# on so that can't happen unnoticed.
option(TESSERACT_REQUIRE_RELEASE_DEPS "Fail the configure step if libsecret (Linux) or msgfmt is missing" OFF)

# Batches multiple .cpp files per translation unit (CMake's CMAKE_UNITY_BUILD)
# to cut redundant header parsing/instantiation across a full build. Must be
# set before the first add_subdirectory() below, since CMAKE_UNITY_BUILD is
# read at target-creation time. Toggle off to debug a build issue that might
# be caused by unity-batching (e.g. a newly introduced file-scope collision).
option(TESSERACT_UNITY_BUILD "Batch multiple .cpp files per translation unit to speed up full builds" ON)
if(TESSERACT_UNITY_BUILD)
    set(CMAKE_UNITY_BUILD ON)
endif()

# No C++ modules here. cmake_minimum_required >= 3.28 turns CMP0155 on, which
# scans every C++20 source for `import`s, and CMake never batches a scanned
# source into a unity TU — so it silently disables TESSERACT_UNITY_BUILD (every
# file compiled alone) and adds a scan step per file.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# Apply a precompiled-header set to `target`, honoring TESSERACT_ENABLE_PCH.
# Defined at root scope so every subdirectory's CMakeLists can call it. No
# language guards are needed: no target mixes C with C++/ObjC++ (the Wayland
# `.c` glue is its own target), and CMake emits a separate PCH per language for
# mixed C++/ObjC++ targets automatically.
function(tesseract_target_pch target)
    if(TESSERACT_ENABLE_PCH)
        target_precompile_headers(${target} PRIVATE ${ARGN})
    endif()
endfunction()

# ---------------------------------------------------------------------------
# UI auto-detection. Runs before Corrosion so a preset's Rust_CARGO_TARGET
# is in place before the Cargo workspace is imported.
# ---------------------------------------------------------------------------
if(TESSERACT_UI STREQUAL "auto")
    if(WIN32)
        set(TESSERACT_UI "win32")
    elseif(APPLE)
        set(TESSERACT_UI "macos")
    else()
        find_package(Qt6 COMPONENTS Core Widgets QUIET)
        if(Qt6_FOUND)
            set(TESSERACT_UI "qt6")
        else()
            set(TESSERACT_UI "gtk")
        endif()
    endif()
    message(STATUS "TESSERACT_UI auto-selected: ${TESSERACT_UI}")
endif()

# ---------------------------------------------------------------------------
# macOS / AppKit deployment target. CMakePresets.json picks the architecture
# (arm64 or x86_64) and the matching Rust target triple via
# CMAKE_OSX_ARCHITECTURES + Rust_CARGO_TARGET; the universal Mac App Store
# preset lists both architectures (see cmake/MacUniversal.cmake). All of them
# compile against the standard macOS SDK — no iOSSupport / Catalyst plumbing.
# ---------------------------------------------------------------------------
if(TESSERACT_UI STREQUAL "macos")
    if(NOT APPLE)
        message(FATAL_ERROR "macos UI only available on macOS")
    endif()
    # 13.3 = Ventura: SMAppService (Launch at Login) and every Apple Silicon
    # Mac. Info.plist's LSMinimumSystemVersion follows this value, and the
    # bundled libopus must be built for it (see ui/macos/CMakeLists.txt).
    if(NOT CMAKE_OSX_DEPLOYMENT_TARGET OR CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS 13.3)
        set(CMAKE_OSX_DEPLOYMENT_TARGET "13.3" CACHE STRING "" FORCE)
    endif()
    # The CommandLineTools install ships a stale libc++ (version 8000, pre-C++20)
    # that lacks <ranges> and other C++20 standard library headers. The macOS SDK
    # carries a modern libc++ that does. Clang searches the CLT copy first, so we
    # strip the built-in C++ system include (-nostdinc++) and substitute the SDK's.
    execute_process(
        COMMAND xcrun --sdk macosx --show-sdk-path
        OUTPUT_VARIABLE _MACOS_SDK_PATH
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    add_compile_options(
        $<$<COMPILE_LANGUAGE:CXX>:-nostdinc++>
        $<$<COMPILE_LANGUAGE:CXX>:-isystem${_MACOS_SDK_PATH}/usr/include/c++/v1>
        $<$<COMPILE_LANGUAGE:OBJCXX>:-nostdinc++>
        $<$<COMPILE_LANGUAGE:OBJCXX>:-isystem${_MACOS_SDK_PATH}/usr/include/c++/v1>
    )
endif()

# ---------------------------------------------------------------------------
# Security hardening flags (GCC/Clang). Included before any add_subdirectory so
# the directory-scoped compile/link options propagate to every C++ target.
# ---------------------------------------------------------------------------
include(${CMAKE_SOURCE_DIR}/cmake/Hardening.cmake)
include(${CMAKE_SOURCE_DIR}/cmake/CppWinRT.cmake)

# Compress DWARF debug info (ELF only). Every UI and test executable links the
# whole Rust archive, debug info included, so uncompressed Debug executables
# run to hundreds of MB each. -gz compresses our own object files' debug
# sections; the linker flag compresses the executable's, which also covers
# the Rust archive's (rustc can only compress its own on nightly). zlib rather
# than zstd: every gdb/lldb/addr2line build reads it. Probed, so a toolchain
# without support just skips it.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    include(CheckCXXCompilerFlag)
    include(CheckLinkerFlag)
    check_cxx_compiler_flag(-gz=zlib TESSERACT_HAVE_GZ_ZLIB)
    check_linker_flag(CXX "-Wl,--compress-debug-sections=zlib"
        TESSERACT_HAVE_LD_COMPRESS_DEBUG)
    if(TESSERACT_HAVE_GZ_ZLIB)
        add_compile_options(-gz=zlib)
    endif()
    if(TESSERACT_HAVE_LD_COMPRESS_DEBUG)
        add_link_options(-Wl,--compress-debug-sections=zlib)
    endif()
endif()

# Linux Release builds have no -g today, so a crash report's addresses have
# nothing to symbolicate against. -g1 (line tables + minimal symbol info, not
# full -g) keeps binary size close to today's while making addr2line/gdb
# usable against a developer's own matching build. No stripping/split-
# debuginfo step is added — Linux packaging doesn't strip today either, and
# that's out of scope for what the crash handler needs.
if(UNIX AND NOT APPLE AND TESSERACT_ENABLE_CRASH_HANDLER)
    add_compile_options("$<$<CONFIG:Release>:-g1>")
endif()

# Apple Release builds keep line tables so ui/macos/CMakeLists.txt can bundle
# them into a .dSYM (dsymutil) before stripping the shipped executable. Line
# tables only: function names and file:line without full debug info's size.
if(APPLE AND CMAKE_BUILD_TYPE STREQUAL "Release")
    add_compile_options("$<$<CONFIG:Release>:-gline-tables-only>")
endif()

# ---------------------------------------------------------------------------
# Corrosion – bridges CMake and Cargo
# ---------------------------------------------------------------------------
# Vendored under third_party/corrosion (v0.5) so the project is self-contained
# and doesn't depend on fetching it from GitHub at configure time.
add_subdirectory(third_party/corrosion)

# nlohmann/json – header-only JSON library used by tesseract_client
# ---------------------------------------------------------------------------
# Vendored under third_party/nlohmann_json (v3.11.3) so the project is
# self-contained and doesn't depend on fetching it from GitHub at configure
# time.
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/nlohmann_json)

# Import the Cargo workspace.  Corrosion walks Cargo.toml and produces
# CMake targets mirroring each crate's [lib] / [[bin]] entries.
corrosion_import_crate(MANIFEST_PATH ${CMAKE_CURRENT_SOURCE_DIR}/Cargo.toml)

# Universal macOS builds (CMAKE_OSX_ARCHITECTURES with several entries): sets
# TESSERACT_MAC_UNIVERSAL and defines the helpers called below. No-op otherwise.
include(${CMAKE_SOURCE_DIR}/cmake/MacUniversal.cmake)
# macOS AppKit: libopus built for the deployment target (tesseract_mac_opus).
include(${CMAKE_SOURCE_DIR}/cmake/MacOpus.cmake)

# matrix-sdk is rustls-only (no native-tls feature), so no system OpenSSL is
# required. SQLite is bundled via the `bundled-sqlite` feature, so
# rusqlite compiles its own copy of SQLite internally.
#
# rustls pulls in aws-lc-sys (via aws-lc-rs) as its crypto provider. We used to
# force AWS_LC_SYS_CMAKE_BUILDER=1 to work around a bug in aws-lc-sys 0.40.0's
# cc-based builder: its Linux x86_64 source list omitted
# `crypto/hrss/asm/poly_rq_mul.S` while `hrss.c` still called `poly_Rq_mul`,
# leaving the symbol undefined at link time. That is fixed as of 0.43.0
# (builder/cc_builder/linux_x86_64.rs now lists it), so the default cc builder
# works with just a C compiler — no CMake, Go, Perl, or (on non-Windows) NASM.
#
# Windows x86_64/MSVC: the cc builder assembles aws-lc's .asm with NASM.
# AWS_LC_SYS_PREBUILT_NASM=1 tells aws-lc-sys to use the prebuilt NASM objects
# it vendors instead, so a NASM install is still not required.
corrosion_set_env_vars(tesseract_sdk_ffi
    TESSERACT_UI=${TESSERACT_UI})

# Cargo's incremental cache for tesseract_sdk_ffi runs to several GB per build
# configuration, and cargo never deletes the cache of a superseded one (any
# env/flag change starts a new one). Off by default; turn it on to speed up
# rebuilds while iterating on sdk/src/*.rs.
option(TESSERACT_CARGO_INCREMENTAL
    "Use Cargo incremental compilation for the Rust SDK crate (faster Rust rebuilds, several GB of extra disk per build dir)"
    OFF)
if(NOT TESSERACT_CARGO_INCREMENTAL)
    corrosion_set_env_vars(tesseract_sdk_ffi CARGO_INCREMENTAL=0)
endif()

# Without LTO the release staticlib carries every dependency's object code
# (~800 MB per copy, and Corrosion keeps several copies). Fat LTO with one
# codegen unit cuts the Rust part to ~100 MB but makes release Rust builds
# much slower and hungrier for RAM, so it's opt-in for disk-constrained
# machines rather than set in Cargo.toml for every build. Release only.
set(TESSERACT_RUST_LTO OFF CACHE STRING
    "Rust SDK crate LTO in release builds: OFF, ON (fat, smallest, slowest) or thin (1 codegen unit, parallel across crates)")
set_property(CACHE TESSERACT_RUST_LTO PROPERTY STRINGS OFF ON thin)
if(TESSERACT_RUST_LTO STREQUAL "thin")
    corrosion_set_env_vars(tesseract_sdk_ffi
        CARGO_PROFILE_RELEASE_LTO=thin
        CARGO_PROFILE_RELEASE_CODEGEN_UNITS=1)
elseif(TESSERACT_RUST_LTO)
    corrosion_set_env_vars(tesseract_sdk_ffi
        CARGO_PROFILE_RELEASE_LTO=fat
        CARGO_PROFILE_RELEASE_CODEGEN_UNITS=1)
endif()
# Rust side of the Apple Release dSYM (see the -gline-tables-only note above);
# the universal build's second Rust slice inherits this through the target's
# env-vars property.
if(APPLE AND CMAKE_BUILD_TYPE STREQUAL "Release")
    corrosion_set_env_vars(tesseract_sdk_ffi
        CARGO_PROFILE_RELEASE_DEBUG=line-tables-only)
endif()
if(MSVC)
    corrosion_set_env_vars(tesseract_sdk_ffi AWS_LC_SYS_PREBUILT_NASM=1)
endif()

# Offline builds (Flatpak): webrtc-sys-build's build.rs downloads a prebuilt
# libwebrtc archive over HTTP unless LK_CUSTOM_WEBRTC points at an
# already-extracted copy. Forward it into Cargo's build-script environment
# via corrosion_set_env_vars (accumulates with the calls above); a no-op on
# every build that doesn't set the env var.
if(DEFINED ENV{LK_CUSTOM_WEBRTC})
    corrosion_set_env_vars(tesseract_sdk_ffi
        LK_CUSTOM_WEBRTC=$ENV{LK_CUSTOM_WEBRTC})
endif()

# Apple system frameworks required by Rust crates' platform integrations
# (DNS resolver, proxy lookup, keychain). Attached to the Rust archive's
# interface so both the UI executable and the test executable pick them up.
if(APPLE)
    target_link_libraries(tesseract_sdk_ffi-static INTERFACE
        "-framework Security"
        "-framework CoreFoundation"
        "-framework SystemConfiguration"
    )
    # libwebrtc (bundled in livekit-rs) requires these frameworks:
    # CoreAudio    — audio device module (AudioDevice*/AudioObject* API)
    # CoreMedia    — H264 codec + CMSampleBuffer/CMTime paths
    # CoreVideo    — CVPixelBuffer handling
    # IOKit        — hardware device enumeration (IOServiceMatching etc.)
    # IOSurface    — desktop capture frame transport
    # VideoToolbox — hardware H264/H265 encode & decode (VTCompression*)
    # ScreenCaptureKit — screen sharing (SCStream/SCShareableContent, macOS 12.3+)
    # QuartzCore   — CACurrentMediaTime (ObjCDesktopCapturer frame timestamps)
    # CoreImage    — CIContext/CIImage (ObjCDesktopMediaList thumbnail scaling)
    target_link_libraries(tesseract_sdk_ffi-static INTERFACE
        "-framework CoreAudio"
        "-framework CoreMedia"
        "-framework CoreVideo"
        "-framework IOKit"
        "-framework IOSurface"
        "-framework Metal"
        "-framework MetalKit"
        "-framework VideoToolbox"
        "-weak_framework ScreenCaptureKit"
        "-framework QuartzCore"
        "-framework CoreImage"
    )
    # Pin Cargo's C/asm objects to the same macOS deployment target as CMake so
    # the linker doesn't warn about version mismatches in libtesseract_sdk_ffi.a.
    # Also mirror the -nostdinc++ / SDK-path fix from add_compile_options above so
    # Cargo-driven C++ builds (webrtc-sys via the cc crate) use the SDK's modern
    # libc++ instead of the stale CommandLineTools copy which lacks <ranges>.
    corrosion_set_env_vars(tesseract_sdk_ffi
        MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}
        "CXXFLAGS=-nostdinc++ -isystem${_MACOS_SDK_PATH}/usr/include/c++/v1")

    # livekit-webrtc's bundled libwebrtc.a (pulled in statically via webrtc-sys,
    # see sdk/Cargo.toml) can carry stray host-side protoc-plugin objects left
    # over from Perfetto's protozero code generator — cppgen_plugin.o and
    # protozero_plugin.o — plus protobuf's own protoc compiler frontend,
    # main.o. These are build-time tools from WebRTC's own build, never
    # called at runtime, and each defines its own main(). WHOLE_ARCHIVE
    # linking (ui/macos/CMakeLists.txt, tests/CMakeLists.txt) force-loads
    # every member of libtesseract_sdk_ffi.a regardless of whether anything
    # references it, so these three unrelated main()s collide — and unlike
    # GNU ld or MSVC (which just pick the first definition), Apple's linker
    # hard-errors on any duplicate symbol under -force_load. Strip them right
    # after Corrosion finishes producing the archive, before anything links
    # against it.
    #
    # livekit's per-arch release zips (same upstream webrtc-51ef663 tag, see
    # webrtc-sys-build's WEBRTC_TAG) don't consistently bundle these objects —
    # confirmed present in the arm64 artifact but absent from the x86_64 one.
    # Apple's `ar d` (unlike GNU ar) hard-errors on a missing member, so this
    # must not be fatal when there's nothing to strip.
    add_custom_command(
        TARGET cargo-build_tesseract_sdk_ffi
        POST_BUILD
        COMMAND sh -c "${CMAKE_AR} d '$<TARGET_PROPERTY:tesseract_sdk_ffi-static,IMPORTED_LOCATION>' cppgen_plugin.o protozero_plugin.o main.o || true"
        COMMENT "Stripping stray protoc-plugin objects from libtesseract_sdk_ffi.a (if present)"
        VERBATIM
    )

    # Universal build: add the second architecture's Rust archive and lipo it
    # in. Must follow the strip above (Apple `ar` can't edit a fat archive).
    if(TESSERACT_MAC_UNIVERSAL)
        tesseract_mac_universal_rust_slice()
    endif()
endif()

# audiopus_sys emits cargo:rustc-link-lib=opus but Corrosion may place it
# before the Rust archive, causing GNU ld to discard symbols before seeing
# the undefined references.  Attach opus to the interface so it always
# follows the archive in the link command.  MSVC CI builds bundle opus into
# the Rust archive via OPUS_STATIC=1; non-Windows needs it explicitly.
if(NOT WIN32)
    # macOS AppKit builds libopus for the deployment target and presets
    # OPUS_LIB, unless OPUS_LIB_DIR names one (see cmake/MacOpus.cmake).
    if(TESSERACT_UI STREQUAL "macos")
        tesseract_mac_opus()
    endif()
    find_library(OPUS_LIB NAMES opus
        HINTS "$ENV{OPUS_LIB_DIR}" /opt/homebrew/lib /usr/local/lib
        REQUIRED)
    target_link_libraries(tesseract_sdk_ffi-static INTERFACE ${OPUS_LIB})
endif()

if(APPLE)
    # audiopus_sys on macOS always uses the "dynamic" Cargo feature, which calls
    # pkg-config to locate libopus. Set PKG_CONFIG_PATH to whichever directory
    # holds the opus.pc file (the lib/pkgconfig of cmake/MacOpus.cmake's build,
    # or the pkgconfig/ subdirectory CI creates alongside its OPUS_LIB_DIR).
    # PKG_CONFIG_ALLOW_CROSS lets pkg-config run during cross-compilation (arm64
    # runner building an x86_64 target).
    # NOTE: do NOT set OPUS_STATIC here. audiopus_sys build.rs checks
    # env::var("OPUS_STATIC").is_ok() — presence, not value — so even
    # OPUS_STATIC=0 would trigger the static branch, overriding the feature.
    # OPUS_LIB_DIR is audiopus_sys's fallback when pkg-config is missing (as on
    # a fresh Mac): it links that directory's libopus instead of trying to
    # build its own opus with autotools.
    get_filename_component(_opus_pkgconfig_dir "${OPUS_LIB}" DIRECTORY)
    corrosion_set_env_vars(tesseract_sdk_ffi
        PKG_CONFIG_ALLOW_CROSS=1
        "PKG_CONFIG_PATH=${_opus_pkgconfig_dir}/pkgconfig"
        "OPUS_LIB_DIR=${_opus_pkgconfig_dir}")
endif()

# ---------------------------------------------------------------------------
# MSVC environment forwarding via .cargo/config.toml
# ---------------------------------------------------------------------------
# Ninja spawns Cargo via `cmake -E env KEY=VAL cargo rustc ...`, forwarding
# only the explicitly listed variables.  Crates that compile C++ (cxx,
# rusqlite/bundled, openssl-sys) call cc-rs → cl.exe; without INCLUDE/LIB
# cl.exe aborts with "no include path set".
#
# corrosion_set_env_vars cannot carry semicolons in values because CMake
# stores properties as semicolon-delimited lists and Corrosion later expands
# them unquoted, turning "INCLUDE=a;b" into three separate arguments.
#
# Solution: write a .cargo/config.toml [env] table from CMake.  TOML strings
# are plain strings; semicolons are just characters.  Cargo reads the file
# before invoking any build script, so INCLUDE/LIB are set for cc-rs.
if(MSVC)
    # The pre-built livekit/libwebrtc static library for Windows is compiled with
    # /MT (MT_StaticRelease).  Every C++ target and the Rust crate must also use
    # the static CRT so the linker does not raise LNK2038 ('RuntimeLibrary'
    # mismatch).
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded" CACHE STRING "" FORCE)

    # Unity builds (ui/shared/CMakeFiles/tesseract_{tk,views,app}.dir/Unity) merge enough
    # translation units per object file to exceed the COFF section limit
    # (C1128) without /bigobj.
    add_compile_options(/bigobj)

    # Debug executables WHOLE_ARCHIVE-link tesseract_client + the Rust bridge
    # (see ui/windows/CMakeLists.txt), which merges enough debug type info to
    # blow past the linker's full-PDB size limit (LNK1140). FASTLINK keeps
    # each object's debug info in place and builds a small index PDB instead.
    add_link_options("$<$<CONFIG:Debug>:/DEBUG:FASTLINK>")

    if(TESSERACT_ENABLE_CRASH_HANDLER)
        # Release ships with no PDB at all today (CMake's stock Release flags
        # carry no /Zi/-DEBUG), so a crash report's addresses have nothing to
        # symbolicate against even when a developer has the matching build.
        # /OPT:REF,ICF keep codegen identical to a PDB-less Release build (no
        # size/perf regression) — only .pdb generation is added. Not
        # install()-ed anywhere, so it simply stays in the build tree.
        add_link_options("$<$<CONFIG:Release>:/DEBUG>")
        add_link_options("$<$<CONFIG:Release>:/OPT:REF>")
        add_link_options("$<$<CONFIG:Release>:/OPT:ICF>")
        add_compile_options("$<$<CONFIG:Release>:/Zi>")
    endif()
endif()

if(MSVC AND NOT CMAKE_HOST_WIN32)
    # Cross-compiling from Linux with clang-cl against an xwin sysroot
    # (cmake/toolchains/xwin-x86_64.cmake). There is no registry or cl.exe to
    # derive INCLUDE/LIB from, and the .cargo/config.toml written below would
    # clobber a developer's own config in the source tree — so hand Cargo the
    # same settings through its environment instead. cc-rs picks up the
    # target-suffixed CC/CXX/AR/CFLAGS for the C/C++ the Rust crates compile.
    # The staticlib never links on the Rust side; the linker is set only so
    # nothing falls back to a non-existent link.exe.
    corrosion_set_env_vars(tesseract_sdk_ffi
        "CC_x86_64_pc_windows_msvc=${CMAKE_C_COMPILER}"
        "CXX_x86_64_pc_windows_msvc=${CMAKE_CXX_COMPILER}"
        "AR_x86_64_pc_windows_msvc=${CMAKE_AR}"
        "CFLAGS_x86_64_pc_windows_msvc=${TESSERACT_MSVC_CROSS_CFLAGS}"
        "CXXFLAGS_x86_64_pc_windows_msvc=${TESSERACT_MSVC_CROSS_CFLAGS}"
        "CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_LINKER=${CMAKE_LINKER}"
        # Same as the [target]/[profile.dev] tables in the generated
        # config.toml below — see the rationale there.
        "CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_RUSTFLAGS=-C target-feature=+crt-static"
        CARGO_PROFILE_DEV_CODEGEN_UNITS=1)
elseif(MSVC)
    # --- derive MSVC tools dir from cl.exe path ---
    # cl.exe lives at <VCToolsDir>/bin/Host<arch>/<arch>/cl.exe
    get_filename_component(_cc "${CMAKE_CXX_COMPILER}" DIRECTORY)   # …/bin/Hostx64/x64
    get_filename_component(_cc "${_cc}"                DIRECTORY)   # …/bin/Hostx64
    get_filename_component(_cc "${_cc}"                DIRECTORY)   # …/bin
    get_filename_component(_msvc_tools "${_cc}"        DIRECTORY)   # …/VC/Tools/MSVC/14.x.y

    set(_inc_list "${_msvc_tools}/include")
    set(_lib_list "${_msvc_tools}/lib/x64")

    # --- Windows SDK via registry ---
    cmake_host_system_information(RESULT _winsdk_root
        QUERY WINDOWS_REGISTRY
            "HKLM/SOFTWARE/Microsoft/Windows Kits/Installed Roots"
        VALUE "KitsRoot10" VIEW BOTH)

    if(_winsdk_root)
        file(GLOB _sdk_ver_dirs LIST_DIRECTORIES true
             "${_winsdk_root}include/10.*")
        list(SORT _sdk_ver_dirs ORDER DESCENDING)
        list(GET  _sdk_ver_dirs 0 _sdk_ver_dir)
        get_filename_component(_sdk_ver "${_sdk_ver_dir}" NAME)

        list(APPEND _inc_list
            "${_winsdk_root}include/${_sdk_ver}/ucrt"
            "${_winsdk_root}include/${_sdk_ver}/um"
            "${_winsdk_root}include/${_sdk_ver}/shared"
            "${_winsdk_root}include/${_sdk_ver}/winrt"
        )
        list(APPEND _lib_list
            "${_winsdk_root}lib/${_sdk_ver}/ucrt/x64"
            "${_winsdk_root}lib/${_sdk_ver}/um/x64"
        )
    else()
        message(WARNING
            "Windows SDK not found in registry – Cargo C++ crates may fail. "
            "Install the Windows SDK or run CMake from a Developer Command Prompt.")
    endif()

    # Build semicolon-separated strings via string(APPEND) – NOT list(JOIN) –
    # so CMake never re-parses the semicolons as list separators.
    # Also normalise to forward slashes: backslashes are escape chars in TOML.
    set(_inc_str "")
    foreach(_d IN LISTS _inc_list)
        file(TO_CMAKE_PATH "${_d}" _d)   # backslash → forward slash
        if(_inc_str)
            string(APPEND _inc_str ";")
        endif()
        string(APPEND _inc_str "${_d}")
    endforeach()

    set(_lib_str "")
    foreach(_d IN LISTS _lib_list)
        file(TO_CMAKE_PATH "${_d}" _d)
        if(_lib_str)
            string(APPEND _lib_str ";")
        endif()
        string(APPEND _lib_str "${_d}")
    endforeach()

    # Write .cargo/config.toml into the workspace root.
    # This file is machine-specific; add it to .gitignore.
    # webrtc.lib (livekit/libwebrtc prebuilt) is compiled with /MT (static CRT).
    # crt-static makes rustc and cc-rs also use /MT so every object in the
    # final link agrees on RuntimeLibrary and the linker does not raise LNK2038.
    set(_crt_static_toml
"
# livekit/libwebrtc prebuilt is /MT; match it to avoid LNK2038.
[target.x86_64-pc-windows-msvc]
rustflags = [\"-C\", \"target-feature=+crt-static\"]
")
    file(MAKE_DIRECTORY "${CMAKE_SOURCE_DIR}/.cargo")
    file(WRITE "${CMAKE_SOURCE_DIR}/.cargo/config.toml"
"# Generated by CMake – do not edit, do not commit (see .gitignore).
# Sets INCLUDE and LIB for cc-rs so Cargo-invoked C++ compilers (cxx,
# rusqlite/bundled, openssl-sys) find the MSVC and Windows SDK headers.
[env]
INCLUDE = \"${_inc_str}\"
LIB     = \"${_lib_str}\"

# Build with a single codegen unit so the staticlib archive contains only
# one object file.  Multiple CGUs each embed their own Windows import-library
# thunks (__IMPORT_DESCRIPTOR_kernel32, etc.); with WHOLE_ARCHIVE linking
# those duplicates trigger LNK2005/LNK1319.  One CGU = no duplicates.
# Only applied to the dev profile (debug builds); release is unchanged.
[profile.dev]
codegen-units = 1
${_crt_static_toml}")
    message(STATUS "Wrote .cargo/config.toml with MSVC include/lib paths")

    # Also tell CMake's own compiler and linker where to search.
    # Ninja+MSVC doesn't source vcvarsall.bat, so INCLUDE and LIB are not set
    # in the build environment.  include_directories(SYSTEM) emits /I flags for
    # every target; link_directories() emits /LIBPATH: flags for the linker.
    include_directories(SYSTEM ${_inc_list})
    link_directories(${_lib_list})
endif()

# Generate the cxx C++ glue from sdk/src/lib.rs and expose it as a CMake
# interface target named "tesseract_sdk_bridge_cxx".
corrosion_add_cxxbridge(tesseract_sdk_bridge_cxx
    CRATE  tesseract_sdk_ffi
    FILES  bridge.rs
)

# The generated cxx bridge code includes tesseract/event_handler_bridge.hpp.
target_include_directories(tesseract_sdk_bridge_cxx PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/client/include
)

# ---------------------------------------------------------------------------
# MatrixRTC voice/video calls (livekit/libwebrtc)
# ---------------------------------------------------------------------------
# livekit-webrtc (bundled libwebrtc) on Windows:
if(WIN32)
    # webrtc-sys emits cargo:rustc-link-lib for these, but Corrosion does
    # not always propagate transitive build-script link-libs to every CMake
    # consumer (tests, shells).  Attach them to the Rust archive's own
    # interface (like the Apple frameworks / Opus library above) so they
    # always follow libtesseract_sdk_ffi.a in the link command — GNU ld
    # resolves undefined symbols in a single left-to-right pass, so a
    # library needed by symbols *inside* the archive must be positioned
    # at or after it, not merely attached to a sibling target.
    target_link_libraries(tesseract_sdk_ffi-static INTERFACE
        msdmo wmcodecdspuuid dmoguids strmiids
        winmm iphlpapi shcore dwmapi
        crypt32 ole32 secur32 ws2_32 d3d11 gdi32 dxgi)
endif()

# livekit-webrtc (bundled libwebrtc) on Linux:
if(UNIX AND NOT APPLE)
    # (1) References XTest symbols for its screen-grab suppression path.
    #     Attach libXtst to the Rust archive's own interface (like the
    #     Apple frameworks / Opus library above) so it always follows
    #     libtesseract_sdk_ffi.a in the link command.
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(XTST REQUIRED IMPORTED_TARGET xtst)
    target_link_libraries(tesseract_sdk_ffi-static INTERFACE PkgConfig::XTST)

    # (2) libwebrtc bundles protobuf codegen tool objects (main.o,
    #     cppgen_plugin.o, protozero_plugin.o) that each define `main`.
    #     Under --whole-archive they collide with the application main.
    #     --allow-multiple-definition tells ld to use the first definition;
    #     main.cpp.o always appears before libtesseract_sdk_ffi.a in the
    #     link order, so the application main wins and the tool mains are
    #     dead code that never executes.
    add_link_options(-Wl,--allow-multiple-definition)
endif()

# livekit-webrtc (bundled libwebrtc) on macOS: webrtc-sys's build script
# emits cargo:rustc-link-lib for these frameworks, but Corrosion does not
# propagate transitive build-script link-libs to every CMake consumer.
# Attach them to the Rust archive's own interface (like the other Apple
# frameworks / Opus library above) so they always follow
# libtesseract_sdk_ffi.a in the link command.
if(APPLE)
    target_link_libraries(tesseract_sdk_ffi-static INTERFACE
        "-framework Foundation"
        "-framework AppKit"
        "-framework AudioToolbox")
endif()

# ---------------------------------------------------------------------------
# TESSERACT_ENABLE_LEGACY_LOGIN — m.login.password fallback for non-OIDC servers
# TESSERACT_ENABLE_SERVER_BROWSER — community homeserver list (Find a server)
# TESSERACT_ENABLE_CRASH_HANDLER — optional local crash handler
# TESSERACT_ENABLE_JEMALLOC     — jemalloc process allocator (Linux only)
#
# Each gates a Cargo feature; collected into one list so a single
# corrosion_set_features call sets them (a second call would overwrite
# rather than merge the first).
# ---------------------------------------------------------------------------
set(_tesseract_cargo_features "")

if(TESSERACT_ENABLE_LEGACY_LOGIN)
    message(STATUS "tesseract: legacy username/password login enabled")
    # Activate the `legacy_login` Cargo feature so the Rust SDK compiles its
    # password-login module. Unlike `calls`, this feature has no optional
    # native dependencies to pull in.
    list(APPEND _tesseract_cargo_features legacy_login)
    # Propagate the flag to all C++ targets so #ifdef TESSERACT_LEGACY_LOGIN_ENABLED
    # guards compile their password-login-related code.
    add_compile_definitions(TESSERACT_LEGACY_LOGIN_ENABLED)
endif()

if(TESSERACT_ENABLE_SERVER_BROWSER)
    message(STATUS "tesseract: server browser enabled")
    # Also activates the `server_browser` Cargo feature, which compiles the Rust
    # list fetcher; without it `load_server_list` is a failing stub (the bridge
    # declaration is unconditional).
    add_compile_definitions(TESSERACT_SERVER_BROWSER_ENABLED)
    list(APPEND _tesseract_cargo_features server_browser)
endif()

if(TESSERACT_WITH_ENGINE)
    # The Rust side of the 3D call world (world bundles, the room's world event).
    list(APPEND _tesseract_cargo_features world)
endif()

if(TESSERACT_ENABLE_REQUEST_LOG)
    message(STATUS "tesseract: request timing log compiled in")
    list(APPEND _tesseract_cargo_features request_log)
endif()

if(TESSERACT_ENABLE_SILENT_RECOVERY_SETUP)
    message(STATUS "tesseract: silent recovery setup enabled")
    # C++ only: ShellBase reads it as the default of
    # silent_recovery_setup_enabled_.
    add_compile_definitions(TESSERACT_SILENT_RECOVERY_SETUP_ENABLED)
endif()

if(TESSERACT_ENABLE_CRASH_HANDLER)
    message(STATUS "tesseract: crash handler enabled")
    list(APPEND _tesseract_cargo_features crash_handler)
    # Propagate the flag to all C++ targets so #ifdef TESSERACT_CRASH_HANDLER_ENABLED
    # guards compile the real implementation in client/src/crash_handler.cpp
    # and the corresponding Settings UI checkbox; both compile to inert stubs
    # when this option is off.
    add_compile_definitions(TESSERACT_CRASH_HANDLER_ENABLED)

    # Vendored native stack-trace/signal-handling library backing
    # tesseract::install_crash_handler() (client/src/crash_handler.cpp). Added
    # unconditionally across UI backends (not gated to TESSERACT_UI) since
    # tesseract_client links it regardless of which UI is built.
    add_subdirectory(third_party/backward-cpp)
endif()

if(TESSERACT_ENABLE_JEMALLOC AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(STATUS "tesseract: jemalloc allocator enabled")
    list(APPEND _tesseract_cargo_features jemalloc)
    # Symmetry with the other options; lets a future About-panel diagnostic
    # detect the build with #ifdef TESSERACT_JEMALLOC_ENABLED.
    add_compile_definitions(TESSERACT_JEMALLOC_ENABLED)

    # Bake the tuning into jemalloc at its configure step. background_thread
    # returns dirty pages to the OS asynchronously; the decay values cap how
    # long freed pages stay resident. No semicolons, so it survives Corrosion's
    # env-var passing.
    corrosion_set_env_vars(tesseract_sdk_ffi
        "JEMALLOC_SYS_WITH_MALLOC_CONF=background_thread:true,dirty_decay_ms:5000,muzzy_decay_ms:5000")
endif()

if(_tesseract_cargo_features)
    corrosion_set_features(tesseract_sdk_ffi FEATURES ${_tesseract_cargo_features})
endif()

# ---------------------------------------------------------------------------
# Common client library
# ---------------------------------------------------------------------------
add_subdirectory(client)

# Expose the generated version.h to every target that links tesseract_client.
target_include_directories(tesseract_client PUBLIC
    "${CMAKE_CURRENT_BINARY_DIR}/include")

# ---------------------------------------------------------------------------
# Shared UI libraries (tesseract_tk, tesseract_views, tesseract_app) — widget tree, theme, abstract Canvas,
# and the per-platform Canvas/TextLayout backend implementations selected
# by TESSERACT_UI. Always compiled; each platform UI links tesseract_app.
# ---------------------------------------------------------------------------
add_subdirectory(ui/shared)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(TESSERACT_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# i18n: unified catalog build (xgettext → .pot; msgfmt .po → .mo).
# Must precede add_subdirectory(ui/*) so tesseract_bundle_mo_files()
# is defined when the platform CMakeLists files call it.
# ---------------------------------------------------------------------------
include(${CMAKE_SOURCE_DIR}/cmake/I18n.cmake)

# ---------------------------------------------------------------------------
# UI backend dispatch (TESSERACT_UI was already resolved up top — auto-
# detection and any preset overrides ran before Corrosion).
# ---------------------------------------------------------------------------
if(TESSERACT_UI STREQUAL "win32")
    if(NOT WIN32)
        message(FATAL_ERROR "win32 UI only available on Windows")
    endif()

    # BetterText — vendored Win32 DirectWrite/Direct2D text control backing
    # tk::NativeTextField / tk::NativeTextArea on Windows (see
    # ui/windows/tk/host_win32_bettertext.cpp). Windows-only; its own
    # CMakeLists.txt already guards non-WIN32 with a FATAL_ERROR.
    set(BETTERTEXT_BUILD_DEMO OFF CACHE BOOL "" FORCE)
    set(BETTERTEXT_BUILD_TESTS ON CACHE BOOL "" FORCE)
    add_subdirectory(third_party/bettertext)

    add_subdirectory(ui/windows)

elseif(TESSERACT_UI STREQUAL "macos")
    add_subdirectory(ui/macos)

elseif(TESSERACT_UI STREQUAL "gtk")
    add_subdirectory(ui/linux-gtk)

elseif(TESSERACT_UI STREQUAL "qt6")
    add_subdirectory(ui/linux-qt)

elseif(TESSERACT_UI STREQUAL "linux")
    add_subdirectory(ui/linux-gtk)
    add_subdirectory(ui/linux-qt)

else()
    message(FATAL_ERROR "Unknown TESSERACT_UI value: ${TESSERACT_UI}")
endif()

# Warnings are errors for first-party targets (client/, ui/, tests/) in every
# configuration. Must come after the last first-party add_subdirectory().
include(${CMAKE_SOURCE_DIR}/cmake/Warnings.cmake)
tesseract_enable_warnings_as_errors()

# ---------------------------------------------------------------------------
# Installer packaging (CPack). Windows → NSIS .exe, macOS → DragNDrop .dmg,
# Linux → DEB + RPM (Qt6 backend only; GTK4 uses the same rules).
# ---------------------------------------------------------------------------
include(${CMAKE_SOURCE_DIR}/cmake/Installers.cmake)

# ---------------------------------------------------------------------------
# MSIX packaging (Windows/MSVC only) — Store + direct-distribution editions,
# built alongside the NSIS installer above rather than replacing it. Skipped
# for the xwin cross-compile: MakeAppx/SignTool only exist on Windows.
# ---------------------------------------------------------------------------
if(CMAKE_HOST_WIN32 OR NOT MSVC)
    include(${CMAKE_SOURCE_DIR}/cmake/Msix.cmake)
endif()
