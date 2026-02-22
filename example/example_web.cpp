/**
 * @file example_web.cpp
 * @brief Orpheus Audio Engine — WebAssembly Demo (AudioWorklet backend)
 *
 * AudioManager::Init() now handles the Emscripten AudioWorklet async init
 * chain internally. This file just calls Init(), polls orpheus_is_ready(),
 * and exposes the playback API to JavaScript.
 */

#include "../Orpheus.h"

#include <atomic>
#include <cmath>
#include <emscripten/emscripten.h>
#include <iostream>
#include <string>

using namespace Orpheus;

// ---------------------------------------------------------------------------
// Global state
// ---------------------------------------------------------------------------
static AudioManager g_audio;
static std::atomic<bool> g_initialized{false};
static std::atomic<bool> g_initFailed{false};
static ListenerID g_listener = 0;
static float g_listenerX = 0.0f;
static float g_time = 0.0f;

// ---------------------------------------------------------------------------
// Main loop — called by Emscripten at ~60 fps
// ---------------------------------------------------------------------------
static void mainLoop() {
  if (!g_initialized.load()) {
    // Poll: has the AudioWorklet backend finished initializing?
    // AudioManager::Init() (async path) sets mBackendString once done.
    // We check via engine.mBackendString being non-null/empty.
    // Simple proxy: if SoLoud voice count works without crashing, we're live.
    // Use the JS-side orpheus_is_ready() poll instead.
    return;
  }
  g_time += 1.0f / 60.0f;
  g_listenerX = 10.0f * std::sin(g_time * 0.3f);
  g_audio.SetListenerPosition(g_listener, g_listenerX, 0.0f, 0.0f);
  g_audio.Update(1.0f / 60.0f);
}

// ---------------------------------------------------------------------------
// Exported C API
// ---------------------------------------------------------------------------
extern "C" {

/**
 * Starts the async AudioWorklet init chain.
 * JS should then poll orpheus_is_ready() before calling playback functions.
 */
EMSCRIPTEN_KEEPALIVE
int orpheus_init() {
  if (g_initialized.load() || g_initFailed.load())
    return 0;

  // Music — looping playlist so the voice handle stays valid indefinitely.
  // Without loopPlaylist=true, the handle expires when the WAV ends and the
  // Music bus has nothing to apply volume changes to.
  EventDescriptor music;
  music.name = "music";
  music.bus = "Music";
  music.volumeMin = 0.7f;
  music.stream = false;
  music.priority = 255;
  music.sounds = {"assets/raw/mellotrix_doodle.wav"};
  music.playlistMode = PlaylistMode::Sequential;
  music.loopPlaylist = true;
  g_audio.RegisterEvent(music);

  EventDescriptor waterfall;
  waterfall.name = "waterfall";
  waterfall.path = "assets/raw/waterfall.wav";
  waterfall.bus = "SFX";
  waterfall.volumeMin = 0.8f;
  g_audio.RegisterEvent(waterfall);

  EventDescriptor cave;
  cave.name = "cave";
  cave.path = "assets/raw/cave.wav";
  cave.bus = "SFX";
  cave.volumeMin = 0.8f;
  g_audio.RegisterEvent(cave);

  EventDescriptor underwaterEv;
  underwaterEv.name = "underwater";
  underwaterEv.path = "assets/raw/underwater.wav";
  underwaterEv.bus = "SFX";
  underwaterEv.volumeMin = 1.0f;
  g_audio.RegisterEvent(underwaterEv);

  g_audio.CreateSnapshot("Underwater");
  g_audio.SetSnapshotBusVolume("Underwater", "Music", 0.3f);
  g_audio.SetSnapshotBusVolume("Underwater", "SFX", 0.5f);
  g_audio.CreateSnapshot("Above");
  g_audio.SetSnapshotBusVolume("Above", "Music", 1.0f);
  g_audio.SetSnapshotBusVolume("Above", "SFX", 1.0f);

  // Init kicks off the async AudioWorklet chain (on Emscripten).
  // When the backend is ready it will call postinit_internal().
  auto status = g_audio.Init();
  if (status.IsError()) {
    std::cerr << "[Orpheus] Init failed\n";
    g_initFailed.store(true);
    return -1;
  }

  g_listener = g_audio.CreateListener();
  g_audio.SetListenerPosition(g_listener, 0.0f, 0.0f, 0.0f);

  // Main loop runs at 60fps; it's a no-op until g_initialized becomes true
  emscripten_set_main_loop(mainLoop, 0, 0);
  return 0;
}

/**
 * Returns 1 once the AudioWorklet backend is live, 0 while pending, -1 on
 * error. JS calls this after orpheus_init() to know when audio controls should
 * enable.
 */
EMSCRIPTEN_KEEPALIVE
int orpheus_is_ready() {
  if (g_initFailed.load())
    return -1;
  return g_initialized.load() ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE
void orpheus_mark_ready() {
  // Called from AudioWorklet completion callback (via
  // emscripten_audio_worklet_post_function)
  g_initialized.store(true);
}

EMSCRIPTEN_KEEPALIVE
void orpheus_mark_failed() { g_initFailed.store(true); }

EMSCRIPTEN_KEEPALIVE
void orpheus_play_music() {
  if (!g_initialized.load())
    return;
  g_audio.PlayEvent("music");
}
EMSCRIPTEN_KEEPALIVE
void orpheus_play_waterfall() {
  if (!g_initialized.load())
    return;
  g_audio.PlayEvent("waterfall", {15.0f, 0.0f, 0.0f});
}
EMSCRIPTEN_KEEPALIVE
void orpheus_play_cave() {
  if (!g_initialized.load())
    return;
  g_audio.PlayEvent("cave", {-15.0f, 0.0f, 0.0f});
}
EMSCRIPTEN_KEEPALIVE
void orpheus_play_sfx() {
  if (!g_initialized.load())
    return;
  g_audio.PlayEvent("underwater");
}

EMSCRIPTEN_KEEPALIVE
void orpheus_set_music_volume(float vol) {
  if (!g_initialized.load()) {
    printf("[VOL] set_music_volume called but not initialized\n");
    return;
  }
  printf("[VOL] set_music_volume %.3f\n", (double)vol);
  auto r = g_audio.GetBus("Music");
  if (r.IsError()) {
    printf("[VOL] GetBus(Music) failed\n");
    return;
  }
  r.Value()->SetVolume(vol);
}
EMSCRIPTEN_KEEPALIVE
void orpheus_set_sfx_volume(float vol) {
  if (!g_initialized.load()) {
    printf("[VOL] set_sfx_volume called but not initialized\n");
    return;
  }
  printf("[VOL] set_sfx_volume %.3f\n", (double)vol);
  auto r = g_audio.GetBus("SFX");
  if (r.IsError()) {
    printf("[VOL] GetBus(SFX) failed\n");
    return;
  }
  r.Value()->SetVolume(vol);
}

EMSCRIPTEN_KEEPALIVE
void orpheus_apply_underwater() {
  if (!g_initialized.load())
    return;
  g_audio.ApplySnapshot("Underwater", 0.5f);
}
EMSCRIPTEN_KEEPALIVE
void orpheus_apply_above() {
  if (!g_initialized.load())
    return;
  g_audio.ApplySnapshot("Above", 0.5f);
}

EMSCRIPTEN_KEEPALIVE
void orpheus_stop_all() {
  if (!g_initialized.load())
    return;
  g_audio.Shutdown();
  g_initialized.store(false);
}

EMSCRIPTEN_KEEPALIVE
float orpheus_get_listener_x() { return g_listenerX; }

} // extern "C"

int main() {
  std::cout << "[Orpheus Web] Ready. Click 'Start Engine' in the UI.\n";
  return 0;
}
