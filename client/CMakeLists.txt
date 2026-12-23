cmake_minimum_required(VERSION 3.30)

# ---------------------------------------------------------------------------
# tesseract_client – common C++20 static library
# ---------------------------------------------------------------------------
add_library(tesseract_client STATIC
    src/client.cpp
    src/media_source.cpp
    src/sdk_localizer.cpp
    src/markdown.cpp
    src/webp_anim.cpp
    src/hash.cpp
    src/jxl.cpp
    src/image_meta.cpp
    src/mentions.cpp
    src/event_handler_bridge.cpp
    src/fs_util.cpp
    src/session_store.cpp
    src/session_persist_queue.cpp
    src/paths.cpp
    src/world_trust.cpp
    src/open_media.cpp
    src/detached_launch.cpp
    src/child_env.cpp
    src/emoji.cpp
    src/prefs.cpp
    src/settings.cpp
    src/cli.cpp
    src/launch_args.cpp
    src/maintenance.cpp
    src/waveform_cache.cpp
    src/highlight.cpp
    src/autolink.cpp
    src/maps_link.cpp
    src/crash_handler.cpp
    src/provisioning.cpp
)

# The 3D call world setting only exists in builds that carry the engine; the
# define must be the same for everything that includes tesseract/settings.h.
if(TESSERACT_WITH_ENGINE)
    target_compile_definitions(tesseract_client PUBLIC TESSERACT_WITH_ENGINE=1)
endif()

# ── Provisioning: platform source for installer/admin-provisioned defaults ──
if(WIN32)
    target_sources(tesseract_client PRIVATE src/provisioning_windows.cpp)
elseif(APPLE)
    target_sources(tesseract_client PRIVATE src/provisioning_macos.cpp)
else()
    target_sources(tesseract_client PRIVATE src/provisioning_linux.cpp)
endif()

# ── SecretStore: platform credential backend ────────────────────────────────
if(WIN32)
    target_sources(tesseract_client PRIVATE src/secret_store_windows.cpp)
elseif(APPLE)
    target_sources(tesseract_client PRIVATE src/secret_store_macos.cpp)
else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(LIBSECRET QUIET libsecret-1)
    endif()
    if(LIBSECRET_FOUND)
        target_sources(tesseract_client PRIVATE src/secret_store_linux.cpp)
        target_include_directories(tesseract_client
            PRIVATE ${LIBSECRET_INCLUDE_DIRS})
        target_link_libraries(tesseract_client
            PRIVATE ${LIBSECRET_LIBRARIES})
    else()
        if(TESSERACT_REQUIRE_RELEASE_DEPS)
            message(FATAL_ERROR "tesseract: libsecret-1 not found (Debian/Ubuntu: libsecret-1-dev)")
        endif()
        target_sources(tesseract_client PRIVATE src/secret_store_stub.cpp)
        message(STATUS "tesseract: libsecret not found — using plaintext token fallback")
    endif()
endif()

target_compile_features(tesseract_client PUBLIC cxx_std_20)

# Stable std + nlohmann/json (the one heavy third-party header here). The
# cxx-generated bridge headers are deliberately excluded — they regenerate on
# Rust changes and would invalidate the PCH constantly.
tesseract_target_pch(tesseract_client
    <string>
    <string_view>
    <vector>
    <mutex>
    <cstdlib>
    <cctype>
    <nlohmann/json.hpp>
)

target_include_directories(tesseract_client
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# Link against the Rust static library produced by Corrosion.
# The cxx bridge (tesseract-sdk-ffi-bridge) is compiled as a separate object
# archive by the Rust build script and made available via corrosion_add_cxxbridge.
target_link_libraries(tesseract_client
    PRIVATE
        tesseract_sdk_ffi          # Corrosion target (Rust)
        tesseract_sdk_bridge_cxx   # cxx generated C++ glue (from corrosion_add_cxxbridge)
        nlohmann_json::nlohmann_json
)

# backward-cpp (vendored, see third_party/backward-cpp) — only linked when
# TESSERACT_ENABLE_CRASH_HANDLER is on; src/crash_handler.cpp itself is
# always compiled (matching the TESSERACT_ENABLE_LEGACY_LOGIN convention) but
# only #includes backward.hpp / uses the real implementation behind
# #ifdef TESSERACT_CRASH_HANDLER_ENABLED, compiling to an inert stub
# otherwise.
if(TESSERACT_ENABLE_CRASH_HANDLER)
    target_link_libraries(tesseract_client PRIVATE backward)
endif()

# Platform link requirements for the Rust static lib + the browser launcher.
if(WIN32)
    # Use lowercase names: MinGW on Linux stores import libs as libws2_32.a etc.
    # (case-sensitive filesystem), while MSVC on Windows is case-insensitive.
    target_link_libraries(tesseract_client PUBLIC
        ws2_32 bcrypt userenv ntdll
        shell32                # ShellExecuteA in open_in_browser()
        advapi32)              # CredWriteW / CredReadW for SecretStore
endif()

if(APPLE)
    target_link_libraries(tesseract_client PRIVATE "-framework Security"
                                                   "-framework CoreFoundation")
endif()

target_sources(tesseract_client PRIVATE src/CallSession.cpp)

# Its Windows half needs <shellapi.h> ahead of <shldisp.h>, which a unity batch
# can't promise.
set_source_files_properties(src/child_env.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
