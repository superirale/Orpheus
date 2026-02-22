# CMake toolchain file for cross-compiling to WebAssembly via Emscripten
#
# Usage:
#   emcmake cmake -B build-web \
#       -DCMAKE_BUILD_TYPE=Release \
#       -DORPHEUS_BUILD_TESTS=OFF \
#       -DORPHEUS_BUILD_EXAMPLES=OFF
#
# Or explicitly with this toolchain file:
#   cmake -B build-web \
#       -DCMAKE_TOOLCHAIN_FILE=.github/emscripten-toolchain.cmake \
#       -DCMAKE_BUILD_TYPE=Release
#
# Prerequisites: Emscripten SDK must be installed and activated.
#   https://emscripten.org/docs/getting_started/downloads.html

set(CMAKE_SYSTEM_NAME Emscripten)
set(CMAKE_SYSTEM_VERSION 1)

# Locate emcc/em++ from EMSDK environment or PATH
find_program(EMCC emcc HINTS $ENV{EMSDK}/upstream/emscripten)
find_program(EMCXX em++ HINTS $ENV{EMSDK}/upstream/emscripten)

if(NOT EMCC OR NOT EMCXX)
    message(FATAL_ERROR
        "Emscripten compilers (emcc/em++) not found.\n"
        "Please install and activate the Emscripten SDK:\n"
        "  https://emscripten.org/docs/getting_started/downloads.html\n"
        "Then source emsdk_env.sh before running CMake."
    )
endif()

set(CMAKE_C_COMPILER   ${EMCC})
set(CMAKE_CXX_COMPILER ${EMCXX})

# Don't try to find host system libraries
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
