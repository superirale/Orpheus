/**
 * @file ConvolutionReverb.h
 * @brief FFT-based convolution reverb.
 *
 * Uses uniformly partitioned FFT convolution, so long impulse responses
 * (several seconds) run in real time with one block of latency.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace Orpheus {

/**
 * @brief Convolution reverb using a recorded impulse response (IR).
 *
 * Reverbs created with AudioManager::CreateConvolutionReverb() are fed by all
 * positional sounds and mixed into Master. The class can also process buffers
 * on its own:
 *
 * @code
 * ConvolutionReverb reverb(48000.0f);
 * if (reverb.LoadImpulseResponse("cathedral.wav")) {
 *   reverb.SetWet(0.5f);
 *   reverb.SetEnabled(true);
 *   reverb.Process(samples, numSamples);
 * }
 * @endcode
 */
class ConvolutionReverb {
public:
  static constexpr size_t FFT_SIZE = 2048;
  static constexpr size_t BLOCK_SIZE = FFT_SIZE / 2;

  /**
   * @brief Create a convolution reverb.
   * @param sampleRate Sample rate of the audio to process.
   */
  explicit ConvolutionReverb(float sampleRate = 44100.0f);

  /**
   * @brief Load an impulse response from an audio file (WAV, FLAC, MP3, Ogg).
   * @param irPath Path to the impulse response.
   * @return true if loaded successfully. On failure any previous impulse
   * response is kept.
   */
  bool LoadImpulseResponse(const std::string &irPath);

  /**
   * @brief Set the impulse response from memory.
   *
   * It is resampled to the reverb's sample rate and scaled to unit energy, so
   * the wet level does not depend on how loud the recording is.
   * @param samples Channels stored one after another, frames samples each.
   * @param frames Samples per channel.
   * @param channels Channel count. The first two are used as left and right.
   * @param sampleRate Sample rate of the impulse response.
   * @return false if the impulse response is empty or silent.
   */
  bool SetImpulseResponse(const float *samples, size_t frames, size_t channels,
                          float sampleRate);

  /**
   * @brief Check if an impulse response is loaded.
   */
  [[nodiscard]] bool IsLoaded() const { return m_Loaded; }

  /**
   * @brief Get the loaded IR path.
   */
  [[nodiscard]] const std::string &GetIrPath() const { return m_IrPath; }

  /**
   * @brief Set the wet level.
   * @param wet Wet level (0.0-1.0).
   */
  void SetWet(float wet) { m_Wet = std::clamp(wet, 0.0f, 1.0f); }

  /**
   * @brief Get the current wet level.
   */
  [[nodiscard]] float GetWet() const { return m_Wet; }

  /**
   * @brief Enable/disable the reverb.
   */
  void SetEnabled(bool enabled) { m_Enabled = enabled; }

  /**
   * @brief Check if reverb is enabled.
   */
  [[nodiscard]] bool IsEnabled() const { return m_Enabled; }

  /**
   * @brief Process one channel in-place, mixing dry (1 - wet) and wet signal.
   * @param samples Pointer to audio sample buffer.
   * @param numSamples Number of samples to process.
   */
  void Process(float *samples, size_t numSamples);

  /**
   * @brief Add only the wet signal of a stereo input to a stereo output.
   *
   * Both outputs may point to the same buffer for a mono mix.
   */
  void AddWet(const float *inLeft, const float *inRight, float *outLeft,
              float *outRight, size_t numSamples);

  /**
   * @brief Reset the reverb state.
   */
  void Reset();

  /**
   * @brief Bytes used by the impulse response and its input history.
   */
  [[nodiscard]] size_t GetMemoryUsage() const;

private:
  /// Split-complex spectrum. Real signals only need the first half + 1 bins.
  struct Spectrum {
    std::vector<float> re, im;
  };
  struct Channel {
    std::vector<Spectrum> ir;      ///< One spectrum per IR partition
    std::vector<Spectrum> history; ///< Spectra of the latest input blocks
    size_t latest = 0;             ///< Position of the next entry in history
    std::vector<float> input, output, tail;
  };

  void ProcessBlock(Channel &channel);
  void Transform(std::vector<float> &re, std::vector<float> &im) const;

  std::string m_IrPath;
  float m_SampleRate;
  float m_Wet = 0.5f;
  float m_AppliedWet = 0.0f;
  bool m_Enabled = false;
  bool m_Loaded = false;

  std::vector<float> m_Cos, m_Sin;
  std::array<Channel, 2> m_Channels;
  size_t m_InputPos = 0;
  std::vector<float> m_WorkRe, m_WorkIm; ///< Avoid audio-thread allocation
};

} // namespace Orpheus
