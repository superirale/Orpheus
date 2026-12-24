/**
 * @file BusFilters_Internal.h
 * @brief SoLoud filters and sources that connect buses, dynamics and reverbs.
 *
 * Signal flow (every bus is a real SoLoud bus nested inside Master):
 *
 *   sounds -> bus -> [compressor] -> [fader] -> Master
 *   positional sounds -> the bus's reverb input -> [tap] -> bus
 *   tap -> ReverbSend -> reverb buses, and convolution reverbs on Master
 *
 * All process methods run on the audio thread while SoLoud's mutex is held.
 */
#pragma once

#include "../include/Compressor.h"
#include "../include/ConvolutionReverb.h"
#include "Speakers_Internal.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <soloud.h>
#include <vector>

namespace Orpheus::Detail {

/// Filter slots used on every bus. Slot 0 is the tap or the reverb return.
enum BusFilterSlot : unsigned int { kSendSlot, kCompressorSlot, kFaderSlot };

/**
 * Stereo sum of everything sent to the reverbs. Every bus is mixed once per
 * Master block, so writers add at the current block and Master advances it.
 */
class ReverbSend {
public:
  std::vector<ConvolutionReverb *> convolutions; // guarded by SoLoud's mutex

  void Add(const float *left, const float *right, unsigned int samples,
           float from, float to) {
    const float step = (to - from) / static_cast<float>(samples);
    for (unsigned int i = 0; i < samples; ++i) {
      from += step;
      const std::size_t at = Index(m_Position + i);
      m_Data[0][at] += left[i] * from;
      m_Data[1][at] += right[i] * from;
    }
  }

  /// The block before the current one: complete whatever the mixing order.
  void ReadPrevious(float *left, float *right, unsigned int samples) const {
    for (unsigned int i = 0; i < samples; ++i) {
      const std::size_t at = Index(m_Position - samples + i);
      left[i] = m_Data[0][at];
      right[i] = m_Data[1][at];
    }
  }

  /// Add the convolution reverbs to Master, then move to the next block.
  void ReturnAndAdvance(float *buffer, unsigned int samples,
                        unsigned int channels) {
    m_Block[0].resize(samples);
    m_Block[1].resize(samples);
    for (unsigned int i = 0; i < samples; ++i) {
      const std::size_t at = Index(m_Position + i);
      m_Block[0][i] = m_Data[0][at];
      m_Block[1][i] = m_Data[1][at];
    }
    if (channels <= 2) {
      float *right = channels > 1 ? buffer + samples : buffer;
      for (ConvolutionReverb *reverb : convolutions)
        reverb->AddWet(m_Block[0].data(), m_Block[1].data(), buffer, right,
                       samples);
    } else if (!convolutions.empty()) {
      m_Wet[0].assign(samples, 0.0f);
      m_Wet[1].assign(samples, 0.0f);
      for (ConvolutionReverb *reverb : convolutions)
        reverb->AddWet(m_Block[0].data(), m_Block[1].data(), m_Wet[0].data(),
                       m_Wet[1].data(), samples);
      const auto speakers = ReverbSpeakers(channels);
      for (unsigned int c = 0; c < channels; ++c)
        for (unsigned int i = 0; i < samples; ++i)
          buffer[c * samples + i] += m_Wet[c % 2][i] * speakers.gains[c];
    }

    m_Position += samples;
    // Clear what ReadPrevious() can no longer reach, ready for reuse.
    for (unsigned int i = 0; i < samples; ++i) {
      const std::size_t at = Index(m_Position - kHistory - samples + i);
      m_Data[0][at] = m_Data[1][at] = 0;
    }
  }

private:
  static constexpr std::size_t kCapacity = 8192; // power of two
  static constexpr std::size_t kHistory = 2048;
  static std::size_t Index(std::uint64_t position) {
    return static_cast<std::size_t>(position & (kCapacity - 1));
  }

  std::array<std::vector<float>, 2> m_Data{std::vector<float>(kCapacity),
                                           std::vector<float>(kCapacity)};
  std::array<std::vector<float>, 2> m_Block, m_Wet;
  std::uint64_t m_Position = kCapacity;
};

/// Instance with one smoothed parameter: a gain.
class GainInstance : public SoLoud::FilterInstance {
public:
  GainInstance() { initParams(1); }

protected:
  /// Returns {gain at the start, gain at the end} of this block.
  std::array<float, 2> NextGain(double time) {
    updateParams(time);
    const float from = m_Gain < 0 ? mParam[0] : m_Gain;
    m_Gain = mParam[0];
    return {from, m_Gain};
  }

private:
  float m_Gain = -1;
};

/// Bus fader. A filter rather than a SoLoud volume because SoLoud skips the
/// filters of silent buses, which would stall reverb tails and sends.
class FaderFilter : public SoLoud::Filter {
  struct Instance : GainInstance {
    void filter(float *buffer, unsigned int samples, unsigned int channels,
                float, double time) override {
      const auto [from, to] = NextGain(time);
      const float step = (to - from) / static_cast<float>(samples);
      for (unsigned int c = 0; c < channels; ++c) {
        float gain = from;
        for (unsigned int i = 0; i < samples; ++i)
          buffer[c * samples + i] *= (gain += step);
      }
    }
  };

public:
  SoLoud::FilterInstance *createInstance() override { return new Instance; }
};

/// Copies a bus's signal to the ReverbSend, mixed down to stereo and without
/// the LFE, and leaves it unchanged.
class TapFilter : public SoLoud::Filter {
  struct Instance : GainInstance {
    explicit Instance(ReverbSend *send) : send(send) {}
    void filter(float *buffer, unsigned int samples, unsigned int channels,
                float, double time) override {
      const auto [from, to] = NextGain(time);
      if (!send)
        return;
      if (channels <= 2) {
        send->Add(buffer, channels > 1 ? buffer + samples : buffer, samples,
                  from, to);
        return;
      }
      for (unsigned int side = 0; side < 2; ++side) {
        auto &mix = stereo[side];
        mix.assign(buffer + side * samples, buffer + (side + 1) * samples);
        const bool center = channels >= 6;
        for (unsigned int i = 0; center && i < samples; ++i)
          mix[i] += kHalfPower * buffer[2 * samples + i];
        for (unsigned int c = (center ? 4 : 2) + side; c < channels; c += 2)
          for (unsigned int i = 0; i < samples; ++i)
            mix[i] += buffer[c * samples + i];
      }
      send->Add(stereo[0].data(), stereo[1].data(), samples, from, to);
    }
    ReverbSend *send;
    std::array<std::vector<float>, 2> stereo;
  };

public:
  ReverbSend *send = nullptr;
  SoLoud::FilterInstance *createInstance() override {
    return new Instance(send);
  }
};

/// Sits on Master, after every bus has been mixed into it.
class ReturnFilter : public SoLoud::Filter {
  struct Instance : SoLoud::FilterInstance {
    explicit Instance(ReverbSend *send) : send(send) { initParams(1); }
    void filter(float *buffer, unsigned int samples, unsigned int channels,
                float, double) override {
      if (send)
        send->ReturnAndAdvance(buffer, samples, channels);
    }
    ReverbSend *send;
  };

public:
  ReverbSend *send = nullptr;
  SoLoud::FilterInstance *createInstance() override {
    return new Instance(send);
  }
};

class CompressorFilter : public SoLoud::Filter {
  struct Instance : SoLoud::FilterInstance {
    explicit Instance(Compressor *compressor) : compressor(compressor) {
      initParams(1);
    }
    void filter(float *buffer, unsigned int samples, unsigned int channels,
                float sampleRate, double) override {
      compressor->SetSampleRate(sampleRate);
      compressor->ProcessPlanar(buffer, samples, channels);
    }
    Compressor *compressor;
  };

public:
  explicit CompressorFilter(Compressor *compressor)
      : m_Compressor(compressor) {}
  SoLoud::FilterInstance *createInstance() override {
    return new Instance(m_Compressor);
  }

private:
  Compressor *m_Compressor;
};

/// Endless stereo source that plays the ReverbSend into a reverb bus.
class SendReceiver : public SoLoud::AudioSource {
  struct Instance : SoLoud::AudioSourceInstance {
    explicit Instance(ReverbSend *send) : send(send) {}
    unsigned int getAudio(float *buffer, unsigned int samples,
                          unsigned int stride) override {
      if (send)
        send->ReadPrevious(buffer, buffer + stride, samples);
      else
        std::fill(buffer, buffer + 2 * static_cast<std::size_t>(stride), 0.0f);
      return samples;
    }
    bool hasEnded() override { return false; }
    ReverbSend *send;
  };

public:
  ReverbSend *send = nullptr;
  SendReceiver() { mChannels = 2; }
  ~SendReceiver() override { stop(); }
  SoLoud::AudioSourceInstance *createInstance() override {
    return new Instance(send);
  }
};

} // namespace Orpheus::Detail
