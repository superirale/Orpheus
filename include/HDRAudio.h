/**
 * @file HDRAudio.h
 * @brief HDR Audio with loudness normalization.
 *
 * Provides LUFS measurement (ITU-R BS.1770) and automatic gain adjustment
 * for consistent audio loudness.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace Orpheus {

/**
 * @brief K-weighting filter for LUFS measurement.
 *
 * Implements the two-stage filter from ITU-R BS.1770 for any sample rate:
 * Stage 1: High-shelf boost at ~1700Hz
 * Stage 2: High-pass filter at ~38Hz
 */
class KWeightingFilter {
public:
  explicit KWeightingFilter(float sampleRate = 44100.0f) {
    constexpr double kPi = 3.14159265358979323846;
    {
      const double k = std::tan(kPi * 1681.974450955533 / sampleRate);
      const double q = 0.7071752369554196;
      const double vh = std::pow(10.0, 3.999843853973347 / 20.0);
      const double vb = std::pow(vh, 0.4996667741545416);
      const double a0 = 1.0 + k / q + k * k;
      m_Shelf.b0 = (vh + vb * k / q + k * k) / a0;
      m_Shelf.b1 = 2.0 * (k * k - vh) / a0;
      m_Shelf.b2 = (vh - vb * k / q + k * k) / a0;
      m_Shelf.a1 = 2.0 * (k * k - 1.0) / a0;
      m_Shelf.a2 = (1.0 - k / q + k * k) / a0;
    }
    {
      const double k = std::tan(kPi * 38.13547087602444 / sampleRate);
      const double q = 0.5003270373238773;
      const double a0 = 1.0 + k / q + k * k;
      m_HighPass.b0 = 1.0;
      m_HighPass.b1 = -2.0;
      m_HighPass.b2 = 1.0;
      m_HighPass.a1 = 2.0 * (k * k - 1.0) / a0;
      m_HighPass.a2 = (1.0 - k / q + k * k) / a0;
    }
  }

  float Process(float sample) {
    return static_cast<float>(m_HighPass.Process(m_Shelf.Process(sample)));
  }

  void Reset() {
    m_Shelf.x1 = m_Shelf.x2 = m_Shelf.y1 = m_Shelf.y2 = 0.0;
    m_HighPass.x1 = m_HighPass.x2 = m_HighPass.y1 = m_HighPass.y2 = 0.0;
  }

private:
  struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    double Process(double x) {
      const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
      x2 = x1;
      x1 = x;
      y2 = y1;
      y1 = y;
      return y;
    }
  };
  Biquad m_Shelf, m_HighPass;
};

/**
 * @brief LUFS loudness analyzer (ITU-R BS.1770).
 *
 * Measures K-weighted loudness summed over all channels. The integrated value
 * is not gated.
 */
class LoudnessAnalyzer {
public:
  explicit LoudnessAnalyzer(float sampleRate = 44100.0f)
      : m_SampleRate(sampleRate),
        m_MomentaryWindow(static_cast<size_t>(sampleRate * 0.4f)), // 400ms
        m_History(static_cast<size_t>(sampleRate * 3.0f)) {}       // 3s

  /**
   * @brief Process one channel of samples.
   */
  void Process(const float *samples, size_t numSamples) {
    ProcessPlanar(samples, numSamples, 1);
  }

  /**
   * @brief Process several channels, stored one after another.
   */
  void ProcessPlanar(const float *buffer, size_t numSamples,
                     size_t numChannels) {
    while (m_Filters.size() < numChannels) {
      m_Filters.emplace_back(m_SampleRate);
    }
    for (size_t i = 0; i < numSamples; ++i) {
      float power = 0.0f;
      for (size_t c = 0; c < numChannels; ++c) {
        const float sample = buffer[c * numSamples + i];
        const float filtered = m_Filters[c].Process(sample);
        power += ChannelWeight(c, numChannels) * filtered * filtered;
        m_TruePeak = (std::max)(m_TruePeak, std::abs(sample));
      }

      const size_t size = m_History.size();
      if (m_Count >= size) {
        m_ShortTermSum -= m_History[m_Next];
      }
      if (m_Count >= m_MomentaryWindow) {
        m_MomentarySum -= m_History[(m_Next + size - m_MomentaryWindow) % size];
      }
      m_History[m_Next] = power;
      m_Next = (m_Next + 1) % size;
      ++m_Count;
      m_MomentarySum += power;
      m_ShortTermSum += power;
      m_IntegratedSum += power;
    }
  }

  /**
   * @brief Get momentary loudness (400ms window).
   */
  [[nodiscard]] float GetMomentaryLUFS() const {
    return ToLUFS(m_MomentarySum, (std::min)(m_Count, m_MomentaryWindow));
  }

  /**
   * @brief Get short-term loudness (3 second window).
   */
  [[nodiscard]] float GetShortTermLUFS() const {
    return ToLUFS(m_ShortTermSum, (std::min)(m_Count, m_History.size()));
  }

  /**
   * @brief Get integrated loudness (full measurement).
   */
  [[nodiscard]] float GetIntegratedLUFS() const {
    return ToLUFS(m_IntegratedSum, m_Count);
  }

  /**
   * @brief Get the highest sample level so far in dB.
   */
  [[nodiscard]] float GetTruePeakDB() const {
    if (m_TruePeak <= 0.0f)
      return -70.0f;
    return 20.0f * std::log10(m_TruePeak);
  }

  /**
   * @brief Reset all measurements.
   */
  void Reset() { *this = LoudnessAnalyzer(m_SampleRate); }

private:
  // 5.1/7.1 order: FL, FR, C, LFE, surrounds
  static float ChannelWeight(size_t channel, size_t numChannels) {
    if (numChannels < 6 || channel < 3)
      return 1.0f;
    return channel == 3 ? 0.0f : 1.41f;
  }

  static float ToLUFS(double sum, size_t count) {
    if (count == 0 || sum <= 0.0)
      return -70.0f;
    return (std::max)(-70.0f, static_cast<float>(
                                  -0.691 + 10.0 * std::log10(sum / count)));
  }

  float m_SampleRate;
  size_t m_MomentaryWindow;
  std::vector<float> m_History; ///< Power of the last 3 seconds
  std::vector<KWeightingFilter> m_Filters;
  size_t m_Next = 0;
  size_t m_Count = 0;
  double m_MomentarySum = 0.0;
  double m_ShortTermSum = 0.0;
  double m_IntegratedSum = 0.0;
  float m_TruePeak = 0.0f;
};

/**
 * @brief HDR Audio mixer for automatic loudness normalization.
 */
class HDRMixer {
public:
  explicit HDRMixer(float sampleRate = 44100.0f)
      : m_Analyzer(sampleRate), m_SampleRate(sampleRate) {}

  /**
   * @brief Set target loudness in LUFS.
   * Common targets: -14 (streaming), -23 (broadcast EBU R128)
   */
  void SetTargetLoudness(float lufs) {
    m_TargetLUFS = std::clamp(lufs, -70.0f, 0.0f);
  }

  [[nodiscard]] float GetTargetLoudness() const { return m_TargetLUFS; }

  /**
   * @brief Enable/disable HDR processing.
   */
  void SetEnabled(bool enabled) { m_Enabled = enabled; }
  [[nodiscard]] bool IsEnabled() const { return m_Enabled; }

  /**
   * @brief Set maximum gain adjustment in dB.
   */
  void SetMaxGain(float db) { m_MaxGainDB = std::abs(db); }

  /**
   * @brief Restart the measurement for another sample rate.
   */
  void SetSampleRate(float sampleRate) {
    m_SampleRate = sampleRate;
    m_Analyzer = LoudnessAnalyzer(sampleRate);
    m_CurrentGainDB = 0.0f;
  }

  /**
   * @brief Process one channel with loudness normalization.
   */
  void Process(float *samples, size_t numSamples) {
    ProcessPlanar(samples, numSamples, 1);
  }

  /**
   * @brief Process several channels with the same loudness normalization.
   * @param buffer Channels stored one after another, numSamples each.
   */
  void ProcessPlanar(float *buffer, size_t numSamples, size_t numChannels) {
    m_Analyzer.ProcessPlanar(buffer, numSamples, numChannels);

    if (!m_Enabled || numSamples == 0)
      return;

    // Hold the gain while the input is too quiet to measure
    const float currentLUFS = m_Analyzer.GetShortTermLUFS();
    const float from = DbToLinear(m_CurrentGainDB);
    if (currentLUFS >= -60.0f) {
      const float targetGain =
          std::clamp(m_TargetLUFS - currentLUFS, -m_MaxGainDB, m_MaxGainDB);
      // Smooth gain changes over 100ms, whatever the block size
      const float alpha = 1.0f - std::exp(-static_cast<float>(numSamples) /
                                          (m_SampleRate * 0.1f));
      m_CurrentGainDB += alpha * (targetGain - m_CurrentGainDB);
    }

    const float step =
        (DbToLinear(m_CurrentGainDB) - from) / static_cast<float>(numSamples);
    for (size_t c = 0; c < numChannels; ++c) {
      float gain = from;
      for (size_t i = 0; i < numSamples; ++i) {
        gain += step;
        float &sample = buffer[c * numSamples + i];
        sample = SoftClip(sample * gain);
      }
    }
  }

  /**
   * @brief Get current loudness measurements.
   */
  [[nodiscard]] float GetMomentaryLUFS() const {
    return m_Analyzer.GetMomentaryLUFS();
  }

  [[nodiscard]] float GetShortTermLUFS() const {
    return m_Analyzer.GetShortTermLUFS();
  }

  [[nodiscard]] float GetIntegratedLUFS() const {
    return m_Analyzer.GetIntegratedLUFS();
  }

  [[nodiscard]] float GetTruePeakDB() const {
    return m_Analyzer.GetTruePeakDB();
  }

  [[nodiscard]] float GetCurrentGainDB() const { return m_CurrentGainDB; }

  void Reset() {
    m_Analyzer.Reset();
    m_CurrentGainDB = 0.0f;
  }

private:
  static float DbToLinear(float db) { return std::pow(10.0f, db / 20.0f); }

  // Transparent up to the knee, then bends smoothly towards 1.0
  static float SoftClip(float sample) {
    constexpr float kKnee = 0.8f;
    const float level = std::abs(sample);
    if (level <= kKnee)
      return sample;
    return std::copysign(
        kKnee + (1.0f - kKnee) * std::tanh((level - kKnee) / (1.0f - kKnee)),
        sample);
  }

  LoudnessAnalyzer m_Analyzer;
  float m_SampleRate;
  float m_TargetLUFS = -14.0f; // Spotify/YouTube standard
  float m_MaxGainDB = 12.0f;   // Max ±12dB adjustment
  float m_CurrentGainDB = 0.0f;
  bool m_Enabled = false;
};

} // namespace Orpheus
