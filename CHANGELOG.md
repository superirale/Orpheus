# Changelog

All notable changes to Orpheus will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.0.9] - 2026-11-29

### Added
- Host resource providers for sound banks, short sounds, playlists, streamed events and music, with seekable readers retained through playback and fades.
- JSON-text bank loading and checked standalone event/music playback APIs.
- Deterministic virtual-resource mixer tests and an optional silent native manager test.

### Fixed
- Align the public version header with the CMake release version.
- Propagate resource/decoder failures instead of attempting to play unloaded sources.
- Preserve existing music when a new track cannot load; report queued music failures.
- Release finished event/music sources and their readers during updates and shutdown.
- Correct beat/bar queue transitions to compare against the preceding update.
- Reject non-array banks and avoid partial registration of invalid banks.
- Align the public version header with the CMake release version.

## [0.0.8] - 2026-02-22

### Added
- **WebAssembly**: Full Emscripten build target (`orpheus-wasm`) included in release pipeline.
- **WebAssembly**: AudioWorklet backend via modern miniaudio (v0.11.21), replacing the older miniaudio bundled with SoLoud.
- **WebAssembly**: Custom `soloud_emscripten_audioworklet.cpp` backend with `MA_ENABLE_AUDIO_WORKLETS` support.
- **Build**: Emscripten web build now only compiles the library (`--target orpheus`), excluding the interactive demo from the release artifact.

### Fixed
- **WebAssembly**: Playlist-backed music events now loop correctly (`loopPlaylist = true`) so bus volume changes apply to live voice handles.

## [0.0.7] - 2026-01-30

### Added
- **Build**: Added arm64 Linux build to release pipeline for ARM-based Linux systems (Raspberry Pi, AWS Graviton, etc.)

## [0.0.6] - 2026-01-13

### Added
- **Core Audio**: Added `startDelay` to events for delayed playback.
- **Playlists**: Added `interval` (delay between tracks) and `loopPlaylist` (repeat behavior).
- **Playlists**: Complete support for `Sequential`, `Random`, and `Shuffle` modes with intervals.
- **Example**: `example_2.cpp` demonstrating delays and looping.

## [0.0.1] - 2026-01-02

### Added

#### Core Audio
- Event system with JSON-based registration and playback
- Bus routing (Master, SFX, Music channels)
- Snapshot system for mix state save/restore with configurable fade times
- Voice pool with virtual voices and voice stealing (prevents CPU spikes)
- Global parameters that drive audio behavior
- Vorbis/Opus audio codec support

#### 3D Audio
- Handle-based listener system (supports multiple listeners)
- Audio zones with distance-based volume falloff (sphere, box, polygon shapes)
- Zone crossfading for smooth transitions when zones overlap
- Dynamic zones (move or scale during gameplay)
- Mix zones for priority-based snapshot regions
- Doppler effect for moving 3D sounds
- Distance curves (linear, logarithmic, inverse square, custom)

#### DSP & Effects
- Occlusion & obstruction (physical geometry affects sound)
- Sidechaining/ducking (music ducks during dialogue)
- Compressor/limiter on buses
- Reverb buses with Freeverb DSP
- Convolution reverb with impulse response support

#### Advanced Features
- Interactive music (stingers, transitions, beat-synced segments)
- RTPC curves for parameter-to-effect automation
- Markers/cues with callbacks at specific audio positions
- Randomization (pitch/volume variation, playlist shuffle)
- HDR audio with LUFS loudness normalization (ITU-R BS.1770)
- Surround audio (5.1/7.1) with VBAP panning
- Ray-traced acoustics with reflections and material absorption

#### Developer Experience
- `Result<T>` error handling pattern
- Configurable logging (Debug/Info/Warn/Error) with callbacks
- Profiler (voice count, CPU usage, memory stats)
- Unit tests with Catch2
- Benchmarks with Google Benchmark
- JSON fuzzing with libFuzzer
- Code coverage with lcov/llvm-cov
- GitHub Actions CI/CD pipeline
- Doxygen documentation in headers

#### Build & Platform
- CMake build system with FetchContent for dependencies
- C++17 required
- Cross-platform (macOS, Linux, Windows)
- Windows build compatibility fixes for min/max macros
