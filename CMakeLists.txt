cmake_minimum_required(VERSION 3.16)
project(Orpheus 
    VERSION 0.0.12
    DESCRIPTION "Audio management library built on SoLoud"
    LANGUAGES C CXX
)

# Set C++ standard
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Defines CMAKE_INSTALL_*DIR, used by targets below as well as by install()
include(GNUInstallDirs)

# Export compile commands for IDE integration
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Options
option(ORPHEUS_BUILD_EXAMPLES "Build example applications" ON)
option(ORPHEUS_BUILD_TESTS "Build unit tests" ON)
option(ORPHEUS_USE_PCH "Use precompiled headers" ON)
option(ORPHEUS_ENABLE_OPUS "Decode Opus files (needs the opusfile library)" OFF)

# -----------------------------------------------------------------------------
# Find or Fetch SoLoud dependency
# -----------------------------------------------------------------------------
option(ORPHEUS_USE_SYSTEM_SOLOUD "Prefer system-installed SoLoud" ON)

set(SOLOUD_FOUND_SYSTEM FALSE)

if(ORPHEUS_USE_SYSTEM_SOLOUD)
    # Try to find SoLoud via CMake config first
    find_package(soloud CONFIG QUIET)

    if(NOT soloud_FOUND)
        # Fallback: Try pkg-config
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(SOLOUD QUIET soloud)
        endif()
        
        if(NOT SOLOUD_FOUND)
            # Manual fallback: check common locations
            find_path(SOLOUD_INCLUDE_DIRS 
                NAMES soloud.h
                PATHS 
                    ${SOLOUD_ROOT}/include
                    /usr/local/include
                    /usr/include
                    /opt/homebrew/include
            )
            
            find_library(SOLOUD_LIBRARIES 
                NAMES soloud
                PATHS 
                    ${SOLOUD_ROOT}/lib
                    /usr/local/lib
                    /usr/lib
                    /opt/homebrew/lib
            )
            
            if(SOLOUD_INCLUDE_DIRS AND SOLOUD_LIBRARIES)
                set(SOLOUD_FOUND TRUE)
                set(SOLOUD_FOUND_SYSTEM TRUE)
            endif()
        else()
            set(SOLOUD_FOUND_SYSTEM TRUE)
        endif()
    else()
        set(SOLOUD_FOUND_SYSTEM TRUE)
    endif()
endif()

# -----------------------------------------------------------------------------
# Fetch nlohmann/json for JSON parsing (header-only)
# -----------------------------------------------------------------------------
include(FetchContent)

FetchContent_Declare(
    json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    TRUE
)
FetchContent_GetProperties(json)
if(NOT json_POPULATED)
    FetchContent_Populate(json)
endif()
set(JSON_INCLUDE_DIR ${json_SOURCE_DIR}/include)

# If not found on system, fetch and build from source
if(NOT SOLOUD_FOUND_SYSTEM AND NOT soloud_FOUND)
    message(STATUS "SoLoud not found on system - fetching from GitHub...")
    
    FetchContent_Declare(
        soloud
        GIT_REPOSITORY https://github.com/jarikomppa/soloud.git
        GIT_TAG        RELEASE_20200207
        GIT_SHALLOW    TRUE
    )
    
    # SoLoud build options
    set(SOLOUD_BACKEND_NULL OFF CACHE BOOL "" FORCE)
    set(SOLOUD_BACKEND_SDL2 OFF CACHE BOOL "" FORCE)
    set(SOLOUD_BACKEND_COREAUDIO ON CACHE BOOL "" FORCE)  # macOS default
    set(SOLOUD_BACKEND_MINIAUDIO ON CACHE BOOL "" FORCE)  # Cross-platform fallback
    set(SOLOUD_BACKEND_ALSA OFF CACHE BOOL "" FORCE)
    set(SOLOUD_BACKEND_OPENSLES OFF CACHE BOOL "" FORCE)
    set(SOLOUD_BACKEND_XAUDIO2 OFF CACHE BOOL "" FORCE)
    set(SOLOUD_BACKEND_WINMM OFF CACHE BOOL "" FORCE)
    set(SOLOUD_BACKEND_WASAPI OFF CACHE BOOL "" FORCE)
    
    # Check platform and adjust backends
    if(EMSCRIPTEN)
        # Web: miniaudio only (v0.9.10 has basic WebAudio support;
        #      modern miniaudio is fetched below to replace it)
        set(SOLOUD_BACKEND_COREAUDIO OFF CACHE BOOL "" FORCE)
        set(SOLOUD_BACKEND_ALSA     OFF CACHE BOOL "" FORCE)
        set(SOLOUD_BACKEND_OPENSLES OFF CACHE BOOL "" FORCE)
        set(SOLOUD_BACKEND_WASAPI   OFF CACHE BOOL "" FORCE)
        set(SOLOUD_BACKEND_WINMM    OFF CACHE BOOL "" FORCE)
        set(SOLOUD_BACKEND_XAUDIO2  OFF CACHE BOOL "" FORCE)
        set(SOLOUD_BACKEND_MINIAUDIO ON CACHE BOOL "" FORCE)
    elseif(ANDROID)
        set(SOLOUD_BACKEND_COREAUDIO OFF CACHE BOOL "" FORCE)
        set(SOLOUD_BACKEND_MINIAUDIO OFF CACHE BOOL "" FORCE)
        set(SOLOUD_BACKEND_OPENSLES ON CACHE BOOL "" FORCE)
    elseif(WIN32)
        set(SOLOUD_BACKEND_COREAUDIO OFF CACHE BOOL "" FORCE)
        set(SOLOUD_BACKEND_WASAPI ON CACHE BOOL "" FORCE)
    elseif(UNIX AND NOT APPLE)
        set(SOLOUD_BACKEND_COREAUDIO OFF CACHE BOOL "" FORCE)
        # When cross-compiling for aarch64, only use MINIAUDIO (no ALSA dependencies)
        if(CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
            set(SOLOUD_BACKEND_ALSA OFF CACHE BOOL "" FORCE)
            set(SOLOUD_BACKEND_MINIAUDIO ON CACHE BOOL "" FORCE)
        else()
            set(SOLOUD_BACKEND_ALSA ON CACHE BOOL "" FORCE)
        endif()
    endif()
    
    FetchContent_GetProperties(soloud)
    if(NOT soloud_POPULATED)
        FetchContent_Populate(soloud)
        
        # SoLoud doesn't have a proper CMakeLists.txt at root, so we build it manually
        set(SOLOUD_SRC_DIR ${soloud_SOURCE_DIR}/src)
        set(SOLOUD_INCLUDE_DIR ${soloud_SOURCE_DIR}/include)
        
        # Collect SoLoud source files
        file(GLOB SOLOUD_CORE_SOURCES "${SOLOUD_SRC_DIR}/core/*.cpp" "${SOLOUD_SRC_DIR}/core/*.c")
        file(GLOB_RECURSE SOLOUD_AUDIOSOURCE_SOURCES "${SOLOUD_SRC_DIR}/audiosource/*.cpp" "${SOLOUD_SRC_DIR}/audiosource/*.c")
        file(GLOB SOLOUD_FILTER_SOURCES "${SOLOUD_SRC_DIR}/filter/*.cpp")
        
        # Backend sources based on platform
        set(SOLOUD_BACKEND_SOURCES "")
        if(EMSCRIPTEN)
            # Web: miniaudio backend only
            file(GLOB SOLOUD_BACKEND_SOURCES "${SOLOUD_SRC_DIR}/backend/miniaudio/*.cpp")
        elseif(APPLE)
            file(GLOB SOLOUD_BACKEND_SOURCES "${SOLOUD_SRC_DIR}/backend/coreaudio/*.cpp")
        elseif(WIN32)
            file(GLOB SOLOUD_BACKEND_SOURCES "${SOLOUD_SRC_DIR}/backend/wasapi/*.cpp")
        elseif(ANDROID)
            file(GLOB SOLOUD_BACKEND_SOURCES "${SOLOUD_SRC_DIR}/backend/opensles/*.cpp" "${SOLOUD_SRC_DIR}/backend/opensles/*.c")
        elseif(UNIX AND NOT ANDROID)
            # When cross-compiling for aarch64, skip ALSA (use MINIAUDIO only)
            if(NOT (CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64"))
                file(GLOB SOLOUD_BACKEND_SOURCES "${SOLOUD_SRC_DIR}/backend/alsa/*.cpp")
            endif()
        endif()
        
        # Add miniaudio backend as fallback (not on Android, not on Emscripten where it's the primary)
        if(NOT ANDROID AND NOT EMSCRIPTEN)
            file(GLOB SOLOUD_MINIAUDIO_SOURCES "${SOLOUD_SRC_DIR}/backend/miniaudio/*.cpp")
            list(APPEND SOLOUD_BACKEND_SOURCES ${SOLOUD_MINIAUDIO_SOURCES})
        endif()
        
        # Create SoLoud library
        add_library(soloud_fetched STATIC
            ${SOLOUD_CORE_SOURCES}
            ${SOLOUD_AUDIOSOURCE_SOURCES}
            ${SOLOUD_FILTER_SOURCES}
            ${SOLOUD_BACKEND_SOURCES}
        )
        
        target_include_directories(soloud_fetched 
            PUBLIC 
                $<BUILD_INTERFACE:${SOLOUD_INCLUDE_DIR}>
                $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/soloud>
        )

        # ---------------------------------------------------------------------
        # Emscripten: fetch modern miniaudio (v0.11.21) to replace the old
        # v0.9.10 embedded in SoLoud, which lacks AudioWorklet support.
        # ---------------------------------------------------------------------
        if(EMSCRIPTEN)
            FetchContent_Declare(
                miniaudio_modern
                GIT_REPOSITORY https://github.com/mackron/miniaudio.git
                GIT_TAG        0.11.21
                GIT_SHALLOW    TRUE
            )
            FetchContent_MakeAvailable(miniaudio_modern)
            # Prepend so soloud_miniaudio.cpp picks up the new miniaudio.h
            # before the old one bundled in SoLoud's include dir.
            target_include_directories(soloud_fetched BEFORE PRIVATE
                ${miniaudio_modern_SOURCE_DIR}
            )
            target_compile_definitions(soloud_fetched PRIVATE
                WITH_MINIAUDIO
                MA_ENABLE_AUDIO_WORKLETS
            )
        endif()

        # Platform-specific definitions and links
        if(EMSCRIPTEN)
            # Nothing extra to link - WebAudio is provided by the browser
            # Linker flags are set on the orpheus target below
        elseif(APPLE)
            target_compile_definitions(soloud_fetched PRIVATE WITH_COREAUDIO WITH_MINIAUDIO)
            find_library(COREAUDIO_FRAMEWORK CoreAudio)
            find_library(AUDIOTOOLBOX_FRAMEWORK AudioToolbox)
            target_link_libraries(soloud_fetched PUBLIC ${COREAUDIO_FRAMEWORK} ${AUDIOTOOLBOX_FRAMEWORK})
            if(NOT IOS)
                # This miniaudio cannot load the frameworks at run time on
                # current macOS. It is needed for more than two channels.
                target_compile_definitions(soloud_fetched PRIVATE MA_NO_RUNTIME_LINKING)
                find_library(COREFOUNDATION_FRAMEWORK CoreFoundation)
                find_library(AUDIOUNIT_FRAMEWORK AudioUnit)
                target_link_libraries(soloud_fetched PUBLIC ${COREFOUNDATION_FRAMEWORK} ${AUDIOUNIT_FRAMEWORK})
            endif()
        elseif(WIN32)
            target_compile_definitions(soloud_fetched PRIVATE WITH_WASAPI WITH_MINIAUDIO)
        elseif(ANDROID)
            target_compile_definitions(soloud_fetched PRIVATE WITH_OPENSLES)
            target_link_libraries(soloud_fetched PUBLIC OpenSLES)
        elseif(UNIX AND NOT ANDROID)
            # When cross-compiling for aarch64, use MINIAUDIO only (no ALSA)
            if(CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
                target_compile_definitions(soloud_fetched PRIVATE WITH_MINIAUDIO)
            else()
                target_compile_definitions(soloud_fetched PRIVATE WITH_ALSA WITH_MINIAUDIO)
                find_package(ALSA QUIET)
                if(ALSA_FOUND)
                    target_link_libraries(soloud_fetched PUBLIC ${ALSA_LIBRARIES})
                    target_include_directories(soloud_fetched PRIVATE ${ALSA_INCLUDE_DIRS})
                endif()
            endif()
        endif()
        
        # Suppress warnings in third-party code
        if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
            target_compile_options(soloud_fetched PRIVATE -w)
        elseif(MSVC)
            target_compile_options(soloud_fetched PRIVATE /w)
        endif()
        
        set(SOLOUD_FETCHED TRUE)
    endif()
endif()

# -----------------------------------------------------------------------------
# Orpheus Library
# -----------------------------------------------------------------------------
# Collect source files
set(ORPHEUS_SOURCES
    src/AudioManager.cpp
    src/OcclusionProcessor.cpp
    src/ReverbBus.cpp
    src/VoicePool.cpp
    src/Bus.cpp
    src/MixZone.cpp
    src/ReverbZone.cpp
    src/SoundBank.cpp
    src/ResourceIO.cpp
    src/AudioCodec.cpp
    src/ConvolutionReverb.cpp
    src/Event.cpp
    src/AudioZone.cpp
    src/Ducker.cpp
    src/MusicManager.cpp
)

set(ORPHEUS_HEADERS
    include/AudioManager.h
    include/ResourceProvider.h
    include/Bus.h
    include/DSPFilters.h
    include/Event.h
    include/Parameter.h
    include/Profiler.h
    include/VirtualVoiceManager.h
)


# Create the library
add_library(orpheus ${ORPHEUS_SOURCES} ${ORPHEUS_HEADERS})
add_library(Orpheus::orpheus ALIAS orpheus)
# The public headers need C++17, so consumers must inherit it
target_compile_features(orpheus PUBLIC cxx_std_17)

# Prevent min/max macro conflicts on Windows
if(WIN32)
    target_compile_definitions(orpheus PRIVATE NOMINMAX)
endif()

# Include directories
target_include_directories(orpheus 
    PUBLIC 
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/orpheus>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# Link SoLoud and add JSON include directory
target_include_directories(orpheus PRIVATE ${JSON_INCLUDE_DIR})

if(soloud_FOUND)
    target_link_libraries(orpheus PRIVATE soloud::soloud)
elseif(SOLOUD_FETCHED)
    target_link_libraries(orpheus PRIVATE soloud_fetched)
else()
    target_include_directories(orpheus PRIVATE ${SOLOUD_INCLUDE_DIRS})
    target_link_libraries(orpheus PRIVATE ${SOLOUD_LIBRARIES})
endif()

# Optional Opus decoding
if(ORPHEUS_ENABLE_OPUS)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(OPUSFILE REQUIRED IMPORTED_TARGET opusfile)
    target_link_libraries(orpheus PRIVATE PkgConfig::OPUSFILE)
    target_compile_definitions(orpheus PRIVATE ORPHEUS_HAS_OPUS)
endif()

# -----------------------------------------------------------------------------
# Emscripten-specific settings (library-level)
# -----------------------------------------------------------------------------
if(EMSCRIPTEN)
    # PCH is not reliably supported by Emscripten
    set(ORPHEUS_USE_PCH OFF)
    # Tests and examples require a browser runtime to run audio
    set(ORPHEUS_BUILD_TESTS    OFF)
    set(ORPHEUS_BUILD_EXAMPLES OFF)
    message(STATUS "Emscripten build: PCH/tests/examples disabled")
    message(STATUS "  AudioWorklet linker flags are set on orpheus_web executable")

    # -sWASM_WORKERS=1 / -sAUDIO_WORKLET=1 forces --shared-memory at link time.
    # Every .o that gets linked must declare atomics+bulk-memory support or
    # wasm-ld will reject it even if the object itself never uses atomics.
    # These flags are safe for single-threaded code — they only enable
    # the WebAssembly extensions at the ISA level.
    # -pthread provides the real mutexes SoLoud and std::mutex need; without it
    # recent Emscripten versions fail to link pthread_mutex_lock.
    target_compile_options(orpheus PRIVATE -pthread -matomics -mbulk-memory)
    if(SOLOUD_FETCHED)
        target_compile_options(soloud_fetched PRIVATE -pthread -matomics -mbulk-memory)
    endif()
endif()


# Precompiled headers
if(ORPHEUS_USE_PCH AND CMAKE_VERSION VERSION_GREATER_EQUAL "3.16")
    target_precompile_headers(orpheus PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/pch.h)
endif()

# Compiler warnings
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    target_compile_options(orpheus PRIVATE -Wall -Wextra -Wpedantic)
elseif(MSVC)
    target_compile_options(orpheus PRIVATE /W4)
endif()

# -----------------------------------------------------------------------------
# Example Application
# -----------------------------------------------------------------------------
if(ORPHEUS_BUILD_EXAMPLES)
    add_executable(orpheus_example example/main.cpp)
    target_include_directories(orpheus_example PRIVATE ${JSON_INCLUDE_DIR})
    target_link_libraries(orpheus_example PRIVATE orpheus)
    if(WIN32)
        target_compile_definitions(orpheus_example PRIVATE NOMINMAX)
    endif()
    
    # Copy assets for examples
    add_custom_command(TARGET orpheus_example POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/assets
            $<TARGET_FILE_DIR:orpheus_example>/assets
        COMMENT "Copying assets to build directory"
    )

    add_executable(orpheus_example_2 example/example_2.cpp)
    target_include_directories(orpheus_example_2 PRIVATE ${JSON_INCLUDE_DIR})
    target_link_libraries(orpheus_example_2 PRIVATE orpheus)
    if(WIN32)
        target_compile_definitions(orpheus_example_2 PRIVATE NOMINMAX)
    endif()

    add_custom_command(TARGET orpheus_example_2 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/assets
            $<TARGET_FILE_DIR:orpheus_example_2>/assets
        COMMENT "Copying assets for example 2"
    )
endif()

# -----------------------------------------------------------------------------
# Web Example (Emscripten only)
# -----------------------------------------------------------------------------
if(EMSCRIPTEN)
    # The custom AudioWorklet backend source — compiled with atomics+bulk-memory
    # so it can run on the Wasm audio worklet thread.  We compile it as a
    # separate object library so only this file gets the extra flags.
    add_library(orpheus_web_backend OBJECT
        src/backend/soloud_emscripten_audioworklet.cpp)
    target_include_directories(orpheus_web_backend PRIVATE
        ${SOLOUD_INCLUDE_DIR}
        include)
    target_compile_options(orpheus_web_backend PRIVATE
        -pthread
        -matomics
        -mbulk-memory)
    target_link_options(orpheus_web_backend PRIVATE
        -matomics
        -mbulk-memory)

    # Main web executable — links orpheus + the backend object
    add_executable(orpheus_web example/example_web.cpp)
    target_include_directories(orpheus_web PRIVATE ${JSON_INCLUDE_DIR})
    target_link_libraries(orpheus_web PRIVATE orpheus $<TARGET_OBJECTS:orpheus_web_backend>)

    # example_web.cpp must also be compiled with atomics+bulk-memory because
    # -sWASM_WORKERS=1 emits --shared-memory at link time, which requires ALL .o
    # files to declare they support those features.
    target_compile_options(orpheus_web PRIVATE -pthread -matomics -mbulk-memory)


    # .html suffix is required for --shell-file to produce an HTML output
    set_target_properties(orpheus_web PROPERTIES
        OUTPUT_NAME "orpheus_web"
        SUFFIX      ".html"
    )

    # Link flags for the AudioWorklet build
    target_link_options(orpheus_web PRIVATE
        # Exported C functions callable from JavaScript
        "-sEXPORTED_FUNCTIONS=['_main','_malloc','_free',\
'_orpheus_init','_orpheus_is_ready','_orpheus_mark_ready','_orpheus_mark_failed',\
'_orpheus_play_music','_orpheus_play_waterfall','_orpheus_play_cave','_orpheus_play_sfx',\
'_orpheus_set_music_volume','_orpheus_set_sfx_volume',\
'_orpheus_apply_underwater','_orpheus_apply_above',\
'_orpheus_stop_all','_orpheus_get_listener_x']"
        # Expose runtime helpers + HEAP views for any EM_ASM still in SoLoud
        "-sEXPORTED_RUNTIME_METHODS=['ccall','cwrap',\
'HEAPU8','HEAPU16','HEAPU32','HEAP8','HEAP16','HEAP32','HEAPF32','HEAPF64']"
        # AudioWorklet backend requires atomics + bulk-memory on the linker line too
        -pthread
        -matomics
        -mbulk-memory
        # Enable Emscripten's AudioWorklet + Wasm Workers infrastructure
        -sAUDIO_WORKLET=1
        -sWASM_WORKERS=1
        # Memory
        -sALLOW_MEMORY_GROWTH=1
        # Embed assets into the WASM virtual filesystem
        "--preload-file=${CMAKE_CURRENT_SOURCE_DIR}/assets@/assets"
        # Custom HTML shell (contains {{{ SCRIPT }}} placeholder)
        "--shell-file=${CMAKE_CURRENT_SOURCE_DIR}/example/example_web.html"
    )

    # Copy build outputs to web-dist
    add_custom_command(TARGET orpheus_web POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/web-dist
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_BINARY_DIR}/orpheus_web.js
            ${CMAKE_BINARY_DIR}/orpheus_web.wasm
            ${CMAKE_BINARY_DIR}/orpheus_web.html
            ${CMAKE_BINARY_DIR}/web-dist/
        COMMENT "Copying web output to build/web-dist/"
    )

    message(STATUS "Web example target 'orpheus_web' configured (AudioWorklet backend)")
    message(STATUS "  Output: build/orpheus_web.html + .js + .wasm")
    message(STATUS "  Serve:  cd build && python3 -m http.server 8080")
endif()



# -----------------------------------------------------------------------------
# Installation
# -----------------------------------------------------------------------------
# Install targets - include soloud_fetched if we built it
if(SOLOUD_FETCHED)
    install(TARGETS orpheus soloud_fetched
        EXPORT OrpheusTargets
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
    
    # Install SoLoud headers too
    install(DIRECTORY ${SOLOUD_INCLUDE_DIR}/
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/soloud
    )
else()
    install(TARGETS orpheus
        EXPORT OrpheusTargets
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
endif()

install(DIRECTORY include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/orpheus
    FILES_MATCHING PATTERN "*.h"
)

install(EXPORT OrpheusTargets
    FILE OrpheusTargets.cmake
    NAMESPACE Orpheus::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Orpheus
)

# Package configuration
include(CMakePackageConfigHelpers)

configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/OrpheusConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/OrpheusConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Orpheus
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/OrpheusConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/OrpheusConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/OrpheusConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Orpheus
)

# -----------------------------------------------------------------------------
# Unit Tests (Catch2)
# -----------------------------------------------------------------------------
if(ORPHEUS_BUILD_TESTS)
    include(FetchContent)
    FetchContent_Declare(
        Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.5.0
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(Catch2)

    # Deterministic mixer tests must not open an operating-system audio device.
    if(TARGET soloud_fetched)
        target_sources(soloud_fetched PRIVATE "${soloud_SOURCE_DIR}/src/backend/null/soloud_null.cpp")
        target_compile_definitions(soloud_fetched PRIVATE WITH_NULL)
    endif()

    # Test sources
    file(GLOB ORPHEUS_TEST_SOURCES "tests/*.cpp")

    add_executable(orpheus_tests ${ORPHEUS_TEST_SOURCES})
    target_link_libraries(orpheus_tests PRIVATE orpheus Catch2::Catch2WithMain)
    if(TARGET soloud_fetched)
        target_link_libraries(orpheus_tests PRIVATE soloud_fetched)
    elseif(TARGET soloud::soloud)
        target_link_libraries(orpheus_tests PRIVATE soloud::soloud)
    else()
        target_include_directories(orpheus_tests PRIVATE ${SOLOUD_INCLUDE_DIRS})
    endif()
    target_include_directories(orpheus_tests PRIVATE 
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${JSON_INCLUDE_DIR}
    )
    target_compile_definitions(orpheus_tests PRIVATE
        ORPHEUS_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
    if(WIN32)
        target_compile_definitions(orpheus_tests PRIVATE NOMINMAX)
    endif()

    # Enable CTest
    include(CTest)
    include(Catch)
    catch_discover_tests(orpheus_tests)
endif()

# -----------------------------------------------------------------------------
# Performance Benchmarks (Google Benchmark)
# -----------------------------------------------------------------------------
option(ORPHEUS_BUILD_BENCHMARKS "Build performance benchmarks" OFF)

if(ORPHEUS_BUILD_BENCHMARKS)
    FetchContent_Declare(
        benchmark
        GIT_REPOSITORY https://github.com/google/benchmark.git
        GIT_TAG v1.8.3
        GIT_SHALLOW TRUE
    )
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(benchmark)

    # Benchmark sources
    file(GLOB ORPHEUS_BENCHMARK_SOURCES "benchmarks/*.cpp")

    add_executable(orpheus_benchmarks ${ORPHEUS_BENCHMARK_SOURCES})
    target_link_libraries(orpheus_benchmarks PRIVATE orpheus benchmark::benchmark)
    target_include_directories(orpheus_benchmarks PRIVATE 
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${JSON_INCLUDE_DIR}
    )

    # Optimize benchmarks
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(orpheus_benchmarks PRIVATE -O3 -march=native)
    elseif(MSVC)
        target_compile_options(orpheus_benchmarks PRIVATE /O2)
    endif()
endif()

# -----------------------------------------------------------------------------
# Fuzzing (libFuzzer)
# -----------------------------------------------------------------------------
option(ORPHEUS_BUILD_FUZZER "Build fuzz tests (requires Clang)" OFF)

if(ORPHEUS_BUILD_FUZZER)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|AppleClang")
        message(FATAL_ERROR "Fuzzing requires Clang compiler. Use -DCMAKE_CXX_COMPILER=clang++")
    endif()

    # Fuzz sources
    file(GLOB ORPHEUS_FUZZ_SOURCES "fuzz/*.cpp")

    foreach(fuzz_source ${ORPHEUS_FUZZ_SOURCES})
        get_filename_component(fuzz_name ${fuzz_source} NAME_WE)
        add_executable(${fuzz_name} ${fuzz_source})
        target_link_libraries(${fuzz_name} PRIVATE orpheus)
        target_include_directories(${fuzz_name} PRIVATE 
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${JSON_INCLUDE_DIR}
        )
        target_compile_options(${fuzz_name} PRIVATE 
            -fsanitize=fuzzer,address,undefined
            -fno-omit-frame-pointer
            -g
        )
        target_link_options(${fuzz_name} PRIVATE 
            -fsanitize=fuzzer,address,undefined
        )
    endforeach()

    message(STATUS "Fuzz targets created. Run with: ./fuzz_json_parser fuzz/corpus/")
endif()

# -----------------------------------------------------------------------------
# Code Coverage (gcov/llvm-cov)
# -----------------------------------------------------------------------------
option(ORPHEUS_ENABLE_COVERAGE "Enable code coverage instrumentation" OFF)

if(ORPHEUS_ENABLE_COVERAGE)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
        # GCC: Use gcov
        set(COVERAGE_FLAGS "--coverage -fprofile-arcs -ftest-coverage")
        set(COVERAGE_LINK_FLAGS "--coverage")
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|AppleClang")
        # Clang: Use llvm-cov
        set(COVERAGE_FLAGS "-fprofile-instr-generate -fcoverage-mapping")
        set(COVERAGE_LINK_FLAGS "-fprofile-instr-generate")
    else()
        message(WARNING "Code coverage not supported for ${CMAKE_CXX_COMPILER_ID}")
        set(COVERAGE_FLAGS "")
        set(COVERAGE_LINK_FLAGS "")
    endif()

    if(COVERAGE_FLAGS)
        # Add coverage flags to library
        target_compile_options(orpheus PRIVATE ${COVERAGE_FLAGS})
        target_link_options(orpheus PRIVATE ${COVERAGE_LINK_FLAGS})

        # Add coverage to tests
        if(ORPHEUS_BUILD_TESTS)
            target_compile_options(orpheus_tests PRIVATE ${COVERAGE_FLAGS})
            target_link_options(orpheus_tests PRIVATE ${COVERAGE_LINK_FLAGS})
        endif()

        # Custom target for coverage report
        if(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
            add_custom_target(coverage
                COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/coverage
                COMMAND lcov --capture --directory . --output-file coverage/coverage.info --ignore-errors source
                COMMAND lcov --remove coverage/coverage.info '/usr/*' '*/build/*' --output-file coverage/coverage.info
                COMMAND genhtml coverage/coverage.info --output-directory coverage/html
                WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
                COMMENT "Generating HTML coverage report in build/coverage/html/"
            )
        elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|AppleClang")
            add_custom_target(coverage
                COMMAND llvm-profdata merge -sparse default.profraw -o coverage.profdata
                COMMAND llvm-cov show ./orpheus_tests -instr-profile=coverage.profdata -format=html -output-dir=coverage
                WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
                COMMENT "Generating HTML coverage report in build/coverage/"
            )
        endif()

        message(STATUS "Code coverage enabled. Run tests then: cmake --build build --target coverage")
    endif()
endif()

# -----------------------------------------------------------------------------
# Summary
# -----------------------------------------------------------------------------
if(SOLOUD_FETCHED)
    set(SOLOUD_SOURCE "fetched from GitHub")
elseif(soloud_FOUND)
    set(SOLOUD_SOURCE "system (CMake package)")
else()
    set(SOLOUD_SOURCE "system")
endif()

message(STATUS "")
message(STATUS "Orpheus ${PROJECT_VERSION}")
message(STATUS "  SoLoud:                  ${SOLOUD_SOURCE}")
message(STATUS "  Build examples:          ${ORPHEUS_BUILD_EXAMPLES}")
message(STATUS "  Build tests:             ${ORPHEUS_BUILD_TESTS}")
message(STATUS "  Build benchmarks:        ${ORPHEUS_BUILD_BENCHMARKS}")
message(STATUS "  Build fuzzer:            ${ORPHEUS_BUILD_FUZZER}")
message(STATUS "  Code coverage:           ${ORPHEUS_ENABLE_COVERAGE}")
message(STATUS "  Use precompiled headers: ${ORPHEUS_USE_PCH}")
message(STATUS "")

