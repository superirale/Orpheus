/**
 * @file Speakers_Internal.h
 * @brief Per-speaker gains for SoLoud voices.
 */
#pragma once

#include "../include/SurroundAudio.h"

#include <algorithm>
#include <soloud.h>

namespace Orpheus::Detail {

constexpr float kHalfPower = 0.70710678f; // -3 dB

/// SoLoud's setPanAbsolute() ignores the speakers a source has no channel for,
/// so a mono sound would never reach the surrounds. Set them all instead.
inline void SetSpeakers(SoLoud::Soloud &engine, SoLoud::handle handle,
                        const SpeakerGains &speakers) {
  engine.lockAudioMutex_internal();
  const int slot = engine.getVoiceFromHandle_internal(handle);
  if (slot != -1) {
    auto *voice = engine.mVoice[slot];
    voice->mPanFader.mActive = 0;
    for (int i = 0; i < MAX_CHANNELS; ++i) {
      voice->mChannelVolume[i] = speakers.gains[i];
      // Not audible yet, so start here instead of ramping
      if (voice->mFlags & SoLoud::AudioSourceInstance::PAUSED)
        voice->mCurrentChannelVolume[i] =
            speakers.gains[i] * voice->mOverallVolume;
    }
  }
  engine.unlockAudioMutex_internal();
}

inline unsigned int SourceChannels(SoLoud::Soloud &engine,
                                   SoLoud::handle handle) {
  engine.lockAudioMutex_internal();
  const int slot = engine.getVoiceFromHandle_internal(handle);
  const unsigned int channels = slot == -1 ? 0 : engine.mVoice[slot]->mChannels;
  engine.unlockAudioMutex_internal();
  return channels;
}

/// Mono and stereo sounds play from the front speakers; sounds that have
/// surround channels of their own keep them.
inline SpeakerGains FrontSpeakers(unsigned int sourceChannels,
                                  unsigned int outputChannels, float left,
                                  float right) {
  SpeakerGains speakers;
  auto &g = speakers.gains;
  g[0] = left;
  g[1] = right;
  if (sourceChannels <= 2)
    return speakers;
  if (outputChannels >= 6 && sourceChannels >= 6)
    g[2] = g[3] = kHalfPower;
  for (unsigned int i = outputChannels >= 6 ? 4 : 2; i < outputChannels; i += 2) {
    g[i] = left;
    g[i + 1] = right;
  }
  return speakers;
}

/// Spreads a stereo reverb over every left and right speaker at equal power.
inline SpeakerGains ReverbSpeakers(unsigned int channels) {
  SpeakerGains speakers;
  if (channels <= 2) {
    speakers.gains[0] = speakers.gains[1] = 1.0f;
    return speakers;
  }
  const float gain =
      1.0f / std::sqrt(channels >= 6 ? (channels - 2) / 2.0f : channels / 2.0f);
  for (unsigned int i = 0; i < channels; ++i)
    if (channels < 6 || (i != 2 && i != 3))
      speakers.gains[i] = gain;
  return speakers;
}

/// Orpheus and SoLoud order 7.1 as sides, backs; miniaudio as backs, sides.
class DeviceOrderFilter : public SoLoud::Filter {
  struct Instance : SoLoud::FilterInstance {
    Instance() { initParams(1); }
    void filter(float *buffer, unsigned int samples, unsigned int channels,
                float, double) override {
      if (channels == 8)
        std::swap_ranges(buffer + 4 * samples, buffer + 6 * samples,
                         buffer + 6 * samples);
    }
  };

public:
  SoLoud::FilterInstance *createInstance() override { return new Instance; }
};

} // namespace Orpheus::Detail
