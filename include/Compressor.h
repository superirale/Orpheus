/**
 * @file Compressor.h
 * @brief Dynamic range compression for audio buses.
 *
 * Provides compressor and limiter functionality for controlling audio
 * dynamics.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace Orpheus {

/**
 * @brief Settings for a compressor/limiter.
 */
struct CompressorSettings {
  float threshold = -10.0f; ///< Compression threshold in dB
  float ratio = 4.0f;       ///< Compression ratio (e.g., 4:1)
  float attackMs = 10.0f;   ///< Attack time in milliseconds
  float releaseMs = 100.0f; ///< Release time in milliseconds
  float makeupGain = 0.0f;  ///< Makeup gain in dB
  bool limiterMode = false; ///< true = hard limiter (infinite ratio)
};

/**
 * @brief Compressor/Limiter for dynamic range control.
 *
 * Reduces the dynamic range of audio by attenuating signals that
 * exceed a threshold. Can be configured as a soft compressor or
 * hard limiter.
 *
 * @par Example Usage:
 * @code
 * CompressorSettings settings;
 * settings.threshold = -12.0f;
 * settings.ratio = 4.0f;
 * settings.attackMs = 5.0f;
 * settings.releaseMs = 50.0f;
 *
 * Compressor comp(44100);
 * comp.SetSettings(settings);
 * comp.Process(samples, numSamples);
 * @endcode
 */
class Compressor {
public:
  /**
   * @brief Create a compressor with given sample rate.
   * @param sampleRate Audio sample rate (e.g., 44100).
   */
  explicit Compressor(float sampleRate = 44100.0f) : m_SampleRate(sampleRate) {
    UpdateCoefficients();
  }

  /**
   * @brief Set compressor settings.
   * @param settings Compressor configuration.
   */
  void SetSettings(const CompressorSettings &settings) {
    m_Settings = settings;
    UpdateCoefficients();
  }

  /**
   * @brief Get current settings.
   */
  [[nodiscard]] const CompressorSettings &GetSettings() const {
    return m_Settings;
  }

  /**
   * @brief Enable/disable the compressor.
   */
  void SetEnabled(bool enabled) { m_Enabled = enabled; }

  /**
   * @brief Check if compressor is enabled.
   */
  [[nodiscard]] bool IsEnabled() const { return m_Enabled; }

  /**
   * @brief Change the sample rate used for the attack and release times.
   */
  void SetSampleRate(float sampleRate) {
    if (sampleRate != m_SampleRate) {
      m_SampleRate = sampleRate;
      UpdateCoefficients();
    }
  }

  /**
   * @brief Process one channel of audio in-place.
   * @param samples Pointer to audio sample buffer.
   * @param numSamples Number of samples to process.
   */
  void Process(float *samples, size_t numSamples) {
    ProcessPlanar(samples, numSamples, 1);
  }

  /**
   * @brief Process several channels in-place with the same gain.
   *
   * The loudest channel drives the gain, so the stereo image does not shift.
   * @param buffer Channels stored one after another, numSamples each.
   * @param numSamples Number of samples per channel.
   * @param numChannels Number of channels.
   */
  void ProcessPlanar(float *buffer, size_t numSamples, size_t numChannels) {
    if (!m_Enabled || buffer == nullptr || numSamples == 0) {
      return;
    }

    const float ceiling = DbToLinear(m_Settings.threshold);
    const float makeup = DbToLinear(m_Settings.makeupGain);
    for (size_t i = 0; i < numSamples; ++i) {
      float level = 0.0f;
      for (size_t c = 0; c < numChannels; ++c) {
        level = (std::max)(level, std::abs(buffer[c * numSamples + i]));
      }

      // Calculate gain reduction
      float gainReductionDb = 0.0f;
      const float excess = LinearToDb(level) - m_Settings.threshold;
      if (excess > 0.0f) {
        gainReductionDb =
            m_Settings.limiterMode
                ? -excess
                : excess / (std::max)(1.0f, m_Settings.ratio) - excess;
      }

      // Attack while more reduction is needed, release otherwise
      const float coeff =
          gainReductionDb < m_Envelope ? m_AttackCoeff : m_ReleaseCoeff;
      m_Envelope = coeff * (m_Envelope - gainReductionDb) + gainReductionDb;

      const float gain = DbToLinear(m_Envelope);
      for (size_t c = 0; c < numChannels; ++c) {
        float &sample = buffer[c * numSamples + i];
        sample *= gain;
        if (m_Settings.limiterMode) {
          // Catch the peaks that get through during the attack
          sample = std::clamp(sample, -ceiling, ceiling);
        }
        sample *= makeup;
      }
    }
  }

  /**
   * @brief Get the current gain reduction in dB.
   */
  [[nodiscard]] float GetGainReduction() const { return -m_Envelope; }

  /**
   * @brief Reset the compressor state.
   */
  void Reset() { m_Envelope = 0.0f; }

private:
  void UpdateCoefficients() {
    // Convert ms to samples, then to coefficient
    float attackSamples = (m_Settings.attackMs / 1000.0f) * m_SampleRate;
    float releaseSamples = (m_Settings.releaseMs / 1000.0f) * m_SampleRate;

    m_AttackCoeff = std::exp(-1.0f / (std::max)(1.0f, attackSamples));
    m_ReleaseCoeff = std::exp(-1.0f / (std::max)(1.0f, releaseSamples));
  }

  static float LinearToDb(float linear) {
    const float minDb = -96.0f;
    if (linear <= 0.0f) {
      return minDb;
    }
    return (std::max)(minDb, 20.0f * std::log10(linear));
  }

  static float DbToLinear(float db) { return std::pow(10.0f, db / 20.0f); }

  CompressorSettings m_Settings;
  float m_SampleRate;
  float m_AttackCoeff = 0.0f;
  float m_ReleaseCoeff = 0.0f;
  float m_Envelope = 0.0f;
  bool m_Enabled = false;
};

} // namespace Orpheus
