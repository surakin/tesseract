# Builds the 3D engine with its own build tool (vsebuild) and puts the SDK Tesseract uses
# (the public C headers and the shared library) into ENGINE_SDK. Run by cmake/Engine.cmake
# as `cmake -P`, at build time.
#
#   ENGINE_SOURCE      the engine's checkout
#   ENGINE_WORK        build trees, the build tool and the staging installs
#   ENGINE_SDK         destination: include/engine/ and ENGINE_LIBRARY
#   ENGINE_LIBRARY     the library's path relative to ENGINE_SDK
#   ENGINE_BUILD_TYPE  debug, release, relwithdebinfo or minsizerel
#   ENGINE_CONFIGS     vsebuild configurations, comma-separated; more than one is joined
#                      into a universal library with lipo (macOS)

cmake_minimum_required(VERSION 3.21)

function(run)
    execute_process(COMMAND ${ARGV} WORKING_DIRECTORY "${ENGINE_SOURCE}" COMMAND_ERROR_IS_FATAL ANY)
endfunction()

# The build tool is compiled again only when the engine's commit changes.
if(CMAKE_HOST_WIN32)
    set(tool "${ENGINE_WORK}/bootstrap/vsebuild.exe")
else()
    set(tool "${ENGINE_WORK}/bootstrap/vsebuild")
endif()
execute_process(COMMAND git -C "${ENGINE_SOURCE}" rev-parse HEAD
    OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
set(stamp "${ENGINE_WORK}/bootstrap/commit")
set(built "")
if(EXISTS "${stamp}")
    file(READ "${stamp}" built)
endif()
if(NOT EXISTS "${tool}" OR NOT built STREQUAL commit)
    if(CMAKE_HOST_WIN32)
        find_program(powershell NAMES pwsh powershell REQUIRED)
        run("${powershell}" -NoProfile -NonInteractive -ExecutionPolicy Bypass
            -File "${ENGINE_SOURCE}/bootstrap.ps1" -Out "${tool}")
    else()
        run(bash "${ENGINE_SOURCE}/bootstrap.sh" --out "${tool}")
    endif()
    file(WRITE "${stamp}" "${commit}")
endif()

string(REPLACE "," ";" configs "${ENGINE_CONFIGS}")
set(libraries "")
foreach(config IN LISTS configs)
    set(tree --root "${ENGINE_SOURCE}" --build-dir "${ENGINE_WORK}/${config}")
    set(stage "${ENGINE_WORK}/stage-${config}")
    run("${tool}" configure ${config} --shared --build-type ${ENGINE_BUILD_TYPE} ${tree})
    run("${tool}" build engine ${tree})
    run("${tool}" install "${stage}" ${tree})
    list(APPEND libraries "${stage}/${ENGINE_LIBRARY}")
endforeach()

# Only changed files are copied, so a build with nothing new recompiles nothing here.
file(GLOB headers "${stage}/include/engine/*.h")
file(MAKE_DIRECTORY "${ENGINE_SDK}/include/engine")
foreach(header IN LISTS headers)
    get_filename_component(name "${header}" NAME)
    file(COPY_FILE "${header}" "${ENGINE_SDK}/include/engine/${name}" ONLY_IF_DIFFERENT)
endforeach()

set(library "${ENGINE_SDK}/${ENGINE_LIBRARY}")
get_filename_component(library_dir "${library}" DIRECTORY)
file(MAKE_DIRECTORY "${library_dir}")
# A build directory from the engine's CMake build holds symlinks and versioned files here.
file(GLOB old "${library_dir}/libengine*")
foreach(file IN LISTS old)
    if(IS_SYMLINK "${file}" OR NOT file STREQUAL library)
        file(REMOVE "${file}")
    endif()
endforeach()

list(LENGTH libraries count)
if(count GREATER 1)
    set(universal "${ENGINE_WORK}/universal.dylib")
    run(lipo -create ${libraries} -output "${universal}")
    set(libraries "${universal}")
endif()
file(COPY_FILE "${libraries}" "${library}" ONLY_IF_DIFFERENT)
