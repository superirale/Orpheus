# Resource-provider validation — 29 November 2026

Change built against GoldenLyre checkout `f8808de` (local source changes).
No fetched Orpheus copy in EmberEngine was patched.

| Check | Result |
| --- | --- |
| Full Catch2 suite | 75 cases, 263 assertions passed |
| AddressSanitizer + UndefinedBehaviorSanitizer | Same 75 cases passed, no sanitizer diagnostics |
| Native AudioManager integration, zero master volume | 1 case, 9 assertions passed |
| Android arm64-v8a Release cross-build | `orpheus` target built with NDK 27.0.11718014, API 28 |
| SDL3 adapter example | C++17 syntax check passed against Ember's SDL3 headers |
| Git whitespace check | Passed |

[Test output](tests.txt), [sanitizer output](sanitizers.txt),
[native manager output](native-device.txt), [Android build](android-build.txt).
Warnings about intentionally corrupt virtual WAVs are expected test cases;
the tests assert load failure, useful resource paths and no silent voices.
The Android build log contains pre-existing unused-field warnings.

The tests mix actual nonzero PCM from virtual WAVs. They cover independent
readers, shortened host reads, seeking, loops beyond clip duration,
reader lifetime after clearing the provider, crossfade replacement/failure,
stop during a crossfade, queued loads, missing/corrupt/invalid resources,
transactional bank registration, disk defaults and shutdown cleanup.

Reproduce the deterministic tests with fetched SoLoud (enables its null
backend for tests only):

```sh
cmake -S . -B build -DORPHEUS_USE_SYSTEM_SOLOUD=OFF \
  -DORPHEUS_BUILD_TESTS=ON -DORPHEUS_BUILD_EXAMPLES=OFF
cmake --build build -j4
./build/orpheus_tests
```

The optional native-device test is hidden from the default suite. It opens
the default native audio backend and sets master volume to zero before any
playback:

```sh
./build/orpheus_tests '[.resource-device]'
```

Sanitizer builds use `-fsanitize=address,undefined -fno-omit-frame-pointer`
for C/C++ compilation and `-fsanitize=address,undefined` when linking.
Local builds used existing cached JSON, SoLoud and Catch2 source directories.

This verifies the **library** fix. It does not establish audible output from
the existing Ember APK. That application still needs the updated dependency
and the three engine-side integrations described in
[the provider guide](../../RESOURCE_PROVIDERS.md#ember-integration).
