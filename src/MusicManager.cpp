#include "../include/MusicManager.h"
#include "../include/Log.h"
#include "../include/SoundBank.h"
#include "ResourceIO.h"
#include <algorithm>

#include <soloud.h>
#include <soloud_wav.h>
#include <soloud_wavstream.h>

#include <cmath>
#include <memory>
#include <vector>

namespace Orpheus {

namespace {
struct MusicSound {
  Detail::PlayingSound playing;
  float gain = 1.0f;
  float stopFrom = 0.0f; // gain when Stop() began fading this sound
  float stopElapsed = 0.0f;
  float stopDuration = 0.0f; // > 0 while fading out after Stop()
};
} // namespace

// PIMPL implementation struct
struct MusicManagerImpl {
  SoLoud::Soloud *engine = nullptr;
  SoundBank *bank = nullptr;

  // Timing
  float bpm = 120.0f;
  int beatsPerBar = 4;
  float beatPosition = 0.0f;
  int lastBeat = -1;

  // Current playback
  AudioHandle currentHandle = 0;
  std::string currentSegment;

  // Crossfade
  AudioHandle fadingOutHandle = 0;
  float fadeProgress = 0.0f;
  float fadeDuration = 0.0f;
  float currentVolume = 1.0f;

  // Queue
  std::queue<QueuedSegment> queue;

  // Callbacks
  std::function<void(int)> beatCallback;

  // Store active sounds
  std::vector<MusicSound> activeSounds;
  ResourceProvider provider;
  std::optional<Error> lastError;

  MusicManagerImpl(SoLoud::Soloud *eng, SoundBank &bk)
      : engine(eng), bank(&bk) {}

  std::function<void(AudioHandle, const std::string &)> router;
  std::function<void(AudioHandle, float)> gainSetter;

  void SetGain(MusicSound &sound, float gain) {
    sound.gain = gain;
    if (gainSetter)
      gainSetter(sound.playing.handle, gain);
    else
      engine->setVolume(sound.playing.handle, gain);
  }
  void SetGain(AudioHandle handle, float gain) {
    for (auto &sound : activeSounds)
      if (sound.playing.handle == handle)
        SetGain(sound, gain);
  }
  // Takes ownership of a paused sound, routes it and makes it audible.
  void Start(AudioHandle handle, Detail::LoadedSound loaded,
             const std::string &bus, float gain) {
    if (router)
      router(handle, bus.empty() || bus == "Master" ? "Music" : bus);
    activeSounds.push_back({{handle, std::move(loaded)}});
    SetGain(activeSounds.back(), gain);
    engine->setPause(handle, false);
  }
};

MusicManager::MusicManager(NativeEngineHandle engine, SoundBank &bank)
    : m_Impl(std::make_unique<MusicManagerImpl>(
          static_cast<SoLoud::Soloud *>(engine.ptr), bank)) {}

MusicManager::~MusicManager() { Stop(0.0f); }

MusicManager::MusicManager(MusicManager &&) noexcept = default;
MusicManager &MusicManager::operator=(MusicManager &&) noexcept = default;

void MusicManager::SetBPM(float bpm) { m_Impl->bpm = std::max(1.0f, bpm); }

float MusicManager::GetBPM() const { return m_Impl->bpm; }

void MusicManager::SetBeatsPerBar(int beats) { m_Impl->beatsPerBar = beats; }

void MusicManager::SetResourceProvider(ResourceProvider provider) {
  m_Impl->provider = std::move(provider);
}
void MusicManager::SetMixer(
    std::function<void(AudioHandle, const std::string &)> router,
    std::function<void(AudioHandle, float)> setGain) {
  m_Impl->router = std::move(router);
  m_Impl->gainSetter = std::move(setGain);
}
std::optional<Error> MusicManager::GetLastError() const {
  return m_Impl->lastError;
}

std::size_t MusicManager::GetMemoryUsage() const {
  std::size_t bytes = 0;
  for (const auto &sound : m_Impl->activeSounds)
    bytes += sound.playing.sound.bytes;
  return bytes;
}

Status MusicManager::TryPlaySegment(const std::string &segment,
                                    float fadeTime) {
  const auto fail = [&](const Error &error) -> Status {
    m_Impl->lastError = error;
    return error;
  };
  if (!m_Impl->engine)
    return fail(
        Error(ErrorCode::NotInitialized, "Audio engine is not initialized"));
  auto event = m_Impl->bank->FindEvent(segment);
  if (!event)
    return fail(event.GetError());
  auto loaded = Detail::LoadSound(event.Value().path, true, m_Impl->provider);
  if (!loaded)
    return fail(loaded.GetError());
  auto sound = std::move(loaded.Value());
  sound.source->setLooping(true);
  // Load and start the new track before altering the audible track. A failed
  // resource/decoder must not interrupt the current music or its crossfade.
  const auto next = m_Impl->engine->play(*sound.source, -1.0f, 0.0f, true);
  if (!next)
    return fail(Error(ErrorCode::PlaybackFailed,
                      "Cannot play music '" + event.Value().path + "'"));
  if (m_Impl->fadingOutHandle)
    m_Impl->engine->stop(m_Impl->fadingOutHandle);
  m_Impl->fadingOutHandle = 0;
  m_Impl->fadeDuration = 0;
  float startGain = 1;
  if (m_Impl->currentHandle && fadeTime > 0) {
    m_Impl->fadingOutHandle = m_Impl->currentHandle;
    m_Impl->fadeDuration = fadeTime;
    m_Impl->fadeProgress = 0;
    startGain = 0;
  } else if (m_Impl->currentHandle) {
    m_Impl->engine->stop(m_Impl->currentHandle);
  }
  m_Impl->currentHandle = next;
  m_Impl->currentVolume = 1;
  m_Impl->currentSegment = segment;
  m_Impl->Start(next, std::move(sound), event.Value().bus, startGain);
  m_Impl->lastError.reset();
  return Ok();
}

void MusicManager::PlaySegment(const std::string &segment, float fadeTime) {
  auto status = TryPlaySegment(segment, fadeTime);
  if (!status)
    ORPHEUS_WARN(status.GetError().What());
}

void MusicManager::QueueSegment(const std::string &segment, TransitionSync sync,
                                float fadeTime) {
  QueuedSegment qs;
  qs.name = segment;
  qs.sync = sync;
  qs.fadeTime = fadeTime;
  m_Impl->queue.push(qs);
}

Status MusicManager::TryPlayStinger(const std::string &stinger, float volume) {
  const auto fail = [&](const Error &error) -> Status {
    m_Impl->lastError = error;
    return error;
  };
  if (!m_Impl->engine)
    return fail(
        Error(ErrorCode::NotInitialized, "Audio engine is not initialized"));
  auto event = m_Impl->bank->FindEvent(stinger);
  if (!event)
    return fail(event.GetError());
  auto loaded = Detail::LoadSound(event.Value().path, false, m_Impl->provider);
  if (!loaded)
    return fail(loaded.GetError());
  auto sound = std::move(loaded.Value());
  const auto handle = m_Impl->engine->play(*sound.source, -1.0f, 0.0f, true);
  if (!handle)
    return fail(Error(ErrorCode::PlaybackFailed,
                      "Cannot play stinger '" + event.Value().path + "'"));
  m_Impl->Start(handle, std::move(sound), event.Value().bus, volume);
  m_Impl->lastError.reset();
  return Ok();
}
void MusicManager::PlayStinger(const std::string &stinger, float volume) {
  auto status = TryPlayStinger(stinger, volume);
  if (!status)
    ORPHEUS_WARN(status.GetError().What());
}

void MusicManager::Stop(float fadeTime) {
  if (!m_Impl)
    return;
  // Cancel both sides of a crossfade, including any track already scheduled
  // to stop. Update must not restore its volume after this explicit stop.
  for (auto &sound : m_Impl->activeSounds) {
    if (fadeTime > 0) {
      sound.stopFrom = sound.gain;
      sound.stopElapsed = 0;
      sound.stopDuration = fadeTime;
      m_Impl->engine->scheduleStop(sound.playing.handle, fadeTime);
    } else {
      m_Impl->engine->stop(sound.playing.handle);
    }
  }
  if (fadeTime <= 0)
    m_Impl->activeSounds.clear();
  m_Impl->currentHandle = 0;
  m_Impl->fadingOutHandle = 0;
  m_Impl->fadeDuration = 0;
  m_Impl->fadeProgress = 0;
  m_Impl->currentSegment.clear();
  m_Impl->queue = {};
}

void MusicManager::Update(float dt) {
  auto &sounds = m_Impl->activeSounds;
  sounds.erase(std::remove_if(sounds.begin(), sounds.end(),
                              [&](const auto &sound) {
                                return !m_Impl->engine->isValidVoiceHandle(
                                    sound.playing.handle);
                              }),
               sounds.end());
  for (auto &sound : sounds) {
    if (sound.stopDuration > 0) {
      sound.stopElapsed += dt;
      const float t = std::min(sound.stopElapsed / sound.stopDuration, 1.0f);
      m_Impl->SetGain(sound, sound.stopFrom * (1.0f - t));
    }
  }
  const int previousBeat = m_Impl->lastBeat;
  // Update beat position
  float beatsPerSecond = m_Impl->bpm / 60.0f;
  m_Impl->beatPosition += dt * beatsPerSecond;

  // Check for beat callback
  int currentBeat = static_cast<int>(m_Impl->beatPosition);
  if (currentBeat != m_Impl->lastBeat && m_Impl->beatCallback) {
    m_Impl->beatCallback(currentBeat);
  }
  m_Impl->lastBeat = currentBeat;

  // Process crossfade
  if (m_Impl->fadingOutHandle != 0 && m_Impl->fadeDuration > 0.0f) {
    m_Impl->fadeProgress += dt;
    float t = std::min(m_Impl->fadeProgress / m_Impl->fadeDuration, 1.0f);

    // Fade out old
    m_Impl->SetGain(m_Impl->fadingOutHandle,
                    (1.0f - t) * m_Impl->currentVolume);
    // Fade in new
    if (m_Impl->currentHandle != 0) {
      m_Impl->SetGain(m_Impl->currentHandle,
                      t * m_Impl->currentVolume);
    }

    // Complete crossfade
    if (t >= 1.0f) {
      m_Impl->engine->stop(m_Impl->fadingOutHandle);
      m_Impl->fadingOutHandle = 0;
      m_Impl->fadeProgress = 0.0f;
      m_Impl->fadeDuration = 0.0f;
    }
  }

  // Process queue
  if (!m_Impl->queue.empty()) {
    const auto &next = m_Impl->queue.front();
    bool shouldTransition = false;

    switch (next.sync) {
    case TransitionSync::Immediate:
      shouldTransition = true;
      break;

    case TransitionSync::NextBeat: {
      int curBeat = static_cast<int>(m_Impl->beatPosition);
      if (curBeat != previousBeat) {
        shouldTransition = true;
      }
      break;
    }

    case TransitionSync::NextBar: {
      int currentBar =
          static_cast<int>(m_Impl->beatPosition) / m_Impl->beatsPerBar;
      int lastBar = previousBeat / m_Impl->beatsPerBar;
      if (currentBar != lastBar) {
        shouldTransition = true;
      }
      break;
    }
    }

    if (shouldTransition) {
      PlaySegment(next.name, next.fadeTime);
      m_Impl->queue.pop();
    }
  }
}

float MusicManager::GetBeatPosition() const { return m_Impl->beatPosition; }

int MusicManager::GetBarPosition() const {
  return static_cast<int>(m_Impl->beatPosition) / m_Impl->beatsPerBar;
}

bool MusicManager::IsPlaying() const {
  return m_Impl->currentHandle != 0 &&
         m_Impl->engine->isValidVoiceHandle(m_Impl->currentHandle);
}

void MusicManager::SetBeatCallback(std::function<void(int beat)> callback) {
  m_Impl->beatCallback = std::move(callback);
}

} // namespace Orpheus
