# Changelog

All notable changes to Orpheus will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.0.13] - 2026-12-31

### Fixed
- **Web**: Audio no longer freezes the page once it starts. The mix-load meter timed each block with `std::chrono::steady_clock`, which terminates the program in an AudioWorklet (it has no `performance.now()`, so `CLOCK_MONOTONIC` fails). The audio thread then died holding SoLoud's mutex, and the next `AudioManager::Update()` waited on it forever. The web meter now uses `emscripten_get_now()`, which falls back to `Date.now()` there.

## [0.0.12] - 2026-12-24

### Added
- The full MIT license text, in the repository and in the release packages.
- `AudioManager::SetOutputVolume()` and `GetOutputVolume()` for the volume of the whole output, applied at once after every bus.
- `AudioManager::GetBackendInfo()` with the backend name, sample rate and channel count.
- `AudioManager::GetPlayingSoundCount()`, which counts events, direct sounds and music but not buses, so it is 0 once every sound has ended.
- `IsSoundPlaying()`, `StopSound()`, `SetSoundVolume()`, `GetSoundVolume()`, `SetSoundPan()` and `SetSoundLooping()` for handles from `PlayEventDirect()`.
- `AudioManager::CheckSound()` to check that encoded audio can be decoded, without playing it.

With these, games no longer need `GetNativeEngine()` and SoLoud's headers for these tasks.

### Fixed
- **Web**: `Init()` creates the mutex that keeps engine calls and AudioWorklet mixing apart. Before, every call raced the mixer, and debug builds aborted.
- The voice that feeds a reverb bus can no longer be stolen.

## [0.0.11] - 2026-12-24

### Fixed
- **Windows**: The release package contains `orpheus.lib` again; it was missing from 0.0.9 and 0.0.10. A release now fails instead of publishing a package without it.

## [0.0.10] - 2026-12-24

### Added
- `AudioManager::InitHeadless()` for running without an audio device, and mixing tests that use it.
- `AudioManager::SetVoicePosition()`, which was documented but missing.
- Positional sounds pan left and right with the listener's position and orientation.
- Opus events and decoding with `-DORPHEUS_ENABLE_OPUS=ON` (needs opusfile).
- CI builds and runs a small project against the installed package.
- 5.1, 7.1 and mono output with `Init(layout)` and `InitHeadless(rate, buffer, layout)`. Stereo stays the default.

### Changed
- Overlapping reverb zones follow their priorities; before, priorities were ignored. Zones of equal priority still play together.
- `AudioStats::cpuUsage` is the measured mixing load and `memoryUsed` the size of decoded sounds and impulse responses; both were guesses based on the voice count.
- `SurroundPanner` pans between the two nearest speakers instead of spreading over most of them, and `ApplyCenterBias()` keeps the power constant.
- `PlayEvent(name)` without a position is now 2D. `PlayEvent(name, position)` fades with distance up to `maxDistance`; pass a position to keep occlusion and Doppler.
- `Master` volume now scales every other bus.
- `MusicManager` playback goes through the `Music` bus, or the event's own bus if it names another one.
- `ResetEventVolume()` resets the event's bus to 1.0, because event volume is now applied separately.
- `CreateBus()` keeps an existing bus instead of replacing it.
- Buses are now real SoLoud buses that play into `Master`, so `Bus` volume and effects act on the bus's mixed signal.
- Positional sounds feed every reverb bus and enabled convolution reverb. Zones scale a reverb bus's own wet level instead of a fixed 0.8, and only for buses that have a zone.
- `CreateConvolutionReverb()` fails before `Init()` and for files that cannot be loaded.
- `ReverbBus::SendToReverb()`, which never did anything, is deprecated.
- Up to `SetMaxVoices()` voices are really mixed; SoLoud used to stop at 16.
- `SoundBank.h` no longer includes nlohmann/json, so users of the library don't need it.
- **macOS**: programs that link the prebuilt library without CMake also need `-framework CoreFoundation -framework AudioUnit`, besides CoreAudio and AudioToolbox.

### Fixed
- `SetVoiceSurroundGains()` reaches the center, LFE and surround speakers, and is no longer undone by the next `Update()` for positional sounds. `SetVoiceLFEGain()` and `SetVoiceCenterBias()` work. All three accept voice IDs from `PlayEvent()`.
- Bus volumes, snapshots and ducking now affect sounds started with `PlayEvent()`.
- Events play on the bus named in their descriptor instead of always using `Master`.
- Doppler multiplies the event's pitch instead of replacing it.
- Ducking reacts only to sounds on the sidechain bus, and no longer overwrites the target bus's volume.
- Reused voices no longer inherit velocity or markers from the previous sound.
- A voice whose slot is stolen stops sounding instead of playing on past the voice limit.
- Mix zones blend their snapshot by distance, and their fades finish in the configured time.
- A stolen sound resumes where it would be by then instead of restarting, and ends silently if it would be over. Sounds out of earshot free their voice slot.
- Bus compressors and limiters process audio; they had no effect.
- Reverb buses are audible; nothing was ever sent to them. Snapshots apply their reverb settings.
- Convolution reverb loads the given impulse response instead of a synthetic one, and is audible.
- Ray tracing affects positional voices, gives repeatable results, and no longer drops rays that pass the listener on their way out of the scene.
- Box and polygon zones use their real shape instead of a sphere around it.
- HDR processes every channel, measures loudness correctly at any sample rate, adapts in 100 ms as intended, and no longer cuts out on peaks above full scale.
- The Vorbis decoder returns the file's audio instead of silence, and `CreateDecoder()` recognizes `.opus`.
- Occlusion queries run for every voice at the configured rate instead of for one voice at a time.
- Playlists in `Random` mode with a start delay no longer always begin with the first sound.
- `UnbindRTPC()` no longer breaks other bindings.
- `Update()` before `Init()` does nothing instead of crashing.
- The installed CMake package works: all headers are installed and `find_package(Orpheus)` finds its targets.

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
