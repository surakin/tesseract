# Temporary, for the 3D call room experiment (docs/3d/3D-CALL-ROOMS.md): builds the
# 3D engine from its own repository as a separate project and exposes its
# C API to Tesseract. Nothing in the app uses it yet.
#
# The engine is cloned into the build tree and built as a shared library with
# its own build tool (cmake/BuildEngine.cmake), with Tesseract's own build type
# (Release when none is set); only its `engine` target, not its tests. Its SDK
# (the public C headers and the library) goes into <build>/engine-sdk.
# Tesseract loads the library at run time with engine_loader.h
# (dlopen/LoadLibrary), so no engine compile flag or symbol reaches Tesseract's
# targets.
#
# Pinned to one engine commit by TESSERACT_ENGINE_GIT_TAG (a branch or tag also works).

include(ExternalProject)

set(TESSERACT_ENGINE_GIT_REPOSITORY "https://github.com/surakin/vse.git"
    CACHE STRING "Git repository of the 3D engine (TESSERACT_WITH_ENGINE)")
set(_tesseract_engine_default_tag "cb34602688ee6a64bc77d4ad4e89d3c0639eaea3")
set(TESSERACT_ENGINE_GIT_TAG "${_tesseract_engine_default_tag}"
    CACHE STRING "Branch, tag or commit of the 3D engine to build (TESSERACT_WITH_ENGINE)")

# The engine's default branch was renamed from master to main: a build directory configured
# before that still has the old default cached.
if(TESSERACT_ENGINE_GIT_TAG STREQUAL "master")
    message(STATUS "TESSERACT_ENGINE_GIT_TAG: the engine's branch is now main, not master")
    set(TESSERACT_ENGINE_GIT_TAG "${_tesseract_engine_default_tag}" CACHE STRING
        "Branch, tag or commit of the 3D engine to build (TESSERACT_WITH_ENGINE)" FORCE)
endif()

# The engine follows Tesseract's build type (debug or release).
string(TOLOWER "${CMAKE_BUILD_TYPE}" _tesseract_engine_build_type)
if(NOT _tesseract_engine_build_type MATCHES "^(debug|release|relwithdebinfo|minsizerel)$")
    set(_tesseract_engine_build_type release)
endif()

set(_tesseract_engine_sdk "${CMAKE_BINARY_DIR}/engine-sdk")
if(WIN32)
    set(_tesseract_engine_library_name bin/engine.dll)
elseif(APPLE)
    set(_tesseract_engine_library_name lib/libengine.1.dylib)
else()
    set(_tesseract_engine_library_name lib/libengine.so.1)
endif()

set(_tesseract_engine_library "${_tesseract_engine_sdk}/${_tesseract_engine_library_name}")

# The engine's build configurations. A universal macOS build names two, which
# cmake/BuildEngine.cmake joins into one library. The list is passed with commas.
if(WIN32)
    set(_tesseract_engine_configs windows-msvc)
elseif(APPLE)
    set(_tesseract_engine_archs ${CMAKE_OSX_ARCHITECTURES})
    if(NOT _tesseract_engine_archs)
        set(_tesseract_engine_archs ${CMAKE_SYSTEM_PROCESSOR})
    endif()
    list(TRANSFORM _tesseract_engine_archs PREPEND macos-clang-)
    list(JOIN _tesseract_engine_archs "," _tesseract_engine_configs)
else()
    set(_tesseract_engine_configs linux)
endif()

ExternalProject_Add(tesseract_engine_external
    GIT_REPOSITORY  "${TESSERACT_ENGINE_GIT_REPOSITORY}"
    GIT_TAG         "${TESSERACT_ENGINE_GIT_TAG}"
    GIT_PROGRESS    TRUE
    PREFIX          "${CMAKE_BINARY_DIR}/engine"
    CONFIGURE_COMMAND ""
    BUILD_COMMAND
        ${CMAKE_COMMAND}
        "-DENGINE_SOURCE=<SOURCE_DIR>"
        "-DENGINE_WORK=${CMAKE_BINARY_DIR}/engine/vsebuild"
        "-DENGINE_SDK=${_tesseract_engine_sdk}"
        "-DENGINE_LIBRARY=${_tesseract_engine_library_name}"
        "-DENGINE_BUILD_TYPE=${_tesseract_engine_build_type}"
        "-DENGINE_CONFIGS=${_tesseract_engine_configs}"
        -P "${CMAKE_CURRENT_LIST_DIR}/BuildEngine.cmake"
    INSTALL_COMMAND ""
    BUILD_BYPRODUCTS "${_tesseract_engine_library}"
    USES_TERMINAL_DOWNLOAD  TRUE
    USES_TERMINAL_UPDATE    TRUE
    USES_TERMINAL_BUILD     TRUE
)

# Headers plus the library's path, for code that loads the engine.
add_library(tesseract_engine INTERFACE)
add_dependencies(tesseract_engine tesseract_engine_external)
target_include_directories(tesseract_engine INTERFACE "${_tesseract_engine_sdk}/include")
target_compile_definitions(tesseract_engine INTERFACE
    TESSERACT_ENGINE_LIBRARY_PATH="${_tesseract_engine_library}"
    TESSERACT_WORLD_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets/worlds")
target_link_libraries(tesseract_engine INTERFACE ${CMAKE_DL_LIBS})

# Installed and packaged builds carry the engine and the world assets they load (macOS
# bundles them in ui/macos/CMakeLists.txt). EngineScene finds them relative to the
# executable: Linux <prefix>/lib/tesseract and <prefix>/share/tesseract/worlds, Windows
# next to the exe. A build tree keeps using the absolute paths compiled in above.
if(NOT APPLE)
    if(WIN32)
        set(_tesseract_engine_install_lib bin)
        set(_tesseract_engine_install_worlds bin/worlds)
    else()
        set(_tesseract_engine_install_lib lib/tesseract)
        set(_tesseract_engine_install_worlds share/tesseract/worlds)
    endif()
    if(WIN32)
        install(FILES "${_tesseract_engine_library}" DESTINATION "${_tesseract_engine_install_lib}")
    else()
        # Only the library itself, under its versioned name.
        install(DIRECTORY "${_tesseract_engine_sdk}/lib/"
                DESTINATION "${_tesseract_engine_install_lib}"
                FILES_MATCHING PATTERN "cmake" EXCLUDE
                REGEX "/libengine\\.so\\.[0-9.]+$")
    endif()
    # Only what EngineScene loads: not the generator scripts, previews or unused models.
    install(FILES
        "${CMAKE_SOURCE_DIR}/assets/worlds/world.json"
        "${CMAKE_SOURCE_DIR}/assets/worlds/robot.glb"
        "${CMAKE_SOURCE_DIR}/assets/worlds/green_field.glb"
        "${CMAKE_SOURCE_DIR}/assets/worlds/player.lua"
        "${CMAKE_SOURCE_DIR}/assets/worlds/daylight.lua"
        "${CMAKE_SOURCE_DIR}/assets/worlds/robot.lua"
        "${CMAKE_SOURCE_DIR}/assets/worlds/world.lua"
        DESTINATION "${_tesseract_engine_install_worlds}")
endif()
