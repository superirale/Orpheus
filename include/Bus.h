/**
 * @file Bus.h
 * @brief Audio bus for grouping and processing sounds.
 *
 * Provides the Bus class for routing audio through shared processing
 * chains and volume control.
 */
#pragma once

#include <memory>
#include <string>

#include "Compressor.h"
#include "OpaqueHandles.h"
#include "Types.h"

namespace Orpheus {

// Forward declaration for PIMPL
struct BusImpl;

/**
 * @brief Audio bus for grouping and processing sounds.
 *
 * Buses allow routing multiple sounds through shared volume and filter
 * processing. Common uses include Music, SFX, and Ambient buses with
 * independent volume control.
 *
 * @par Example Usage:
 * @code
 * // Create buses
 * audio.CreateBus("Music");
 * audio.CreateBus("SFX");
 *
 * // Set volumes
 * auto music = audio.GetBus("Music");
 * if (music) music.Value()->SetVolume(0.8f);
 * @endcode
 */
class Bus {
public:
  /**
   * @brief Construct a named bus.
   * @param name Unique name for this bus.
   */
  Bus(const std::string &name);

  /**
   * @brief Destructor.
   */
  ~Bus();

  // Non-copyable, movable
  Bus(const Bus &) = delete;
  Bus &operator=(const Bus &) = delete;
  Bus(Bus &&) noexcept;
  Bus &operator=(Bus &&) noexcept;

  /**
   * @brief Route an audio handle through this bus.
   *
   * The handle's current engine volume is captured as its source volume. From
   * then on the bus is the only writer of the handle's volume, which is always
   * source volume * handle gain * bus volume * duck gain * parent gain.
   * @param engine Native engine handle.
   * @param h Audio handle to route.
   */
  void AddHandle(NativeEngineHandle engine, AudioHandle h);

  /**
   * @brief Set the per-handle gain (distance, occlusion, zone or music fade).
   * @param h Audio handle previously routed with AddHandle().
   * @param gain Gain multiplier (1.0 = unchanged).
   * @return false if the handle is not routed through this bus.
   */
  bool SetHandleGain(AudioHandle h, float gain);

  /**
   * @brief Check whether any routed handle is still playing.
   */
  [[nodiscard]] bool HasActiveHandles() const;

  /**
   * @brief Advance volume fades and apply the final volume to every handle.
   * @param dt Delta time in seconds.
   * @param parentGain Output gain of the parent bus (1.0 = no parent).
   */
  void Update(float dt, float parentGain = 1.0f);

  /**
   * @brief Set the ducking multiplier. Independent of the bus volume, so
   * ducking never overwrites volumes set by the user or by snapshots.
   */
  void SetDuckGain(float gain);

  /**
   * @brief Get the ducking multiplier (1.0 = not ducked).
   */
  [[nodiscard]] float GetDuckGain() const;

  /**
   * @brief Get bus volume * duck gain, excluding any parent bus.
   */
  [[nodiscard]] float GetOutputGain() const;

  /**
   * @brief Set the bus volume immediately.
   * @param v Volume level (0.0-1.0).
   */
  void SetVolume(float v);

  /**
   * @brief Set a target volume with fade transition.
   * @param v Target volume (0.0-1.0).
   * @param fadeSeconds Duration of fade (0 = instant).
   */
  void SetTargetVolume(float v, float fadeSeconds = 0.0f);

  /**
   * @brief Get the current volume.
   * @return Current volume level.
   */
  [[nodiscard]] float GetVolume() const;

  /**
   * @brief Get the target volume.
   * @return Target volume level.
   */
  [[nodiscard]] float GetTargetVolume() const;

  /**
   * @brief Get the bus name.
   * @return Reference to the bus name.
   */
  [[nodiscard]] const std::string &GetName() const;

  /**
   * @brief Get native bus handle for advanced usage.
   * @return Opaque handle to the underlying native bus.
   * @see OpaqueHandles.h for casting instructions.
   */
  [[nodiscard]] NativeBusHandle Raw();

  /**
   * @brief Set compressor settings for this bus.
   * @param settings Compressor configuration.
   */
  void SetCompressor(const CompressorSettings &settings);

  /**
   * @brief Enable/disable the compressor.
   * @param enabled true to enable compression.
   */
  void SetCompressorEnabled(bool enabled);

  /**
   * @brief Check if compressor is enabled.
   */
  [[nodiscard]] bool IsCompressorEnabled() const;

  /**
   * @brief Get the current compressor settings.
   */
  [[nodiscard]] const CompressorSettings &GetCompressorSettings() const;

  /**
   * @brief Get the current gain reduction in dB.
   */
  [[nodiscard]] float GetCompressorGainReduction() const;

private:
  std::unique_ptr<BusImpl> m_Impl;
  std::string m_Name;
  Compressor m_Compressor;
};

} // namespace Orpheus
