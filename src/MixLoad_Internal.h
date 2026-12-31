/**
 * @file MixLoad_Internal.h
 * @brief Measures how long the audio thread takes to mix.
 */
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif
#include <soloud.h>
#include <soloud_bus.h>

namespace Orpheus::Detail {

/// Time spent mixing as a share of the time the mixed audio lasts.
/// Begin() and End() run on the audio thread.
class MixLoad {
public:
  void Begin() {
    if (m_Running)
      return;
    m_Running = true;
    m_Start = NowSeconds();
  }
  void End(unsigned int samples, float sampleRate) {
    if (!m_Running)
      return;
    m_Running = false;
    m_Spent += std::max(0.0, NowSeconds() - m_Start);
    m_Mixed += samples / static_cast<double>(sampleRate);
    if (m_Mixed < 0.25)
      return;
    m_Percent = static_cast<float>(100.0 * m_Spent / m_Mixed);
    m_Spent = m_Mixed = 0;
  }
  /// Average over the last complete quarter second of audio.
  float GetPercent() const { return m_Percent; }

private:
  static double NowSeconds() {
#ifdef __EMSCRIPTEN__
    // The web audio thread is an AudioWorklet, which has no performance.now():
    // there CLOCK_MONOTONIC fails and steady_clock::now() terminates the
    // program. emscripten_get_now() falls back to Date.now(), whose 1 ms steps
    // still average out over the quarter second each percentage covers; the
    // max() above absorbs it going backwards.
    return emscripten_get_now() / 1000.0;
#else
    return std::chrono::duration<double>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
#endif
  }
  double m_Start = 0;
  bool m_Running = false;
  double m_Spent = 0, m_Mixed = 0;
  std::atomic<float> m_Percent{0.0f};
};

/// The bus that all others play into, so mixing starts when it is asked for
/// audio.
class MeteredBus : public SoLoud::Bus {
  struct Instance : SoLoud::BusInstance {
    Instance(SoLoud::Bus *parent, MixLoad *load)
        : BusInstance(parent), load(load) {}
    unsigned int getAudio(float *buffer, unsigned int samples,
                          unsigned int stride) override {
      load->Begin();
      return BusInstance::getAudio(buffer, samples, stride);
    }
    MixLoad *load;
  };

public:
  explicit MeteredBus(MixLoad *load) : m_Load(load) {}
  // Same as SoLoud::Bus, but with our instance.
  SoLoud::BusInstance *createInstance() override {
    if (mChannelHandle) {
      stop();
      mChannelHandle = 0;
      mInstance = nullptr;
    }
    mInstance = new Instance(this, m_Load);
    return mInstance;
  }

private:
  MixLoad *m_Load;
};

/// Global filter that starts or finishes the measurement of a block. The start
/// covers blocks for which Master still had samples left.
class MixLoadFilter : public SoLoud::Filter {
  struct Instance : SoLoud::FilterInstance {
    Instance(MixLoad *load, bool end) : load(load), end(end) { initParams(1); }
    void filter(float *, unsigned int samples, unsigned int, float sampleRate,
                double) override {
      end ? load->End(samples, sampleRate) : load->Begin();
    }
    MixLoad *load;
    bool end;
  };

public:
  MixLoadFilter(MixLoad *load, bool end) : m_Load(load), m_End(end) {}
  SoLoud::FilterInstance *createInstance() override {
    return new Instance(m_Load, m_End);
  }

private:
  MixLoad *m_Load;
  bool m_End;
};

} // namespace Orpheus::Detail
