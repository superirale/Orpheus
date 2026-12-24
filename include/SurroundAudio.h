/**
 * @file SurroundAudio.h
 * @brief 5.1/7.1 surround sound support with VBAP panning and LFE routing.
 *
 * Provides multi-speaker support including:
 * - Speaker layout detection
 * - Vector-Based Amplitude Panning (VBAP)
 * - Explicit LFE (subwoofer) routing
 * - Downmixing utilities
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace Orpheus {

/**
 * @brief Supported speaker layouts.
 */
enum class SpeakerLayout {
  Mono = 1,
  Stereo = 2,
  Quad = 4,
  Surround51 = 6,
  Surround71 = 8
};

/**
 * @brief Speaker channel indices for 5.1 layout.
 */
enum class Channel51 {
  FrontLeft = 0,
  FrontRight = 1,
  Center = 2,
  LFE = 3,
  SurroundLeft = 4,
  SurroundRight = 5
};

/**
 * @brief Speaker channel indices for 7.1 layout.
 */
enum class Channel71 {
  FrontLeft = 0,
  FrontRight = 1,
  Center = 2,
  LFE = 3,
  SurroundLeft = 4,
  SurroundRight = 5,
  BackLeft = 6,
  BackRight = 7
};

/**
 * @brief Speaker gains for a single voice across all channels.
 */
struct SpeakerGains {
  std::array<float, 8> gains = {0.0f};

  void Reset() { gains.fill(0.0f); }
};

/**
 * @brief What the user chose for the speakers of one voice.
 */
struct VoiceSpeakers {
  bool custom = false;     ///< Use `gains` instead of the voice's position
  SpeakerGains gains;      ///< Gains for the current layout
  float lfe = -1.0f;       ///< LFE level, or negative if not set
  float centerBias = 0.0f; ///< See SurroundPanner::ApplyCenterBias()
};

/**
 * @brief VBAP-based surround panner.
 *
 * Plays a sound through the two speakers next to its direction (Vector-Based
 * Amplitude Panning) at constant power.
 */
class SurroundPanner {
public:
  /**
   * @brief Calculate speaker gains for a direction relative to the listener.
   *
   * The closer (x, y) is to the center, the more the sound spreads over all
   * speakers, so nothing jumps when it passes through or above the listener.
   * @param x Left(-1) to Right(+1)
   * @param y Front(-1) to Back(+1)
   * @param z Height; unused because no layout has height speakers
   * @param layout Target speaker layout
   * @return Speaker gains for all channels
   */
  static SpeakerGains CalculateGains(float x, float y, float /*z*/,
                                     SpeakerLayout layout) {
    x = std::clamp(x, -1.0f, 1.0f);
    y = std::clamp(y, -1.0f, 1.0f);

    // Speakers by angle, clockwise from the front, in degrees
    switch (layout) {
    case SpeakerLayout::Mono: {
      SpeakerGains gains;
      gains.gains[0] = 1.0f;
      return gains;
    }
    case SpeakerLayout::Stereo: {
      SpeakerGains gains;
      const float pan = (x + 1.0f) * 0.5f;
      gains.gains[0] = std::sqrt(1.0f - pan);
      gains.gains[1] = std::sqrt(pan);
      return gains;
    }
    case SpeakerLayout::Quad:
      return Pan<4>({{{45, 1}, {135, 3}, {225, 2}, {315, 0}}}, x, y);
    case SpeakerLayout::Surround51:
      return Pan<5>({{{0, 2}, {30, 1}, {110, 5}, {250, 4}, {330, 0}}}, x, y);
    case SpeakerLayout::Surround71:
      return Pan<7>({{{0, 2},
                      {30, 1},
                      {90, 5},
                      {150, 7},
                      {210, 6},
                      {270, 4},
                      {330, 0}}},
                    x, y);
    }
    return {};
  }

  /**
   * @brief Move sound from the front left and right speakers to the center.
   *
   * Keeps the power the same. Only for 5.1 and 7.1 gains.
   * @param gains Existing speaker gains
   * @param centerBias 0.0 (no bias) to 1.0 (full center)
   */
  static void ApplyCenterBias(SpeakerGains &gains, float centerBias) {
    centerBias = std::clamp(centerBias, 0.0f, 1.0f);
    auto &g = gains.gains;
    g[2] = std::sqrt(g[2] * g[2] + centerBias * (g[0] * g[0] + g[1] * g[1]));
    g[0] *= std::sqrt(1.0f - centerBias);
    g[1] *= std::sqrt(1.0f - centerBias);
  }

private:
  struct Speaker {
    float angle;
    size_t channel;
  };

  template <size_t N>
  static SpeakerGains Pan(const std::array<Speaker, N> &speakers, float x,
                          float y) {
    constexpr float kDegrees = 3.14159265f / 180.0f;
    const float focus = (std::min)(1.0f, std::sqrt(x * x + y * y));
    SpeakerGains gains;
    if (focus > 0.0f) {
      float angle = std::atan2(x, -y) / kDegrees;
      if (angle < 0.0f)
        angle += 360.0f;
      // The pair of neighbors that encloses the direction
      size_t next = 0;
      while (next < N && speakers[next].angle <= angle)
        ++next;
      const Speaker &from = speakers[(next + N - 1) % N];
      const Speaker &to = speakers[next % N];
      const float a = std::sin((to.angle - angle) * kDegrees);
      const float b = std::sin((angle - from.angle) * kDegrees);
      const float scale = focus / std::sqrt(a * a + b * b);
      gains.gains[from.channel] = std::abs(a) * scale;
      gains.gains[to.channel] = std::abs(b) * scale;
    }
    const float spread =
        (1.0f - focus) / std::sqrt(static_cast<float>(N));
    float power = 0.0f;
    for (const Speaker &speaker : speakers) {
      float &gain = gains.gains[speaker.channel];
      gain += spread;
      power += gain * gain;
    }
    for (const Speaker &speaker : speakers)
      gains.gains[speaker.channel] /= std::sqrt(power);
    return gains;
  }
};

/**
 * @brief LFE routing with explicit control.
 *
 * LFE is INTENTIONAL, never automatic. Low-frequency energy
 * must be explicitly routed to the subwoofer channel.
 */
class LFERouter {
public:
  /**
   * @brief Calculate LFE gain with all modifiers.
   * @param soundLFE Base LFE gain for this sound (0-1)
   * @param snapshotLFE Snapshot LFE multiplier (0-1)
   * @param busLFE Bus LFE multiplier (0-1)
   * @param distance Distance from listener
   * @param lfeRange Maximum LFE range
   * @param occlusionFactor Occlusion (low freq propagates through walls)
   * @return Final LFE gain
   */
  static float CalculateLFE(float soundLFE, float snapshotLFE, float busLFE,
                            float distance, float lfeRange,
                            float occlusionFactor = 1.0f) {
    // Distance attenuation
    float distanceFactor = 1.0f;
    if (lfeRange > 0.0f) {
      distanceFactor = std::clamp(1.0f - (distance / lfeRange), 0.0f, 1.0f);
    }

    // LFE propagates through geometry better than high frequencies
    float effectiveOcclusion = 0.7f + 0.3f * occlusionFactor;

    // Final LFE calculation
    float lfe =
        soundLFE * snapshotLFE * busLFE * distanceFactor * effectiveOcclusion;

    return std::clamp(lfe, 0.0f, 1.0f);
  }

  /**
   * @brief Apply LFE gain to speaker gains.
   * @param gains Speaker gains to modify
   * @param lfeGain LFE level (0-1)
   * @param layout Target speaker layout
   */
  static void ApplyLFE(SpeakerGains &gains, float lfeGain,
                       SpeakerLayout layout) {
    if (layout == SpeakerLayout::Surround51 ||
        layout == SpeakerLayout::Surround71) {
      gains.gains[static_cast<int>(Channel51::LFE)] =
          std::clamp(lfeGain, 0.0f, 1.0f);
    }
  }
};

/**
 * @brief Downmix utilities for speaker layout conversion.
 */
class Downmixer {
public:
  /**
   * @brief Downmix 5.1 gains to stereo.
   */
  static SpeakerGains Downmix51ToStereo(const SpeakerGains &gains51) {
    SpeakerGains stereo;

    // ITU-R BS.775 downmix coefficients
    constexpr float kCenter = 0.707f;   // -3dB
    constexpr float kSurround = 0.707f; // -3dB
    constexpr float kLFE = 0.0f;        // LFE typically not included in stereo

    stereo.gains[0] = gains51.gains[0] + kCenter * gains51.gains[2] +
                      kSurround * gains51.gains[4] + kLFE * gains51.gains[3];

    stereo.gains[1] = gains51.gains[1] + kCenter * gains51.gains[2] +
                      kSurround * gains51.gains[5] + kLFE * gains51.gains[3];

    // Normalize to prevent clipping
    float maxGain = (std::max)(stereo.gains[0], stereo.gains[1]);
    if (maxGain > 1.0f) {
      stereo.gains[0] /= maxGain;
      stereo.gains[1] /= maxGain;
    }

    return stereo;
  }

  /**
   * @brief Downmix 7.1 gains to 5.1.
   */
  static SpeakerGains Downmix71To51(const SpeakerGains &gains71) {
    SpeakerGains gains51;

    // Copy front channels directly
    for (int i = 0; i < 6; ++i) {
      gains51.gains[i] = gains71.gains[i];
    }

    // Fold back channels into surround
    gains51.gains[4] += gains71.gains[6] * 0.707f; // Back Left → Surround Left
    gains51.gains[5] +=
        gains71.gains[7] * 0.707f; // Back Right → Surround Right

    return gains51;
  }

  /**
   * @brief Auto-downmix gains to target layout.
   */
  static SpeakerGains AutoDownmix(const SpeakerGains &source,
                                  SpeakerLayout sourceLayout,
                                  SpeakerLayout targetLayout) {
    if (sourceLayout == targetLayout) {
      return source;
    }

    SpeakerGains result = source;

    // 7.1 → 5.1
    if (sourceLayout == SpeakerLayout::Surround71 &&
        targetLayout == SpeakerLayout::Surround51) {
      return Downmix71To51(source);
    }

    // 5.1 → Stereo
    if (sourceLayout == SpeakerLayout::Surround51 &&
        targetLayout == SpeakerLayout::Stereo) {
      return Downmix51ToStereo(source);
    }

    // 7.1 → Stereo (via 5.1)
    if (sourceLayout == SpeakerLayout::Surround71 &&
        targetLayout == SpeakerLayout::Stereo) {
      return Downmix51ToStereo(Downmix71To51(source));
    }

    return result;
  }
};

/**
 * @brief Get number of channels for a layout.
 */
inline int GetChannelCount(SpeakerLayout layout) {
  return static_cast<int>(layout);
}

/**
 * @brief Get speaker layout from channel count.
 */
inline SpeakerLayout GetLayoutFromChannels(int channels) {
  switch (channels) {
  case 1:
    return SpeakerLayout::Mono;
  case 2:
    return SpeakerLayout::Stereo;
  case 4:
    return SpeakerLayout::Quad;
  case 6:
    return SpeakerLayout::Surround51;
  case 8:
    return SpeakerLayout::Surround71;
  default:
    return SpeakerLayout::Stereo;
  }
}

} // namespace Orpheus
