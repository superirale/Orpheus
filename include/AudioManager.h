/**
 * @file AudioManager.h
 * @brief Main interface for the Orpheus Audio Engine.
 *
 * AudioManager is the primary class for all audio operations including
 * initialization, event playback, 3D audio, zones, snapshots, and more.
 *
 * @see Orpheus.h for the single-include header.
 */
#pragma once
#include "ResourceProvider.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "AudioCodec.h"
#include "AudioZone.h"
#include "Compressor.h"
#include "ConvolutionReverb.h"
#include "Error.h"
#include "HDRAudio.h"
#include "Listener.h"
#include "MusicManager.h"
#include "OcclusionMaterial.h"
#include "OcclusionQuery.h"
#include "Parameter.h"
#include "Profiler.h"
#include "RTPCCurve.h"
#include "RaytracedAcoustics.h"
#include "ReverbBus.h"
#include "SoundBank.h"
#include "SurroundAudio.h"
#include "Types.h"
#include "Voice.h"
#include "ZoneShape.h"

namespace Orpheus {

// Forward declarations for types used in API
class Bus;
class Parameter;

/**
 * @brief Callback for zone entry events.
 * @param zoneName Name of the zone entered.
 */
using ZoneEnterCallback = std::function<void(const std::string &)>;

/**
 * @brief Callback for zone exit events.
 * @param zoneName Name of the zone exited.
 */
using ZoneExitCallback = std::function<void(const std::string &)>;

/**
 * @brief Main audio system manager.
 *
 * AudioManager provides a high-level interface to the Orpheus audio engine.
 * It handles initialization, event playback, 3D spatialization, zones,
 * snapshots, buses, reverb, and occlusion.
 *
 * @par Basic Usage:
 * @code
 * Orpheus::AudioManager audio;
 * if (!audio.Init()) {
 *     // Handle error
 * }
 *
 * // Register and play events
 * audio.RegisterEvent({"explosion", "sounds/explosion.wav", "SFX"});
 * audio.PlayEvent("explosion", {10.0f, 0.0f, 5.0f});
 *
 * // Main loop
 * while (running) {
 *     audio.Update(deltaTime);
 * }
 *
 * audio.Shutdown();
 * @endcode
 *
 * @note Call Init() before any other operations.
 * @note Call Update() each frame to process audio state.
 * @note Call Shutdown() before destruction.
 *
 * @par Thread Safety:
 * Most methods must be called from the main thread (the thread that called
 * Init()). The following methods are thread-safe:
 * - SetGlobalParameter() - Protected by internal mutex
 * - GetParam() - Protected by internal mutex
 *
 * @warning Calling non-thread-safe methods from multiple threads causes
 *          undefined behavior.
 *
 * @par ABI Stability:
 * This class uses the PIMPL idiom. Implementation details are hidden,
 * allowing internal changes without breaking binary compatibility.
 */
class AudioManager {
public:
  /**
   * @brief Default constructor.
   */
  AudioManager();

  /**
   * @brief Destructor (calls Shutdown if needed).
   */
  ~AudioManager();

  // Non-copyable
  AudioManager(const AudioManager &) = delete;
  AudioManager &operator=(const AudioManager &) = delete;

  // Movable
  AudioManager(AudioManager &&) noexcept;
  AudioManager &operator=(AudioManager &&) noexcept;

  /// @name Core Lifecycle
  /// @{

  /**
   * @brief Initialize the audio engine.
   * @param layout Speakers to mix for: Mono, Stereo, Surround51 or
   * Surround71. The system mixes down if the device has fewer. If the layout
   * cannot be opened, as on Android and the web, output is stereo; check
   * GetSpeakerLayout().
   * @return Status indicating success or error.
   */
  Status Init(SpeakerLayout layout = SpeakerLayout::Stereo);

  /**
   * @brief Initialize without opening an audio device.
   *
   * Nothing is audible; the caller pulls audio with SoLoud's mix() through
   * GetNativeEngine(). Intended for tests, servers and offline rendering.
   * Requires a SoLoud built with the null driver (WITH_NULL).
   * 5.1 and 7.1 audio is ordered as in Channel51 and Channel71.
   * @return Status indicating success or error.
   */
  Status InitHeadless(uint32_t sampleRate = 44100, uint32_t bufferSize = 512,
                      SpeakerLayout layout = SpeakerLayout::Stereo);

  /**
   * @brief Shutdown the audio engine.
   */
  void Shutdown();

  /**
   * @brief Update audio state. Call once per frame.
   * @param dt Delta time in seconds.
   */
  void Update(float dt);

  /// @}

  /// @name Event Playback
  /// @{

  /**
   * @brief Play a registered audio event in 2D (music, UI, narration).
   *
   * Distance attenuation, occlusion and Doppler do not apply.
   * @param name Event name.
   * @return Result containing VoiceID or error.
   */
  Result<VoiceID> PlayEvent(const std::string &name);

  /**
   * @brief Play a registered audio event at a position in the world.
   *
   * Volume fades to silence at the event's maxDistance from the listener.
   * @param name Event name.
   * @param position 3D position.
   * @return Result containing VoiceID or error.
   */
  Result<VoiceID> PlayEvent(const std::string &name, Vector3 position);

  /**
   * @brief Move a playing voice. A voice started in 2D becomes positional.
   * @param id Voice ID.
   * @param position New 3D position.
   */
  void SetVoicePosition(VoiceID id, const Vector3 &position);

  /**
   * @brief Play an event directly and return its handle.
   * @param name Event name.
   * @return Result containing AudioHandle or error.
   */
  Result<AudioHandle> PlayEventDirect(const std::string &name);

  /**
   * @brief Register an event from a descriptor.
   * @param ed Event descriptor.
   */
  void RegisterEvent(const EventDescriptor &ed);

  /**
   * @brief Register an event from a JSON string.
   * @param jsonString JSON event definition.
   * @return Status indicating success or error.
   */
  Status RegisterEvent(const std::string &jsonString);

  /**
   * @brief Load events from a JSON file.
   * @param jsonPath Path to JSON file.
   * @return Status indicating success or error.
   */
  Status LoadEventsFromFile(const std::string &jsonPath);
  Status LoadEventsFromJson(const std::string& text);
  // Main-thread only; can be configured before Init. Existing streams keep
  // their readers. Pass {} to restore normal filesystem loading.
  void SetResourceProvider(ResourceProvider provider);

  /// @}

  /// @name Parameters
  /// @{

  /**
   * @brief Set a global parameter value.
   * @param name Parameter name.
   * @param value New value.
   */
  void SetGlobalParameter(const std::string &name, float value);

  /**
   * @brief Get a parameter by name.
   * @param name Parameter name.
   * @return Pointer to parameter, or nullptr if not found.
   */
  [[nodiscard]] Parameter *GetParam(const std::string &name);

  /// @}

  /// @name RTPC Curves
  /// @{

  /**
   * @brief Bind a parameter to a curve-modified effect callback.
   *
   * When the parameter changes, the curve evaluates the new value
   * and calls the callback with the interpolated output.
   *
   * @param paramName Parameter name to bind.
   * @param curve RTPC curve defining input-output mapping.
   * @param callback Function called with curve output when parameter changes.
   */
  void BindRTPC(const std::string &paramName, const RTPCCurve &curve,
                std::function<void(float)> callback);

  /**
   * @brief Remove all RTPC bindings for a parameter.
   * @param paramName Parameter name to unbind.
   */
  void UnbindRTPC(const std::string &paramName);

  /// @}

  /// @name Audio Zones
  /// @{

  /**
   * @brief Add an audio zone.
   * @param eventName Event to play in the zone.
   * @param pos Zone center position.
   * @param inner Inner radius (full volume).
   * @param outer Outer radius (zero volume).
   */
  void AddAudioZone(const std::string &eventName, const Vector3 &pos,
                    float inner, float outer);

  /**
   * @brief Add an audio zone with snapshot.
   * @param eventName Event to play in the zone.
   * @param pos Zone center position.
   * @param inner Inner radius.
   * @param outer Outer radius.
   * @param snapshotName Snapshot to apply when active.
   * @param fadeIn Snapshot fade-in time.
   * @param fadeOut Snapshot fade-out time.
   */
  void AddAudioZone(const std::string &eventName, const Vector3 &pos,
                    float inner, float outer, const std::string &snapshotName,
                    float fadeIn = 0.5f, float fadeOut = 0.5f);

  /**
   * @brief Add a box-shaped audio zone.
   * @param eventName Event to play in the zone.
   * @param min Minimum corner of the box.
   * @param max Maximum corner of the box.
   * @param fadeDistance Distance for volume fade at edges.
   */
  void AddBoxZone(const std::string &eventName, const Vector3 &min,
                  const Vector3 &max, float fadeDistance = 5.0f);

  /**
   * @brief Add a polygon-shaped audio zone.
   * @param eventName Event to play in the zone.
   * @param points 2D polygon vertices (x, z plane).
   * @param minY Minimum height.
   * @param maxY Maximum height.
   * @param fadeDistance Distance for volume fade at edges.
   */
  void AddPolygonZone(const std::string &eventName,
                      const std::vector<Vector2> &points, float minY,
                      float maxY, float fadeDistance = 5.0f);

  /**
   * @brief Enable/disable volume normalization for overlapping zones.
   *
   * When enabled, zone volumes are normalized so they sum to 1.0 max,
   * preventing clipping when multiple zones overlap.
   *
   * @param enabled true to enable crossfading, false for independent volumes.
   */
  void SetZoneCrossfadeEnabled(bool enabled);

  /**
   * @brief Check if zone crossfading is enabled.
   * @return true if crossfading is enabled.
   */
  [[nodiscard]] bool IsZoneCrossfadeEnabled() const;

  /**
   * @brief Get a zone by event name for direct manipulation.
   * @param eventName Event name used when creating the zone.
   * @return Pointer to the zone, or nullptr if not found.
   */
  [[nodiscard]] AudioZone *GetZone(const std::string &eventName);

  /**
   * @brief Set the position of a zone.
   * @param eventName Event name of the zone.
   * @param pos New position.
   */
  void SetZonePosition(const std::string &eventName, const Vector3 &pos);

  /**
   * @brief Set the radii of a zone.
   * @param eventName Event name of the zone.
   * @param inner New inner radius.
   * @param outer New outer radius.
   */
  void SetZoneRadii(const std::string &eventName, float inner, float outer);

  /// @}

  /// @name Listener Management
  /// @{

  /**
   * @brief Create a new listener.
   * @return Unique listener ID.
   */
  ListenerID CreateListener();

  /**
   * @brief Destroy a listener.
   * @param id Listener ID.
   */
  void DestroyListener(ListenerID id);

  /**
   * @brief Set listener position.
   * @param id Listener ID.
   * @param pos New position.
   */
  void SetListenerPosition(ListenerID id, const Vector3 &pos);

  /**
   * @brief Set listener position (component form).
   * @param id Listener ID.
   * @param x X coordinate.
   * @param y Y coordinate.
   * @param z Z coordinate.
   */
  void SetListenerPosition(ListenerID id, float x, float y, float z);

  /**
   * @brief Set listener velocity (for Doppler).
   * @param id Listener ID.
   * @param vel Velocity vector.
   */
  void SetListenerVelocity(ListenerID id, const Vector3 &vel);

  /**
   * @brief Set listener orientation.
   * @param id Listener ID.
   * @param forward Forward direction.
   * @param up Up direction.
   */
  void SetListenerOrientation(ListenerID id, const Vector3 &forward,
                              const Vector3 &up);

  /// @}

  /// @name Bus API
  /// @{

  /**
   * @brief Create a new audio bus.
   * @param name Unique bus name.
   */
  void CreateBus(const std::string &name);

  /**
   * @brief Get a bus by name.
   * @param name Bus name.
   * @return Result containing shared_ptr to Bus or error.
   */
  [[nodiscard]] Result<std::shared_ptr<Bus>> GetBus(const std::string &name);

  /**
   * @brief Set compressor settings for a bus.
   * @param busName Bus name.
   * @param settings Compressor configuration.
   */
  void SetBusCompressor(const std::string &busName,
                        const CompressorSettings &settings);

  /**
   * @brief Enable/disable the compressor on a bus.
   * @param busName Bus name.
   * @param enabled true to enable compression.
   */
  void SetBusCompressorEnabled(const std::string &busName, bool enabled);

  /**
   * @brief Set a hard limiter on a bus.
   * @param busName Bus name.
   * @param thresholdDb Limiting threshold in dB.
   */
  void SetBusLimiter(const std::string &busName, float thresholdDb);

  /// @}

  /// @name Convolution Reverb
  /// @{

  /**
   * @brief Create a convolution reverb with an impulse response.
   * @param name Unique name for this reverb.
   * @param irPath Path to the impulse response audio file.
   * @return true if created successfully; false before Init() or if the file
   * cannot be loaded.
   */
  bool CreateConvolutionReverb(const std::string &name,
                               const std::string &irPath);

  /**
   * @brief Set the level a convolution reverb adds to the dry sound.
   * @param name Reverb name.
   * @param wet Wet level (0.0-1.0).
   */
  void SetConvolutionReverbWet(const std::string &name, float wet);

  /**
   * @brief Enable/disable a convolution reverb.
   * @param name Reverb name.
   * @param enabled true to enable.
   */
  void SetConvolutionReverbEnabled(const std::string &name, bool enabled);

  /**
   * @brief Get a convolution reverb by name.
   * @param name Reverb name.
   * @return Pointer to the reverb, or nullptr if not found.
   */
  [[nodiscard]] ConvolutionReverb *
  GetConvolutionReverb(const std::string &name);

  /// @}

  /// @name HDR Audio
  /// @{

  /**
   * @brief Set target loudness for HDR processing.
   * @param lufs Target loudness in LUFS (-14 for streaming, -23 for broadcast).
   */
  void SetTargetLoudness(float lufs);

  /**
   * @brief Get target loudness.
   */
  [[nodiscard]] float GetTargetLoudness() const;

  /**
   * @brief Enable/disable HDR audio processing.
   */
  void SetHDREnabled(bool enabled);

  /**
   * @brief Check if HDR is enabled.
   */
  [[nodiscard]] bool IsHDREnabled() const;

  /**
   * @brief Get current momentary loudness (400ms window).
   */
  [[nodiscard]] float GetMomentaryLUFS() const;

  /**
   * @brief Get current short-term loudness (3 second window).
   */
  [[nodiscard]] float GetShortTermLUFS() const;

  /**
   * @brief Get current true peak level in dB.
   */
  [[nodiscard]] float GetTruePeakDB() const;

  /// @}

  /// @name Surround Audio
  /// @{

  /**
   * @brief Get the layout that sounds are mixed for.
   *
   * Positional sounds follow it automatically; the methods below override
   * that for single voices.
   */
  [[nodiscard]] SpeakerLayout GetSpeakerLayout() const;

  /**
   * @brief Choose the speakers of a voice instead of using its position.
   *
   * Stays in effect until the voice ends. Distance still applies.
   * @param handle Voice ID, or a handle from PlayEventDirect().
   * @param gains Speaker gains for the layout of GetSpeakerLayout().
   */
  void SetVoiceSurroundGains(AudioHandle handle, const SpeakerGains &gains);

  /**
   * @brief Set LFE gain for a voice (explicit routing). 5.1 and 7.1 only.
   * @param handle Voice ID, or a handle from PlayEventDirect().
   * @param lfeGain LFE level (0.0-1.0). LFE is intentional, never automatic.
   */
  void SetVoiceLFEGain(AudioHandle handle, float lfeGain);

  /**
   * @brief Move a voice from the front speakers to the center one. 5.1 and 7.1
   * only.
   * @param handle Voice ID, or a handle from PlayEventDirect().
   * @param centerBias 0.0 (no change) to 1.0 (all of it).
   */
  void SetVoiceCenterBias(AudioHandle handle, float centerBias);

  /// @}

  /// @name Ray-traced Acoustics
  /// @{

  /**
   * @brief Enable/disable ray-traced acoustics.
   */
  void SetRayTracingEnabled(bool enabled);

  /**
   * @brief Check if ray tracing is enabled.
   */
  [[nodiscard]] bool IsRayTracingEnabled() const;

  /**
   * @brief Set number of rays per source.
   * @param count Ray count (8-1024).
   */
  void SetRayCount(int count);

  /**
   * @brief Set geometry intersection callback for ray tracing.
   * @param callback Function that tests ray-scene intersections.
   */
  void SetGeometryCallback(GeometryCallback callback);

  /**
   * @brief Get the ray tracer instance.
   */
  [[nodiscard]] AcousticRayTracer &GetRayTracer();

  /// @}

  /// @name Audio Codec
  /// @{

  /**
   * @brief Create a decoder for a compressed audio file.
   * @param path Path to audio file (.ogg, .opus).
   * @return Decoder instance or nullptr on failure.
   */
  [[nodiscard]] std::unique_ptr<AudioDecoder>
  CreateDecoder(const std::string &path);

  /**
   * @brief Detect codec type from file extension.
   */
  [[nodiscard]] static AudioCodec DetectCodec(const std::string &path);

  /// @}

  /// @name Snapshot API
  /// @{

  /**
   * @brief Create a new snapshot.
   * @param name Unique snapshot name.
   */
  void CreateSnapshot(const std::string &name);

  /**
   * @brief Set a bus volume in a snapshot.
   * @param snap Snapshot name.
   * @param bus Bus name.
   * @param volume Target volume.
   */
  void SetSnapshotBusVolume(const std::string &snap, const std::string &bus,
                            float volume);

  /**
   * @brief Apply a snapshot.
   * @param name Snapshot name.
   * @param fadeSeconds Fade transition time.
   * @return Status indicating success or error.
   */
  Status ApplySnapshot(const std::string &name, float fadeSeconds = 0.3f);

  /**
   * @brief Reset all bus volumes to defaults.
   * @param fadeSeconds Fade transition time.
   */
  void ResetBusVolumes(float fadeSeconds = 0.3f);

  /**
   * @brief Restore an event to its own volume by resetting its bus to 1.0.
   * @param eventName Event name.
   * @param fadeSeconds Fade transition time.
   */
  void ResetEventVolume(const std::string &eventName, float fadeSeconds = 0.3f);

  /// @}

  /// @name Voice Pool API
  /// @{

  /**
   * @brief Set maximum concurrent voices.
   * @param maxReal Maximum real (hardware) voices.
   */
  void SetMaxVoices(uint32_t maxReal);

  /**
   * @brief Get maximum concurrent voices.
   * @return Maximum voice count.
   */
  [[nodiscard]] uint32_t GetMaxVoices() const;

  /**
   * @brief Set voice stealing behavior.
   * @param behavior Steal behavior.
   */
  void SetStealBehavior(StealBehavior behavior);

  /**
   * @brief Get current steal behavior.
   * @return Current StealBehavior.
   */
  [[nodiscard]] StealBehavior GetStealBehavior() const;

  /**
   * @brief Get count of all active voices.
   * @return Active voice count (real + virtual).
   */
  [[nodiscard]] uint32_t GetActiveVoiceCount() const;

  /**
   * @brief Get count of real (playing) voices.
   * @return Real voice count.
   */
  [[nodiscard]] uint32_t GetRealVoiceCount() const;

  /**
   * @brief Get count of virtual voices.
   * @return Virtual voice count.
   */
  [[nodiscard]] uint32_t GetVirtualVoiceCount() const;

  /// @}

  /// @name Mix Zone API
  /// @{

  /**
   * @brief Add a mix zone.
   * @param name Unique zone name.
   * @param snapshotName Snapshot to apply.
   * @param pos Zone center position.
   * @param inner Inner radius.
   * @param outer Outer radius.
   * @param priority Zone priority.
   * @param fadeIn Fade-in time.
   * @param fadeOut Fade-out time.
   */
  void AddMixZone(const std::string &name, const std::string &snapshotName,
                  const Vector3 &pos, float inner, float outer,
                  uint8_t priority = 128, float fadeIn = 0.5f,
                  float fadeOut = 0.5f);

  /**
   * @brief Remove a mix zone.
   * @param name Zone name.
   */
  void RemoveMixZone(const std::string &name);

  /**
   * @brief Set callback for zone entry.
   * @param cb Callback function.
   */
  void SetZoneEnterCallback(ZoneEnterCallback cb);

  /**
   * @brief Set callback for zone exit.
   * @param cb Callback function.
   */
  void SetZoneExitCallback(ZoneExitCallback cb);

  /**
   * @brief Get the currently active mix zone.
   * @return Reference to zone name (empty if none).
   */
  [[nodiscard]] const std::string &GetActiveMixZone() const;

  /// @}

  /// @name Reverb Bus API
  /// @{

  /**
   * @brief Create a reverb bus with custom parameters.
   * @param name Unique bus name.
   * @param roomSize Room size (0.0-1.0).
   * @param damp High frequency damping (0.0-1.0).
   * @param wet Wet/dry mix (0.0-1.0).
   * @param width Stereo width (0.0-1.0).
   * @return Status indicating success or error.
   */
  Status CreateReverbBus(const std::string &name, float roomSize = 0.5f,
                         float damp = 0.5f, float wet = 0.5f,
                         float width = 1.0f);

  /**
   * @brief Create a reverb bus from a preset.
   * @param name Unique bus name.
   * @param preset Reverb preset.
   * @return Status indicating success or error.
   */
  Status CreateReverbBus(const std::string &name, ReverbPreset preset);

  /**
   * @brief Get a reverb bus by name.
   * @param name Bus name.
   * @return Result containing shared_ptr to ReverbBus or error.
   */
  [[nodiscard]] Result<std::shared_ptr<ReverbBus>>
  GetReverbBus(const std::string &name);

  /**
   * @brief Set reverb parameters with optional fade.
   * @param name Reverb bus name.
   * @param wet Wet level.
   * @param roomSize Room size.
   * @param damp Damping.
   * @param fadeTime Transition time.
   */
  void SetReverbParams(const std::string &name, float wet, float roomSize,
                       float damp, float fadeTime = 0.0f);

  /**
   * @brief Add a reverb zone.
   * @param name Unique zone name.
   * @param reverbBusName Target reverb bus.
   * @param pos Zone center position.
   * @param inner Inner radius.
   * @param outer Outer radius.
   * @param priority Zone priority.
   */
  void AddReverbZone(const std::string &name, const std::string &reverbBusName,
                     const Vector3 &pos, float inner, float outer,
                     uint8_t priority = 128);

  /**
   * @brief Remove a reverb zone.
   * @param name Zone name.
   */
  void RemoveReverbZone(const std::string &name);

  /**
   * @brief Set reverb parameters in a snapshot.
   * @param snapshotName Snapshot name.
   * @param reverbBusName Reverb bus name.
   * @param wet Wet level.
   * @param roomSize Room size.
   * @param damp Damping.
   * @param width Stereo width.
   */
  void SetSnapshotReverbParams(const std::string &snapshotName,
                               const std::string &reverbBusName, float wet,
                               float roomSize, float damp, float width = 1.0f);

  /**
   * @brief Get names of all active reverb zones.
   * @return Vector of active zone names.
   */
  [[nodiscard]] std::vector<std::string> GetActiveReverbZones() const;

  /// @}

  /// @name Occlusion API
  /// @{

  /**
   * @brief Set the occlusion query callback.
   *
   * The game engine must provide this to enable occlusion.
   * @param callback Raycast callback function.
   */
  void SetOcclusionQueryCallback(OcclusionQueryCallback callback);

  /**
   * @brief Register a custom occlusion material.
   * @param mat Material to register.
   */
  void RegisterOcclusionMaterial(const OcclusionMaterial &mat);

  /**
   * @brief Enable or disable occlusion.
   * @param enabled true to enable.
   */
  void SetOcclusionEnabled(bool enabled);

  /**
   * @brief Set the occlusion threshold.
   * @param threshold Threshold value (0.0-1.0).
   */
  void SetOcclusionThreshold(float threshold);

  /**
   * @brief Set occlusion smoothing time.
   * @param seconds Interpolation time.
   */
  void SetOcclusionSmoothingTime(float seconds);

  /**
   * @brief Set occlusion update rate.
   * @param hz Updates per second.
   */
  void SetOcclusionUpdateRate(float hz);

  /**
   * @brief Set lowpass filter range for occlusion.
   * @param minFreq Minimum frequency at full occlusion.
   * @param maxFreq Maximum frequency at no occlusion.
   */
  void SetOcclusionLowPassRange(float minFreq, float maxFreq);

  /**
   * @brief Set maximum volume reduction from occlusion.
   * @param maxReduction Maximum reduction (0.0-1.0).
   */
  void SetOcclusionVolumeReduction(float maxReduction);

  /**
   * @brief Check if occlusion is enabled.
   * @return true if enabled.
   */
  [[nodiscard]] bool IsOcclusionEnabled() const;

  /// @}

  /// @name Ducking API
  /// @{

  /**
   * @brief Add a ducking rule for automatic volume control.
   *
   * When audio plays on the sidechain bus, the target bus volume
   * is automatically reduced.
   *
   * @param targetBus Bus to duck (e.g., "Music").
   * @param sidechainBus Bus that triggers ducking (e.g., "Dialogue").
   * @param duckLevel Volume when ducked (0.0-1.0, default: 0.3).
   * @param attackTime Fade down time in seconds (default: 0.1).
   * @param releaseTime Fade up time in seconds (default: 0.5).
   * @param holdTime Hold ducked level after sidechain stops (default: 0.1).
   */
  void AddDuckingRule(const std::string &targetBus,
                      const std::string &sidechainBus, float duckLevel = 0.3f,
                      float attackTime = 0.1f, float releaseTime = 0.5f,
                      float holdTime = 0.1f);

  /**
   * @brief Remove a ducking rule.
   * @param targetBus Target bus name.
   * @param sidechainBus Sidechain bus name.
   */
  void RemoveDuckingRule(const std::string &targetBus,
                         const std::string &sidechainBus);

  /**
   * @brief Check if a bus is currently being ducked.
   * @param targetBus Bus name to check.
   * @return true if the bus is being ducked.
   */
  [[nodiscard]] bool IsDucking(const std::string &targetBus) const;

  /// @}

  /// @name Doppler API
  /// @{

  /**
   * @brief Set velocity for a playing voice (for Doppler calculation).
   * @param id Voice ID.
   * @param velocity Velocity vector in world units per second.
   */
  void SetVoiceVelocity(VoiceID id, const Vector3 &velocity);

  /**
   * @brief Enable or disable Doppler effect globally.
   * @param enabled True to enable Doppler processing.
   */
  void SetDopplerEnabled(bool enabled);

  /**
   * @brief Set the speed of sound for Doppler calculations.
   * @param speed Speed of sound in world units per second (default: 343 m/s).
   */
  void SetSpeedOfSound(float speed);

  /**
   * @brief Set the Doppler exaggeration factor.
   * @param factor Multiplier for Doppler effect (1.0 = realistic, >1 =
   * exaggerated).
   */
  void SetDopplerFactor(float factor);

  /// @}

  /// @name Markers/Cues API
  /// @{

  /**
   * @brief Add a marker callback at a specific time position.
   * @param id Voice ID.
   * @param time Time in seconds from start of audio.
   * @param name Optional name for removal.
   * @param callback Function to call when marker is reached.
   */
  void AddMarker(VoiceID id, float time, const std::string &name,
                 std::function<void()> callback);

  /**
   * @brief Remove a marker by name.
   * @param id Voice ID.
   * @param name Marker name to remove.
   */
  void RemoveMarker(VoiceID id, const std::string &name);

  /**
   * @brief Remove all markers from a voice.
   * @param id Voice ID.
   */
  void ClearMarkers(VoiceID id);

  /// @}

  /// @name Interactive Music API
  /// @{

  /**
   * @brief Get the music manager for interactive music control.
   * @return Reference to the MusicManager instance.
   */
  [[nodiscard]] MusicManager &GetMusicManager();

  /// @}

  /// @name Output and Sound Handles
  /// @{

  /**
   * @brief Set the volume of the whole output, applied after every bus.
   *
   * Unlike the `Master` bus, this changes at once and is meant for
   * settings such as a global mute or lower volume while the game is in the
   * background. Does nothing before Init().
   *
   * @param volume Linear gain, 0 or more.
   */
  void SetOutputVolume(float volume);

  /**
   * @brief Get the volume set with SetOutputVolume().
   * @return Linear gain, or -1 before Init().
   */
  [[nodiscard]] float GetOutputVolume() const;

  /**
   * @brief Get the audio backend that Init() opened.
   * @return Backend name, sample rate and channel count; empty before Init().
   */
  [[nodiscard]] BackendInfo GetBackendInfo() const;

  /**
   * @brief Count the sounds the mixer is playing.
   *
   * Counts events, direct sounds and music, playing or paused. Buses and
   * the voices Orpheus uses inside its reverbs are not counted, so the
   * result is 0 once every sound has ended.
   *
   * @return Number of playing sounds.
   */
  [[nodiscard]] uint32_t GetPlayingSoundCount() const;

  /**
   * @brief Check whether a sound from PlayEventDirect() is still playing.
   * @param handle Handle of the sound.
   * @return False once it has ended or been stopped.
   */
  [[nodiscard]] bool IsSoundPlaying(AudioHandle handle) const;

  /**
   * @brief Stop a sound from PlayEventDirect() at once.
   * @param handle Handle of the sound. Ended sounds are ignored.
   */
  void StopSound(AudioHandle handle);

  /**
   * @brief Set the volume of a sound from PlayEventDirect().
   *
   * Replaces the volume the event gave it; the sound's bus still applies.
   *
   * @param handle Handle of the sound.
   * @param volume Linear gain, 0 or more.
   */
  void SetSoundVolume(AudioHandle handle, float volume);

  /**
   * @brief Get the volume of a sound from PlayEventDirect().
   * @param handle Handle of the sound.
   * @return Linear gain, or 0 if the sound has ended.
   */
  [[nodiscard]] float GetSoundVolume(AudioHandle handle) const;

  /**
   * @brief Pan a sound from PlayEventDirect() between left and right.
   * @param handle Handle of the sound.
   * @param pan -1 for left, 0 for center, 1 for right.
   */
  void SetSoundPan(AudioHandle handle, float pan);

  /**
   * @brief Make a sound from PlayEventDirect() loop or stop looping.
   * @param handle Handle of the sound.
   * @param looping True to loop until stopped.
   */
  void SetSoundLooping(AudioHandle handle, bool looping);

  /**
   * @brief Check that encoded audio can be played.
   *
   * Decodes the data the way an event would, without playing it.
   *
   * @param data Encoded WAV, Ogg Vorbis, MP3 or FLAC data. It is not copied
   * and need only live for the call.
   * @param size Size of the data in bytes.
   * @param stream True to check it as a streamed sound, false as one
   * decoded in full.
   * @return Ok, or InvalidFormat if it cannot be decoded or has no length.
   */
  [[nodiscard]] static Status CheckSound(const unsigned char *data,
                                         std::size_t size, bool stream);

  /// @}

  /// @name Profiler
  /// @{

  /**
   * @brief Get current audio engine statistics.
   *
   * Returns voice counts, CPU usage, memory usage, and engine settings.
   *
   * @return AudioStats struct with current engine state.
   */
  [[nodiscard]] AudioStats GetStats() const;

  /// @}

  /// @name Engine Access
  /// @{

  /**
   * @brief Get opaque handle to the native audio engine.
   * @return Opaque handle to the engine for advanced usage.
   */
  [[nodiscard]] NativeEngineHandle GetNativeEngine();

  /// @}

private:
  Result<VoiceID> PlayVoice(const std::string &name, const Vector3 &position,
                            bool spatial);
  void UpdateMixZones(const Vector3 &listenerPos);
  void UpdateReverbZones(const Vector3 &listenerPos);

  class Impl;
  std::unique_ptr<Impl> pImpl;
};

} // namespace Orpheus
