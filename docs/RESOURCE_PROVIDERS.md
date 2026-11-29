# Packaged assets and custom resource providers

Android APK assets, engine bundles and virtual files are not ordinary disk
paths. Configure a host reader instead of extracting every sound to disk.
Orpheus does not depend on SDL or Android APIs.

```cpp
audio.SetResourceProvider(openAsset); // may be set before Init()
auto initialized = audio.Init();
if (!initialized) { /* report initialized.GetError() */ }
auto bank = audio.LoadEventsFromFile("content/audio/cozy_events.json");
if (!bank) { /* report bank.GetError(): includes the resource path */ }
auto voice = audio.PlayEvent("step_grass");
if (!voice) { /* report voice.GetError() */ }
```

`openAsset` has type `Orpheus::ResourceProvider`:

```cpp
Orpheus::Result<std::unique_ptr<Orpheus::ResourceReader>>
OpenAsset(const std::string& path);
```

Each open must return a **fresh independent reader** starting at offset zero.
The reader owns its open handle or backing storage and implements:

- `Read(destination, bytes)`: return the bytes read, zero at EOF/error.
  Short reads are supported; Orpheus combines them while data remains.
- `Seek(offset)`: absolute byte position, true on success.
- `Position()` and `Size()`: unsigned byte offsets/length.

All reader operations are `noexcept`. Stream reads/seeks can occur on the
mixer thread: keep them independent of game state and never call Orpheus
from them. The provider's open callback runs on the main thread; exceptions
there become resource errors. Current SoLoud seeks use signed 32-bit offsets,
so resources larger than `INT_MAX` bytes are rejected before decoding.

A configured provider is authoritative. If it returns an error, Orpheus does
not silently try the disk. To restore the existing filesystem behavior:

```cpp
audio.SetResourceProvider({});
```

This affects future opens. Already-playing streams retain their own reader
until playback/fading completes. Call `AudioManager::Update()` as usual to
release finished sources. `Shutdown()` stops voices and closes readers.
Standalone `AudioEvent` owners should call its `Update()` and `StopAll()`;
standalone music uses `MusicManager::Update()` and `Stop(0)`.

## SDL3 adapter (host code)

The host can map the interface onto `SDL_IOFromFile`, `SDL_ReadIO`,
`SDL_SeekIO`, `SDL_TellIO`, `SDL_GetIOSize`, and `SDL_CloseIO`. SDL's Android
file reader can open `content/...` directly inside the APK. The following
adapter owns the SDL handle; no SDL dependency is added to Orpheus:

```cpp
#include <SDL3/SDL.h>
#include <ResourceProvider.h>

class SDLResource final : public Orpheus::ResourceReader {
public:
    SDLResource(SDL_IOStream* io, std::uint64_t size) : io_(io), size_(size) {}
    ~SDLResource() override { SDL_CloseIO(io_); }
    std::size_t Read(unsigned char* out, std::size_t bytes) noexcept override {
        return SDL_ReadIO(io_, out, bytes);
    }
    bool Seek(std::uint64_t offset) noexcept override {
        return offset <= size_ && SDL_SeekIO(io_, Sint64(offset), SDL_IO_SEEK_SET) == Sint64(offset);
    }
    std::uint64_t Position() const noexcept override {
        const auto at = SDL_TellIO(io_);
        return at < 0 ? size_ : std::uint64_t(at);
    }
    std::uint64_t Size() const noexcept override { return size_; }
private:
    SDL_IOStream* io_;
    std::uint64_t size_;
};

Orpheus::Result<std::unique_ptr<Orpheus::ResourceReader>>
OpenAsset(const std::string& path) {
    auto* io = SDL_IOFromFile(path.c_str(), "rb");
    if (!io) return Orpheus::Error(Orpheus::ErrorCode::FileNotFound, SDL_GetError());
    const auto size = SDL_GetIOSize(io);
    if (size < 0) {
        const std::string error = SDL_GetError();
        SDL_CloseIO(io);
        return Orpheus::Error(Orpheus::ErrorCode::InvalidFormat, error);
    }
    std::unique_ptr<Orpheus::ResourceReader> reader =
        std::make_unique<SDLResource>(io, std::uint64_t(size));
    return reader;
}
```

For an engine `.pak` format, provide its seekable stream instead. An in-memory
reader is also valid if it **owns** its encoded bytes (for example a shared
immutable byte buffer); a pointer into a temporary vector is not safe. The
Orpheus streaming adapter does not itself read the entire encoded track into
memory. Its retained reader supplies decoder reads and seeks on demand.

## Bank JSON and load errors

`AudioManager::LoadEventsFromFile` and `SoundBank::LoadFromJsonFile` use the
provider for the bank as well as event audio. Hosts that already loaded JSON
can call `LoadEventsFromJson(text)` or `SoundBank::LoadFromJson(text)` instead.
Banks are JSON arrays, matching the existing `name`, `sound`/`sounds`, `stream`
schema. Invalid banks do not partially register earlier entries.

`AudioManager::PlayEvent` and `PlayEventDirect` return resource/decoder errors
rather than start silent voices on load failure. Standalone users can call
`AudioEvent::TryPlay` or `TryPlayFromEvent` for the same errors; legacy handle
methods remain available and log failures before returning zero.

For music, use `TryPlaySegment` and `TryPlayStinger` to inspect `Status`.
Existing void methods remain available and log errors. A failed new segment
leaves existing music/crossfades intact. `MusicManager::GetLastError()` exposes
failed queued loads; a successful subsequent load clears it. Failed deferred
voice loads are logged once and the logical voice is stopped.

## Ember integration

The library fix does not change an engine's separate filesystem-only checks.
When updating Ember's Orpheus dependency, configure its provider and replace:

1. `CheckSound` disk validation with the same resource path or memory decode.
2. The redundant bank disk read with `LoadEventsFromJson` or provider loading.
3. `EnsureLocal` requirements with provider availability/prefetch checks.

Until those engine changes and a rebuilt APK are verified on a phone, do not
claim the existing Android application has working audio. The library tests
mix actual samples from virtual resources on the null backend; the optional
native manager test runs at zero master volume and is not an audibility test.
