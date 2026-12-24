#include "../include/AudioManager.h"
#include "../include/AudioZone.h"
#include "../include/Bus.h"
#include "../include/Ducker.h"
#include "../include/Event.h"
#include "../include/Listener.h"
#include "../include/Log.h"
#include "../include/MixZone.h"
#include "../include/OcclusionProcessor.h"
#include "../include/Parameter.h"
#include "../include/ReverbZone.h"
#include "../include/Snapshot.h"
#include "../include/VoicePool.h"
#include "BusFilters_Internal.h"
#include "HDRFilter_Internal.h"
#include "MixLoad_Internal.h"
#include "ResourceIO.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <random>
#include <unordered_map>
#include <unordered_set>

#include <soloud_biquadresonantfilter.h>
#include <soloud_thread.h>
#include <soloud_wav.h>
#include <soloud_wavstream.h>

#ifdef __EMSCRIPTEN__
// Forward-declare the AudioWorklet backend at global scope so it gets the
// correct SoLoud:: linkage name (declaring inside namespace Orpheus would
// mangle to Orpheus:: which doesn't match the symbol in the backend .o).
namespace SoLoud {
extern result emscripten_audioworklet_init_async(Soloud *, unsigned int,
                                                 unsigned int, unsigned int,
                                                 unsigned int);
} // namespace SoLoud
#endif

namespace Orpheus {

// Thread-local random engine for randomization
static thread_local std::mt19937 s_RandomEngine{std::random_device{}()};

// =============================================================================
// AudioManager::Impl - Private Implementation
// =============================================================================

class AudioManager::Impl {
public:
  SoLoud::Soloud engine;
  SoundBank bank;
  ResourceProvider provider;
  AudioEvent event;
  VoicePool voicePool;
  std::unordered_map<std::string, double> soundLengths; // seconds, by path
  // Positional sounds on their way to the reverbs
  std::shared_ptr<Detail::ReverbSend> reverbSend =
      std::make_shared<Detail::ReverbSend>();
  std::unordered_map<std::string, std::shared_ptr<Bus>> buses;
  std::vector<std::shared_ptr<AudioZone>> zones;
  std::unordered_map<ListenerID, Listener> listeners;
  ListenerID nextListenerID = 1;
  std::unordered_map<std::string, Parameter> parameters;
  std::mutex paramMutex;

  std::unordered_map<std::string, Snapshot> snapshots;

  std::vector<std::shared_ptr<MixZone>> mixZones;
  std::string activeMixZone;
  ZoneEnterCallback zoneEnterCallback;
  ZoneExitCallback zoneExitCallback;

  std::unordered_map<std::string, std::shared_ptr<ReverbBus>> reverbBuses;
  std::vector<std::shared_ptr<ReverbZone>> reverbZones;
  // Reverb buses that have had a zone, which then controls their level
  std::unordered_set<std::string> zonedReverbs;

  OcclusionProcessor occlusionProcessor;

  Ducker ducker;

  // Doppler settings
  bool dopplerEnabled = true;
  float speedOfSound = 343.0f; // m/s at 20°C
  float dopplerFactor = 1.0f;  // Exaggeration factor

  // Music manager
  std::unique_ptr<MusicManager> musicManager;

  // RTPC bindings
  std::vector<std::shared_ptr<RTPCBinding>> rtpcBindings;

  // Zone crossfading
  bool zoneCrossfadeEnabled = true;

  // Convolution reverbs
  std::unordered_map<std::string, std::unique_ptr<ConvolutionReverb>>
      convolutionReverbs;

  // HDR Audio
  HDRMixer hdrMixer;
  std::unique_ptr<HDRFilter> hdrFilter;

  // Profiling and output, in the order they run after mixing
  Detail::MixLoad mixLoad;
  Detail::MixLoadFilter loadBegin{&mixLoad, false}, loadEnd{&mixLoad, true};
  Detail::DeviceOrderFilter deviceOrder;

  // Speaker settings of sounds from PlayEventDirect()
  std::unordered_map<AudioHandle, VoiceSpeakers> directSpeakers;

  // Ray-traced Acoustics
  AcousticRayTracer rayTracer;

  NativeEngineHandle GetEngineHandle() { return NativeEngineHandle{&engine}; }

  Impl() : event(NativeEngineHandle{nullptr}, bank) {
    // Note: event is re-initialized in Init() with valid engine handle
  }

  void InitSubsystems() {
    NativeEngineHandle engineHandle{&engine};
    event = AudioEvent(engineHandle, bank);
    event.SetResourceProvider(provider);
    event.SetBusRouter([this](AudioHandle h, const std::string &busName) {
      Route(h, busName);
    });
    musicManager = std::make_unique<MusicManager>(engineHandle, bank);
    musicManager->SetResourceProvider(provider);
    musicManager->SetMixer(
        [this](AudioHandle h, const std::string &busName) {
          Route(h, busName);
        },
        [this](AudioHandle h, float gain) { SetHandleGain(h, gain); });
    hdrFilter = std::make_unique<HDRFilter>(&hdrMixer);
    ReserveEngineVoices();
    buses["Master"] = std::make_shared<Bus>("Master");
    buses["Master"]->Attach(engineHandle, nullptr, reverbSend, &mixLoad);
    buses["SFX"] = std::make_shared<Bus>("SFX");
    buses["Music"] = std::make_shared<Bus>("Music");
    // Includes buses and reverbs created before (re-)initialization
    for (auto &[name, bus] : buses)
      if (name != "Master")
        AttachBus(*bus);
    for (auto &[_, reverb] : reverbBuses)
      if (!reverb->Init(engineHandle, reverbSend, buses["Master"].get()))
        ORPHEUS_WARN("Cannot restart reverb bus: " << reverb->GetName());
    hdrMixer.SetSampleRate(static_cast<float>(engine.getBackendSamplerate()));
    engine.setGlobalFilter(0, &loadBegin);
    engine.setGlobalFilter(1, hdrFilter.get()); // also meters the loudness
    engine.setGlobalFilter(7, &loadEnd);
  }

  // `device`: false when the caller pulls the audio itself
  Status FinishNativeInit(SoLoud::result r, bool device) {
    if (r != SoLoud::SO_NO_ERROR) {
      ORPHEUS_ERROR("SoLoud init failed with code: " << r);
      return Error(ErrorCode::EngineInitFailed,
                   "SoLoud init failed with code: " + std::to_string(r));
    }
    InitSubsystems();
    engine.setGlobalFilter(6, device ? &deviceOrder : nullptr);
    ORPHEUS_INFO("Orpheus audio engine initialized");
    return Ok();
  }

  bool IsInitialized() const { return musicManager != nullptr; }

  void AttachBus(Bus &bus) {
    bus.Attach(GetEngineHandle(), buses["Master"], reverbSend);
  }

  // SoLoud mixes 16 voices by default, fewer than the pool allows, and drops
  // the rest. Buses, music, zones and direct sounds need voices as well.
  void ReserveEngineVoices() {
    constexpr uint32_t kOthers = 48, kEngineLimit = 255;
    engine.setMaxActiveVoiceCount(
        (std::min)((std::min)(voicePool.GetMaxVoices(), kEngineLimit) + kOthers,
                   kEngineLimit));
  }

  void Route(AudioHandle h, const std::string &busName) {
    auto it = buses.find(busName);
    if (it == buses.end()) {
      ORPHEUS_WARN("Bus not found: " << busName << "; using Master");
      it = buses.find("Master");
    }
    it->second->AddHandle(GetEngineHandle(), h);
  }

  void SetHandleGain(AudioHandle h, float gain) {
    for (auto &[_, bus] : buses)
      if (bus->SetHandleGain(h, gain))
        return;
  }

  // Silence voices that lost their real slot but still have a sound playing.
  // The position is kept, so that they can resume where they would be by then.
  void StopVirtualizedVoices() {
    for (size_t i = 0; i < voicePool.GetVoiceCount(); ++i) {
      Voice *voice = voicePool.GetVoiceAt(i);
      if (voice->IsVirtual() && voice->handle != 0) {
        if (engine.isValidVoiceHandle(voice->handle))
          voice->soundPosition = engine.getStreamPosition(voice->handle);
        engine.stop(voice->handle);
        voice->handle = 0;
      }
    }
  }

  static const std::string &SoundPath(const Voice &voice,
                                      const EventDescriptor &ed) {
    return voice.playlistIndex < static_cast<int>(voice.playlist.size())
               ? voice.playlist[voice.playlistIndex]
               : ed.path;
  }

  // Loads the sound the first time it is asked for a path.
  Result<double> SoundLength(const Voice &voice) {
    auto found = bank.FindEvent(voice.eventName);
    if (!found)
      return found.GetError();
    const auto &path = SoundPath(voice, found.Value());
    auto known = soundLengths.find(path);
    if (known == soundLengths.end()) {
      auto loaded = Detail::LoadSound(path, found.Value().stream, provider);
      if (!loaded)
        return loaded.GetError();
      known = soundLengths.emplace(path, loaded.Value().length).first;
    }
    return known->second;
  }

  // Move a silent voice forward, as if it were still playing.
  void AdvanceVirtualVoice(Voice &voice, float dt) {
    auto length = SoundLength(voice);
    if (!length) {
      ORPHEUS_WARN(length.GetError().What());
      voicePool.StopVoice(&voice);
      return;
    }
    voice.soundPosition += static_cast<double>(dt) * voice.basePitch;
    if (voice.soundPosition >= length.Value())
      FinishSound(voice);
  }

  // The current sound is over: queue the next one or free the voice.
  void FinishSound(Voice &voice) {
    voice.handle = 0;
    voice.soundPosition = 0.0;
    voice.soundStarted = false;

    bool playNext = voice.loopPlaylist;
    if (!voice.playlist.empty()) {
      if (voice.playlistMode == PlaylistMode::Random) {
        ChooseRandomSound(voice);
      } else if (voice.playlistMode == PlaylistMode::Single) {
        playNext = false;
      } else if (++voice.playlistIndex <
                 static_cast<int>(voice.playlist.size())) {
        playNext = true;
      } else {
        voice.playlistIndex = 0;
      }
    }

    if (!playNext) {
      voicePool.StopVoice(&voice);
    } else if (voice.interval > 0.0f) {
      voice.delayTimer = voice.interval;
      voice.isWaitingForDelay = true;
    }
    // Without an interval the next Update() starts the sound.
  }

  static void ChooseRandomSound(Voice &voice) {
    std::uniform_int_distribution<size_t> dist(0, voice.playlist.size() - 1);
    voice.playlistIndex = static_cast<int>(dist(s_RandomEngine));
  }

  static void FireMarkers(Voice &voice) {
    for (auto &marker : voice.markers) {
      if (!marker.triggered && voice.soundPosition >= marker.time) {
        marker.triggered = true;
        if (marker.callback)
          marker.callback();
      }
    }
  }

  // The last active listener wins, matching Update().
  Listener GetListener() const {
    Listener listener;
    for (const auto &[_, l] : listeners)
      if (l.active)
        listener = l;
    return listener;
  }

  // -1 (left) to 1 (right) from where the listener is facing.
  static float ComputePan(const Voice &voice, const Listener &l) {
    return ComputeDirection(voice, l).x;
  }

  // x: left to right, y: front to back, z: down to up; each -1 to 1.
  static Vector3 ComputeDirection(const Voice &voice, const Listener &l) {
    if (!voice.spatial)
      return {0, 0, 0};
    const AcousticVector toVoice{voice.position.x - l.posX,
                                 voice.position.y - l.posY,
                                 voice.position.z - l.posZ};
    const AcousticVector right =
        AcousticVector{l.forwardY * l.upZ - l.forwardZ * l.upY,
                       l.forwardZ * l.upX - l.forwardX * l.upZ,
                       l.forwardX * l.upY - l.forwardY * l.upX}
            .Normalized();
    // Within one unit, blend to the center: a sound that passes through the
    // listener should not jump from one ear to the other.
    const float scale = 1.0f / (std::max)(1.0f, toVoice.Length());
    const auto along = [&](const AcousticVector &axis) {
      return std::clamp(toVoice.Dot(axis) * scale, -1.0f, 1.0f);
    };
    return {along(right),
            -along(AcousticVector{l.forwardX, l.forwardY, l.forwardZ}
                       .Normalized()),
            along(AcousticVector{l.upX, l.upY, l.upZ}.Normalized())};
  }

  SpeakerLayout Layout() {
    return GetLayoutFromChannels(static_cast<int>(engine.getBackendChannels()));
  }

  // Speakers of a sound before the user's own settings.
  SpeakerGains AutomaticSpeakers(AudioHandle handle, const Vector3 &direction,
                                 bool spatial) {
    const auto channels = engine.getBackendChannels();
    const auto source = Detail::SourceChannels(engine, handle);
    if (spatial && source <= 2 && channels > 2)
      return SurroundPanner::CalculateGains(direction.x, direction.y,
                                            direction.z, Layout());
    // SoLoud's own pan law. Mono output has no sides to pan to.
    const float pan = channels == 1 ? 0.0f : direction.x;
    const float angle = (pan + 1.0f) * 0.78539816f;
    return Detail::FrontSpeakers(source, channels, std::cos(angle),
                                 std::sin(angle));
  }

  void ApplySpeakers(AudioHandle handle, const VoiceSpeakers &chosen,
                     const Vector3 &direction, bool spatial) {
    SpeakerGains speakers = chosen.custom
                                ? chosen.gains
                                : AutomaticSpeakers(handle, direction, spatial);
    if (engine.getBackendChannels() >= 6) {
      SurroundPanner::ApplyCenterBias(speakers, chosen.centerBias);
      if (chosen.lfe >= 0.0f)
        LFERouter::ApplyLFE(speakers, chosen.lfe, Layout());
    }
    Detail::SetSpeakers(engine, handle, speakers);
  }

  // `handle` is a voice ID, or a handle from PlayEventDirect().
  template <typename F> void ChangeSpeakers(AudioHandle handle, F &&change) {
    for (size_t i = 0; i < voicePool.GetVoiceCount(); ++i) {
      Voice *voice = voicePool.GetVoiceAt(i);
      if (voice->IsStopped() || voice->id != handle)
        continue;
      change(voice->speakers);
      if (voice->handle != 0)
        ApplySpeakers(voice->handle, voice->speakers,
                      ComputeDirection(*voice, GetListener()), voice->spatial);
      return;
    }
    if (!IsInitialized() || !engine.isValidVoiceHandle(handle))
      return;
    auto &speakers = directSpeakers[handle];
    change(speakers);
    ApplySpeakers(handle, speakers, {0, 0, 0}, false);
  }

  // Volume and tone of a voice from the paths that reach the listener.
  // Tracing happens 10 times a second per voice; the result is smoothed.
  void UpdateRayTracing(Voice &voice, const Listener &l, float dt) {
    constexpr float kInterval = 0.1f, kOpenFreq = 22000.0f;
    const bool active =
        voice.spatial && rayTracer.IsEnabled() && rayTracer.HasGeometry();
    const bool first = voice.timeSinceRayTrace > 1e8f;
    voice.timeSinceRayTrace += dt;
    if (!active) {
      voice.targetRayGain = 1.0f;
      voice.targetRayLowPassFreq = kOpenFreq;
    } else if (voice.timeSinceRayTrace >= kInterval) {
      voice.timeSinceRayTrace = 0.0f;
      const auto result = rayTracer.Trace(
          {voice.position.x, voice.position.y, voice.position.z},
          {l.posX, l.posY, l.posZ});
      voice.targetRayGain = 1.0f;
      voice.targetRayLowPassFreq = kOpenFreq;
      if (!result.hasDirectPath) {
        // The event's own curve handles distance, so take only the loss
        // compared with an unobstructed path of the same length.
        const auto effect = PropagationEffect::FromResult(result);
        const float d = result.directDistance;
        voice.targetRayGain =
            (std::min)(1.0f, effect.volume * (1.0f + d * d * 0.01f));
        voice.targetRayLowPassFreq = effect.lowPassCutoff;
      }
    }
    const float blend = first ? 1.0f : 1.0f - std::exp(-dt / kInterval);
    voice.rayGain += blend * (voice.targetRayGain - voice.rayGain);
    voice.rayLowPassFreq +=
        blend * (voice.targetRayLowPassFreq - voice.rayLowPassFreq);
  }

  // Single place where a voice's gain, tone, pan and pitch are applied.
  void ApplyVoiceMix(const Voice &voice, const Listener &listener) {
    const float gain =
        voice.GetDistanceGain({listener.posX, listener.posY, listener.posZ}) *
        voice.occlusionVolume * voice.rayGain;
    // Before the gain: SoLoud skips the volume ramp only for paused voices
    // whose volume is set, so a new sound starts at the right pan.
    if (engine.getBackendChannels() == 2 && !voice.speakers.custom)
      engine.setPan(voice.handle, ComputePan(voice, listener));
    else
      ApplySpeakers(voice.handle, voice.speakers,
                    ComputeDirection(voice, listener), voice.spatial);
    for (auto &[_, bus] : buses) {
      if (bus->SetHandleGain(voice.handle, gain)) {
        bus->SetHandleReverb(voice.handle, voice.spatial);
        break;
      }
    }
    if (voice.spatial)
      engine.setFilterParameter(
          voice.handle, 0, SoLoud::BiquadResonantFilter::FREQUENCY,
          (std::min)(voice.currentLowPassFreq, voice.rayLowPassFreq));
    engine.setRelativePlaySpeed(voice.handle,
                                voice.basePitch * voice.dopplerPitch);
  }

  // Start the voice's current sound, fully mixed before it becomes audible.
  // A voice that was virtual picks up where the sound would be by now.
  Status StartVoice(Voice &voice, const Listener &listener) {
    auto found = bank.FindEvent(voice.eventName);
    if (!found)
      return found.GetError();
    auto ed = found.Value();
    if (voice.soundStarted) { // keep the volume and pitch chosen at first
      ed.volumeMin = ed.volumeMax = voice.volume;
      ed.pitchMin = ed.pitchMax = voice.basePitch;
    }
    auto played = event.TryPlayFromEvent(SoundPath(voice, ed), ed, true);
    if (!played)
      return played.GetError();
    voice.handle = played.Value();
    voice.volume = engine.getVolume(voice.handle);
    voice.basePitch = engine.getRelativePlaySpeed(voice.handle);
    voice.soundStarted = true;
    if (voice.soundPosition > 0.0) {
      engine.setRelativePlaySpeed(voice.handle, 1.0f); // seek() scales by it
      engine.seek(voice.handle, voice.soundPosition);
    }
    UpdateRayTracing(voice, listener, 0.0f);
    ApplyVoiceMix(voice, listener);
    engine.setPause(voice.handle, false);
    return Ok();
  }

  ~Impl() { Shutdown(); }

  void Shutdown() {
    engine.stopAll();
    event.StopAll();
    if (musicManager)
      musicManager->Stop(0);
    // Buses and reverbs handed out to the user may outlive the engine.
    for (auto &[_, reverb] : reverbBuses)
      reverb->Shutdown();
    for (auto &[_, bus] : buses)
      bus->Detach();
    engine.deinit();
  }
};

// =============================================================================
// AudioManager - Public API Implementation
// =============================================================================

AudioManager::AudioManager() : pImpl(std::make_unique<Impl>()) {}

AudioManager::~AudioManager() { Shutdown(); }

AudioManager::AudioManager(AudioManager &&) noexcept = default;
AudioManager &AudioManager::operator=(AudioManager &&) noexcept = default;

Status AudioManager::Init(SpeakerLayout layout) {
  ORPHEUS_DEBUG("Initializing SoLoud engine");

#ifdef __EMSCRIPTEN__
  if (layout != SpeakerLayout::Stereo)
    ORPHEUS_WARN("Only stereo output is supported on the web");

  // ── Web: use the custom AudioWorklet backend (async) ─────────────────────
  //
  // SoLoud requires postinit_internal() to be called BEFORE buses are played
  // into the engine (it sizes mVoice, mScratch etc.).  We call it here with
  // the standard WebAudio parameters (44100 / 128-sample quantum) so that
  // CreateBus() gets valid voice handles.  The audio thread will call
  // postinit_internal() again once the real AudioContext sample rate is known
  // — at that point no voices are active so it's safe to re-init.
  {
    constexpr unsigned int kWebAudioQuantum = 128;
    pImpl->engine.postinit_internal(44100, kWebAudioQuantum, 0, 2);
  }
  // Soloud::init() is skipped here, and it is the only place SoLoud creates
  // the mutex that keeps engine calls and the AudioWorklet's mixing apart.
  // Emscripten busy-waits for a contended lock on the main thread and in
  // audio worklets, so a pthread mutex works on both sides. Soloud::deinit()
  // frees it.
  if (!pImpl->engine.mAudioThreadMutex)
    pImpl->engine.mAudioThreadMutex = SoLoud::Thread::createMutex();

  namespace em = SoLoud; // alias for readability below

  // InitSubsystems and buses can now run safely (mVoice is sized).
  pImpl->InitSubsystems();

  // Kick off async AudioWorklet chain.
  // The backend signals completion by writing to the shared g_initialized
  // atomic (orpheus_mark_ready / orpheus_mark_failed).
  SoLoud::result r = SoLoud::emscripten_audioworklet_init_async(
      &pImpl->engine,
      0,     // flags
      44100, // preferred sample rate (context may override)
      128,   // buffer size
      2);    // stereo

  if (r != SoLoud::SO_NO_ERROR) {
    return Error(ErrorCode::EngineInitFailed,
                 "AudioWorklet async init failed: " + std::to_string(r));
  }

  ORPHEUS_INFO("Orpheus async web init started (AudioWorklet)");
  return Ok();

#else
  // ── Native: synchronous init via default SoLoud backend ──────────────────
  // Only miniaudio opens other layouts, and it would play the rear pair of a
  // quad layout from a center and a rear center speaker.
  if (layout != SpeakerLayout::Stereo) {
    SoLoud::result r = SoLoud::NOT_IMPLEMENTED;
    if (layout != SpeakerLayout::Quad)
      r = pImpl->engine.init(SoLoud::Soloud::CLIP_ROUNDOFF,
                             SoLoud::Soloud::MINIAUDIO, SoLoud::Soloud::AUTO,
                             SoLoud::Soloud::AUTO, GetChannelCount(layout));
    if (r == SoLoud::SO_NO_ERROR)
      return pImpl->FinishNativeInit(r, true);
    ORPHEUS_WARN("Cannot open " << GetChannelCount(layout)
                                << " output channels; using stereo");
  }
#ifdef __APPLE__
  // Prefer the system's own backend for stereo
  if (pImpl->engine.init(SoLoud::Soloud::CLIP_ROUNDOFF,
                         SoLoud::Soloud::COREAUDIO) == SoLoud::SO_NO_ERROR)
    return pImpl->FinishNativeInit(SoLoud::SO_NO_ERROR, true);
#endif
  return pImpl->FinishNativeInit(pImpl->engine.init(), true);
#endif
}

Status AudioManager::InitHeadless(uint32_t sampleRate, uint32_t bufferSize,
                                  SpeakerLayout layout) {
  return pImpl->FinishNativeInit(
      pImpl->engine.init(SoLoud::Soloud::CLIP_ROUNDOFF,
                         SoLoud::Soloud::NULLDRIVER, sampleRate, bufferSize,
                         GetChannelCount(layout)),
      false);
}

void AudioManager::Shutdown() {
  if (pImpl)
    pImpl->Shutdown();
}

void AudioManager::Update(float dt) {
  if (!pImpl->IsInitialized())
    return; // Init() has not succeeded yet

  // Get first listener position for voice pool and zones
  Vector3 listenerPos{0, 0, 0};
  for (auto &[id, listener] : pImpl->listeners) {
    if (!listener.active)
      continue;
    listenerPos = {listener.posX, listener.posY, listener.posZ};
    pImpl->engine.set3dListenerParameters(
        listener.posX, listener.posY, listener.posZ, listener.velX,
        listener.velY, listener.velZ, listener.forwardX, listener.forwardY,
        listener.forwardZ, listener.upX, listener.upY, listener.upZ);
    // Update zones with optional crossfading
    if (pImpl->zoneCrossfadeEnabled) {
      // Collect volumes for all zones
      std::vector<std::pair<AudioZone *, float>> activeZones;
      float totalVolume = 0.0f;

      for (auto &zone : pImpl->zones) {
        float vol = zone->GetComputedVolume(listenerPos);
        if (vol > 0.0f) {
          activeZones.push_back({zone.get(), vol});
          totalVolume += vol;
        }
      }

      // Normalize if total exceeds 1.0
      float normalizer = (totalVolume > 1.0f) ? 1.0f / totalVolume : 1.0f;

      // Apply normalized volumes
      for (auto &[zone, vol] : activeZones) {
        zone->EnsurePlaying();
        zone->ApplyVolume(vol * normalizer);
      }

      // Stop zones that are no longer active
      for (auto &zone : pImpl->zones) {
        float vol = zone->GetComputedVolume(listenerPos);
        if (vol <= 0.0f) {
          zone->StopPlaying();
        }
      }
    } else {
      // Original behavior: independent zone volumes
      for (auto &zone : pImpl->zones) {
        zone->Update(listenerPos);
      }
    }
  }

  const Listener activeListener = pImpl->GetListener();

  // Update voice pool (virtualization/promotion)
  pImpl->voicePool.Update(dt, listenerPos);

  // Process voice state changes
  for (size_t i = 0; i < pImpl->voicePool.GetVoiceCount(); ++i) {
    Voice *voice = pImpl->voicePool.GetVoiceAt(i);
    if (!voice || voice->IsStopped())
      continue;

    // Handle delay timer
    if (voice->isWaitingForDelay) {
      voice->delayTimer -= dt;
      if (voice->delayTimer <= 0.0f) {
        voice->isWaitingForDelay = false;
      } else {
        continue; // Still waiting
      }
    }

    // Out of earshot: free the slot, but keep track of the sound
    if (voice->IsReal() && voice->handle != 0 && voice->spatial &&
        voice->audibility <= 0.001f) {
      pImpl->voicePool.MakeVirtual(voice);
      pImpl->StopVirtualizedVoices();
    }

    if (voice->IsVirtual()) {
      pImpl->AdvanceVirtualVoice(*voice, dt);
      if (voice->IsVirtual())
        Impl::FireMarkers(*voice);
      continue;
    }

    // Handle voices that need to start playing
    if (voice->handle == 0) {
      auto started = pImpl->StartVoice(*voice, activeListener);
      if (!started) {
        // Do not retry a missing/corrupt deferred resource every update.
        ORPHEUS_WARN(started.GetError().What());
        pImpl->voicePool.StopVoice(voice);
        continue;
      }
    } else if (!pImpl->engine.isValidVoiceHandle(voice->handle)) {
      pImpl->FinishSound(*voice);
      continue;
    }

    if (voice->spatial) {
      pImpl->occlusionProcessor.Update(*voice, listenerPos, dt);
      pImpl->UpdateRayTracing(*voice, activeListener, dt);
    }

    // Calculate Doppler effect
    voice->dopplerPitch = 1.0f;
    if (pImpl->dopplerEnabled && voice->spatial) {
      // Calculate direction from listener to source
      float dx = voice->position.x - listenerPos.x;
      float dy = voice->position.y - listenerPos.y;
      float dz = voice->position.z - listenerPos.z;
      float dist = std::sqrt(dx * dx + dy * dy + dz * dz);

      if (dist > 0.001f) {
        // Relative velocity along it (positive = receding)
        float relativeVel =
            ((voice->velocity.x - activeListener.velX) * dx +
             (voice->velocity.y - activeListener.velY) * dy +
             (voice->velocity.z - activeListener.velZ) * dz) /
            dist * pImpl->dopplerFactor;

        // Doppler formula: pitch = speedOfSound / (speedOfSound + relVel),
        // clamped to a reasonable range
        float pitch = pImpl->speedOfSound /
                      (std::max)(1.0f, pImpl->speedOfSound + relativeVel);
        voice->dopplerPitch = std::clamp(pitch, 0.5f, 2.0f);
      }
    }

    pImpl->ApplyVoiceMix(*voice, activeListener);

    voice->soundPosition = pImpl->engine.getStreamPosition(voice->handle);
    Impl::FireMarkers(*voice);
  }

  // Update mix zones and apply highest priority active snapshot
  UpdateMixZones(listenerPos);

  // Update reverb zones (calculate zone influence on reverb buses)
  UpdateReverbZones(listenerPos);

  // Update ducking (sidechaining)
  pImpl->ducker.Update(dt, pImpl->buses, [this](const std::string &busName) {
    auto it = pImpl->buses.find(busName);
    return it != pImpl->buses.end() && it->second->HasActiveHandles();
  });

  // Update interactive music
  pImpl->musicManager->Update(dt);
  pImpl->event.Update();
  for (auto it = pImpl->directSpeakers.begin();
       it != pImpl->directSpeakers.end();)
    it = pImpl->engine.isValidVoiceHandle(it->first)
             ? std::next(it)
             : pImpl->directSpeakers.erase(it);

  // Last, so this frame's zone, snapshot, duck and voice changes all apply.
  for (auto &[_, bus] : pImpl->buses)
    bus->Update(dt);

  pImpl->engine.update3dAudio();
}

Result<VoiceID> AudioManager::PlayEvent(const std::string &name) {
  return PlayVoice(name, {0, 0, 0}, false);
}

Result<VoiceID> AudioManager::PlayEvent(const std::string &name,
                                        Vector3 position) {
  return PlayVoice(name, position, true);
}

Result<VoiceID> AudioManager::PlayVoice(const std::string &name,
                                        const Vector3 &position, bool spatial) {
  auto eventResult = pImpl->bank.FindEvent(name);
  if (eventResult.IsError()) {
    return eventResult.GetError();
  }
  const auto &ed = eventResult.Value();

  // Create distance settings from event descriptor
  DistanceSettings distSettings;
  distSettings.maxDistance = ed.maxDistance;

  // Allocate voice in pool
  Voice *voice =
      pImpl->voicePool.AllocateVoice(name, ed.priority, position, distSettings);
  if (!voice) {
    return Error(ErrorCode::VoiceAllocationFailed, "Failed to allocate voice");
  }

  voice->spatial = spatial;
  voice->volume = ed.volumeMin;
  voice->interval = ed.interval;
  voice->loopPlaylist = ed.loopPlaylist;
  voice->playlist = ed.sounds;
  voice->playlistMode = ed.playlistMode;

  if (!voice->playlist.empty()) {
    if (voice->playlistMode == PlaylistMode::Shuffle)
      std::shuffle(voice->playlist.begin(), voice->playlist.end(),
                   s_RandomEngine);
    else if (voice->playlistMode == PlaylistMode::Random)
      Impl::ChooseRandomSound(*voice);
  }

  // Handle Initial Delay
  if (ed.startDelay > 0.0f) {
    voice->isWaitingForDelay = true;
    voice->delayTimer = ed.startDelay;
    // Do NOT play yet. The Update loop will handle it.
  } else {
    // Immediate playback. Decides who may steal a slot, so it must be current.
    const Listener listener = pImpl->GetListener();
    voice->UpdateAudibility({listener.posX, listener.posY, listener.posZ});
    if (pImpl->voicePool.MakeReal(voice)) {
      pImpl->StopVirtualizedVoices(); // MakeReal may have stolen a slot
      auto started = pImpl->StartVoice(*voice, listener);
      if (!started) {
        pImpl->voicePool.StopVoice(voice);
        return started.GetError();
      }
    }
  }

  return voice->id;
}

Result<AudioHandle> AudioManager::PlayEventDirect(const std::string &name) {
  return pImpl->event.TryPlay(name);
}

void AudioManager::SetResourceProvider(ResourceProvider provider) {
  pImpl->provider = std::move(provider);
  pImpl->soundLengths.clear();
  pImpl->bank.SetResourceProvider(pImpl->provider);
  pImpl->event.SetResourceProvider(pImpl->provider);
  if (pImpl->musicManager) pImpl->musicManager->SetResourceProvider(pImpl->provider);
}

Status AudioManager::LoadEventsFromJson(const std::string& text) {
  return pImpl->bank.LoadFromJson(text);
}

void AudioManager::RegisterEvent(const EventDescriptor &ed) {
  pImpl->bank.RegisterEvent(ed);
}

Status AudioManager::RegisterEvent(const std::string &jsonString) {
  return pImpl->bank.RegisterEventFromJson(jsonString);
}

Status AudioManager::LoadEventsFromFile(const std::string &jsonPath) {
  return pImpl->bank.LoadFromJsonFile(jsonPath);
}

void AudioManager::SetGlobalParameter(const std::string &name, float value) {
  std::lock_guard<std::mutex> lock(pImpl->paramMutex);
  pImpl->parameters[name].Set(value);
}

Parameter *AudioManager::GetParam(const std::string &name) {
  std::lock_guard<std::mutex> lock(pImpl->paramMutex);
  return &pImpl->parameters[name];
}

void AudioManager::AddAudioZone(const std::string &eventName,
                                const Vector3 &pos, float inner, float outer) {
  pImpl->zones.emplace_back(std::make_shared<AudioZone>(
      eventName, pos, inner, outer,
      [this](const std::string &name) {
        auto result = this->PlayEventDirect(name);
        return result.ValueOr(0);
      },
      [this](AudioHandle h, float v) { pImpl->SetHandleGain(h, v); },
      [this](AudioHandle h) { pImpl->engine.stop(h); },
      [this](AudioHandle h) { return pImpl->engine.isValidVoiceHandle(h); }));
}

void AudioManager::AddAudioZone(const std::string &eventName,
                                const Vector3 &pos, float inner, float outer,
                                const std::string &snapshotName, float fadeIn,
                                float fadeOut) {
  pImpl->zones.emplace_back(std::make_shared<AudioZone>(
      eventName, pos, inner, outer,
      [this](const std::string &name) {
        auto result = this->PlayEventDirect(name);
        return result.ValueOr(0);
      },
      [this](AudioHandle h, float v) { pImpl->SetHandleGain(h, v); },
      [this](AudioHandle h) { pImpl->engine.stop(h); },
      [this](AudioHandle h) { return pImpl->engine.isValidVoiceHandle(h); },
      snapshotName,
      [this](const std::string &snap, float fade) {
        this->ApplySnapshot(snap, fade);
      },
      [this](float fade) { this->ResetBusVolumes(fade); }, fadeIn, fadeOut));
}

void AudioManager::AddBoxZone(const std::string &eventName, const Vector3 &min,
                              const Vector3 &max, float fadeDistance) {
  const Vector3 lo{(std::min)(min.x, max.x), (std::min)(min.y, max.y),
                   (std::min)(min.z, max.z)};
  const Vector3 hi{(std::max)(min.x, max.x), (std::max)(min.y, max.y),
                   (std::max)(min.z, max.z)};
  const Vector3 center{(lo.x + hi.x) / 2.0f, (lo.y + hi.y) / 2.0f,
                       (lo.z + hi.z) / 2.0f};
  AddAudioZone(eventName, center, 0.0f, 0.0f);
  pImpl->zones.back()->SetShape(
      std::make_shared<BoxShape>(lo, hi, fadeDistance));
}

void AudioManager::AddPolygonZone(const std::string &eventName,
                                  const std::vector<Vector2> &points,
                                  float minY, float maxY, float fadeDistance) {
  if (points.size() < 3) {
    ORPHEUS_WARN("Polygon zone needs at least 3 points: " << eventName);
    return;
  }
  // The centroid is the zone's position; Vector2.y is the world z-axis.
  Vector3 center{0.0f, (minY + maxY) / 2.0f, 0.0f};
  for (const auto &p : points) {
    center.x += p.x / static_cast<float>(points.size());
    center.z += p.y / static_cast<float>(points.size());
  }
  AddAudioZone(eventName, center, 0.0f, 0.0f);
  pImpl->zones.back()->SetShape(std::make_shared<PolygonShape>(
      points, (std::min)(minY, maxY), (std::max)(minY, maxY), fadeDistance));
}

ListenerID AudioManager::CreateListener() {
  ListenerID id = pImpl->nextListenerID++;
  pImpl->listeners[id] = Listener{id};
  return id;
}

void AudioManager::DestroyListener(ListenerID id) {
  pImpl->listeners.erase(id);
}

void AudioManager::SetListenerPosition(ListenerID id, const Vector3 &pos) {
  if (auto it = pImpl->listeners.find(id); it != pImpl->listeners.end()) {
    it->second.posX = pos.x;
    it->second.posY = pos.y;
    it->second.posZ = pos.z;
  }
}

void AudioManager::SetListenerPosition(ListenerID id, float x, float y,
                                       float z) {
  if (auto it = pImpl->listeners.find(id); it != pImpl->listeners.end()) {
    it->second.posX = x;
    it->second.posY = y;
    it->second.posZ = z;
  }
}

void AudioManager::SetListenerVelocity(ListenerID id, const Vector3 &vel) {
  if (auto it = pImpl->listeners.find(id); it != pImpl->listeners.end()) {
    it->second.velX = vel.x;
    it->second.velY = vel.y;
    it->second.velZ = vel.z;
  }
}

void AudioManager::SetListenerOrientation(ListenerID id, const Vector3 &forward,
                                          const Vector3 &up) {
  if (auto it = pImpl->listeners.find(id); it != pImpl->listeners.end()) {
    it->second.forwardX = forward.x;
    it->second.forwardY = forward.y;
    it->second.forwardZ = forward.z;
    it->second.upX = up.x;
    it->second.upY = up.y;
    it->second.upZ = up.z;
  }
}

void AudioManager::CreateBus(const std::string &name) {
  // Keep an existing bus: replacing it would orphan the sounds routed to it.
  if (pImpl->buses.count(name))
    return;
  auto bus = pImpl->buses[name] = std::make_shared<Bus>(name);
  if (pImpl->IsInitialized())
    pImpl->AttachBus(*bus);
}

Result<std::shared_ptr<Bus>> AudioManager::GetBus(const std::string &name) {
  auto it = pImpl->buses.find(name);
  if (it == pImpl->buses.end()) {
    return Error(ErrorCode::BusNotFound, "Bus not found: " + name);
  }
  return it->second;
}

void AudioManager::CreateSnapshot(const std::string &name) {
  pImpl->snapshots[name] = Snapshot();
}

void AudioManager::SetSnapshotBusVolume(const std::string &snap,
                                        const std::string &bus, float volume) {
  pImpl->snapshots[snap].SetBusState(bus, BusState{volume});
}

Status AudioManager::ApplySnapshot(const std::string &name, float fadeSeconds) {
  auto it = pImpl->snapshots.find(name);
  if (it == pImpl->snapshots.end()) {
    return Error(ErrorCode::SnapshotNotFound, "Snapshot not found: " + name);
  }
  const auto &states = it->second.GetStates();
  for (const auto &[busName, state] : states) {
    if (pImpl->buses.count(busName))
      pImpl->buses[busName]->SetTargetVolume(state.volume, fadeSeconds);
  }
  for (const auto &[reverbName, state] : it->second.GetReverbStates()) {
    auto reverb = pImpl->reverbBuses.find(reverbName);
    if (reverb == pImpl->reverbBuses.end())
      continue;
    reverb->second->SetWet(state.wet, fadeSeconds);
    reverb->second->SetRoomSize(state.roomSize, fadeSeconds);
    reverb->second->SetDamp(state.damp, fadeSeconds);
    reverb->second->SetWidth(state.width, fadeSeconds);
  }
  return Ok();
}

void AudioManager::ResetBusVolumes(float fadeSeconds) {
  for (auto &[name, bus] : pImpl->buses) {
    bus->SetTargetVolume(1.0f, fadeSeconds);
  }
}

void AudioManager::ResetEventVolume(const std::string &eventName,
                                    float fadeSeconds) {
  auto eventResult = pImpl->bank.FindEvent(eventName);
  if (eventResult) {
    const auto &ed = eventResult.Value();
    const std::string &busName = ed.bus.empty() ? "Master" : ed.bus;
    if (pImpl->buses.count(busName)) {
      pImpl->buses[busName]->SetTargetVolume(1.0f, fadeSeconds);
    }
  }
}

void AudioManager::SetMaxVoices(uint32_t maxReal) {
  pImpl->voicePool.SetMaxVoices(maxReal);
  if (pImpl->IsInitialized())
    pImpl->ReserveEngineVoices();
}

uint32_t AudioManager::GetMaxVoices() const {
  return pImpl->voicePool.GetMaxVoices();
}

void AudioManager::SetStealBehavior(StealBehavior behavior) {
  pImpl->voicePool.SetStealBehavior(behavior);
}

StealBehavior AudioManager::GetStealBehavior() const {
  return pImpl->voicePool.GetStealBehavior();
}

uint32_t AudioManager::GetActiveVoiceCount() const {
  return pImpl->voicePool.GetActiveVoiceCount();
}

uint32_t AudioManager::GetRealVoiceCount() const {
  return pImpl->voicePool.GetRealVoiceCount();
}

uint32_t AudioManager::GetVirtualVoiceCount() const {
  return pImpl->voicePool.GetVirtualVoiceCount();
}

void AudioManager::AddMixZone(const std::string &name,
                              const std::string &snapshotName,
                              const Vector3 &pos, float inner, float outer,
                              uint8_t priority, float fadeIn, float fadeOut) {
  pImpl->mixZones.emplace_back(std::make_shared<MixZone>(
      name, snapshotName, pos, inner, outer, priority, fadeIn, fadeOut));
}

void AudioManager::RemoveMixZone(const std::string &name) {
  pImpl->mixZones.erase(
      std::remove_if(pImpl->mixZones.begin(), pImpl->mixZones.end(),
                     [&name](const auto &z) { return z->GetName() == name; }),
      pImpl->mixZones.end());
}

void AudioManager::SetZoneEnterCallback(ZoneEnterCallback cb) {
  pImpl->zoneEnterCallback = cb;
}

void AudioManager::SetZoneExitCallback(ZoneExitCallback cb) {
  pImpl->zoneExitCallback = cb;
}

const std::string &AudioManager::GetActiveMixZone() const {
  return pImpl->activeMixZone;
}

NativeEngineHandle AudioManager::GetNativeEngine() {
  return pImpl->GetEngineHandle();
}

Status AudioManager::CreateReverbBus(const std::string &name, float roomSize,
                                     float damp, float wet, float width) {
  if (pImpl->reverbBuses.count(name) > 0) {
    return Error(ErrorCode::BusAlreadyExists,
                 "Reverb bus already exists: " + name);
  }

  auto reverbBus = std::make_shared<ReverbBus>(name);
  reverbBus->SetParams(wet, roomSize, damp, width);

  if (!pImpl->IsInitialized() ||
      !reverbBus->Init(pImpl->GetEngineHandle(), pImpl->reverbSend,
                       pImpl->buses["Master"].get())) {
    return Error(ErrorCode::ReverbBusInitFailed,
                 "Failed to initialize reverb bus: " + name);
  }

  pImpl->reverbBuses[name] = reverbBus;
  return Ok();
}

Status AudioManager::CreateReverbBus(const std::string &name,
                                     ReverbPreset preset) {
  if (pImpl->reverbBuses.count(name) > 0) {
    return Error(ErrorCode::BusAlreadyExists,
                 "Reverb bus already exists: " + name);
  }

  auto reverbBus = std::make_shared<ReverbBus>(name);
  reverbBus->ApplyPreset(preset);

  if (!pImpl->IsInitialized() ||
      !reverbBus->Init(pImpl->GetEngineHandle(), pImpl->reverbSend,
                       pImpl->buses["Master"].get())) {
    return Error(ErrorCode::ReverbBusInitFailed,
                 "Failed to initialize reverb bus: " + name);
  }

  pImpl->reverbBuses[name] = reverbBus;
  return Ok();
}

Result<std::shared_ptr<ReverbBus>>
AudioManager::GetReverbBus(const std::string &name) {
  auto it = pImpl->reverbBuses.find(name);
  if (it == pImpl->reverbBuses.end()) {
    return Error(ErrorCode::ReverbBusNotFound, "Reverb bus not found: " + name);
  }
  return it->second;
}

void AudioManager::SetReverbParams(const std::string &name, float wet,
                                   float roomSize, float damp, float fadeTime) {
  auto busResult = GetReverbBus(name);
  if (busResult) {
    auto &bus = busResult.Value();
    bus->SetWet(wet, fadeTime);
    bus->SetRoomSize(roomSize, fadeTime);
    bus->SetDamp(damp, fadeTime);
  }
}

void AudioManager::AddReverbZone(const std::string &name,
                                 const std::string &reverbBusName,
                                 const Vector3 &pos, float inner, float outer,
                                 uint8_t priority) {
  pImpl->zonedReverbs.insert(reverbBusName);
  pImpl->reverbZones.emplace_back(std::make_shared<ReverbZone>(
      name, reverbBusName, pos, inner, outer, priority));
}

void AudioManager::RemoveReverbZone(const std::string &name) {
  pImpl->reverbZones.erase(
      std::remove_if(pImpl->reverbZones.begin(), pImpl->reverbZones.end(),
                     [&name](const auto &z) { return z->GetName() == name; }),
      pImpl->reverbZones.end());
}

void AudioManager::SetSnapshotReverbParams(const std::string &snapshotName,
                                           const std::string &reverbBusName,
                                           float wet, float roomSize,
                                           float damp, float width) {
  pImpl->snapshots[snapshotName].SetReverbState(
      reverbBusName, ReverbBusState{wet, roomSize, damp, width});
}

std::vector<std::string> AudioManager::GetActiveReverbZones() const {
  std::vector<std::string> active;
  for (const auto &zone : pImpl->reverbZones) {
    if (zone->IsActive()) {
      active.push_back(zone->GetName());
    }
  }
  return active;
}

void AudioManager::SetOcclusionQueryCallback(OcclusionQueryCallback callback) {
  pImpl->occlusionProcessor.SetQueryCallback(std::move(callback));
}

void AudioManager::RegisterOcclusionMaterial(const OcclusionMaterial &mat) {
  pImpl->occlusionProcessor.RegisterMaterial(mat);
}

void AudioManager::SetOcclusionEnabled(bool enabled) {
  pImpl->occlusionProcessor.SetEnabled(enabled);
}

void AudioManager::SetOcclusionThreshold(float threshold) {
  pImpl->occlusionProcessor.SetOcclusionThreshold(threshold);
}

void AudioManager::SetOcclusionSmoothingTime(float seconds) {
  pImpl->occlusionProcessor.SetSmoothingTime(seconds);
}

void AudioManager::SetOcclusionUpdateRate(float hz) {
  pImpl->occlusionProcessor.SetUpdateRate(hz);
}

void AudioManager::SetOcclusionLowPassRange(float minFreq, float maxFreq) {
  pImpl->occlusionProcessor.SetLowPassRange(minFreq, maxFreq);
}

void AudioManager::SetOcclusionVolumeReduction(float maxReduction) {
  pImpl->occlusionProcessor.SetVolumeReduction(maxReduction);
}

bool AudioManager::IsOcclusionEnabled() const {
  return pImpl->occlusionProcessor.IsEnabled();
}

void AudioManager::AddDuckingRule(const std::string &targetBus,
                                  const std::string &sidechainBus,
                                  float duckLevel, float attackTime,
                                  float releaseTime, float holdTime) {
  DuckingRule rule;
  rule.targetBus = targetBus;
  rule.sidechainBus = sidechainBus;
  rule.duckLevel = duckLevel;
  rule.attackTime = attackTime;
  rule.releaseTime = releaseTime;
  rule.holdTime = holdTime;
  pImpl->ducker.AddRule(rule);
}

void AudioManager::RemoveDuckingRule(const std::string &targetBus,
                                     const std::string &sidechainBus) {
  pImpl->ducker.RemoveRule(targetBus, sidechainBus);
}

bool AudioManager::IsDucking(const std::string &targetBus) const {
  return pImpl->ducker.IsDucking(targetBus);
}

void AudioManager::UpdateMixZones(const Vector3 &listenerPos) {
  // Update all mix zones
  for (auto &zone : pImpl->mixZones) {
    zone->Update(listenerPos);
  }

  // Find highest priority active zone
  MixZone *bestZone = nullptr;
  for (auto &zone : pImpl->mixZones) {
    if (!zone->IsActive())
      continue;
    if (!bestZone || zone->GetPriority() > bestZone->GetPriority() ||
        (zone->GetPriority() == bestZone->GetPriority() &&
         zone->GetBlendFactor() > bestZone->GetBlendFactor())) {
      bestZone = zone.get();
    }
  }

  // Handle zone transitions
  std::string newActiveZone = bestZone ? bestZone->GetName() : "";
  if (newActiveZone != pImpl->activeMixZone) {
    // Exit previous zone
    if (!pImpl->activeMixZone.empty()) {
      if (pImpl->zoneExitCallback) {
        pImpl->zoneExitCallback(pImpl->activeMixZone);
      }
      // If exiting to no zone, reset volumes
      if (newActiveZone.empty()) {
        ResetBusVolumes(0.5f);
      }
    }
    // Enter new zone
    if (!newActiveZone.empty() && pImpl->zoneEnterCallback) {
      pImpl->zoneEnterCallback(newActiveZone);
    }
    pImpl->activeMixZone = newActiveZone;
  }

  // Apply snapshot with blend factor
  if (bestZone) {
    const float blend = bestZone->GetBlendFactor();
    auto snapshot = pImpl->snapshots.find(bestZone->GetSnapshotName());
    if (snapshot != pImpl->snapshots.end()) {
      for (const auto &[busName, state] : snapshot->second.GetStates()) {
        auto bus = pImpl->buses.find(busName);
        if (bus == pImpl->buses.end())
          continue;
        // Blend from the neutral mix (1.0, as restored on exit) to the snapshot.
        const float target = 1.0f + (state.volume - 1.0f) * blend;
        // Restarting an unchanged fade every frame would keep it from ending.
        if (std::abs(bus->second->GetTargetVolume() - target) > 0.0001f)
          bus->second->SetTargetVolume(target, bestZone->GetFadeInTime());
      }
    }
  }
}

void AudioManager::UpdateReverbZones(const Vector3 &listenerPos) {
  // Highest priority first
  std::map<uint8_t, std::vector<ReverbZone *>, std::greater<>> byPriority;
  for (auto &zone : pImpl->reverbZones) {
    zone->Update(listenerPos);
    byPriority[zone->GetPriority()].push_back(zone.get());
  }

  // Each priority leaves the lower ones only what it does not cover itself, so
  // walking into a more important zone crossfades to its reverb. Zones of equal
  // priority play together; on the same bus the strongest one counts.
  std::unordered_map<std::string, float> busInfluence;
  float remaining = 1.0f;
  for (const auto &[_, zones] : byPriority) {
    std::unordered_map<std::string, float> strongest;
    float covered = 0.0f;
    for (const ReverbZone *zone : zones) {
      float &influence = strongest[zone->GetReverbBusName()];
      influence = (std::max)(influence, zone->GetInfluence());
      covered = (std::max)(covered, influence);
    }
    for (const auto &[busName, influence] : strongest)
      busInfluence[busName] += influence * remaining;
    remaining *= 1.0f - covered;
  }

  // Buses without a zone stay at the level the user gave them
  for (auto &[busName, bus] : pImpl->reverbBuses) {
    if (pImpl->zonedReverbs.count(busName))
      bus->SetZoneInfluence(busInfluence[busName]);
  }
}

// =============================================================================
// Doppler API
// =============================================================================

void AudioManager::SetVoicePosition(VoiceID id, const Vector3 &position) {
  for (size_t i = 0; i < pImpl->voicePool.GetVoiceCount(); ++i) {
    Voice *voice = pImpl->voicePool.GetVoiceAt(i);
    if (voice && voice->id == id) {
      voice->position = position;
      voice->spatial = true;
      return;
    }
  }
}

void AudioManager::SetVoiceVelocity(VoiceID id, const Vector3 &velocity) {
  for (size_t i = 0; i < pImpl->voicePool.GetVoiceCount(); ++i) {
    Voice *voice = pImpl->voicePool.GetVoiceAt(i);
    if (voice && voice->id == id) {
      voice->velocity = velocity;
      return;
    }
  }
}

void AudioManager::SetDopplerEnabled(bool enabled) {
  pImpl->dopplerEnabled = enabled;
}

void AudioManager::SetSpeedOfSound(float speed) {
  pImpl->speedOfSound = std::max(1.0f, speed);
}

void AudioManager::SetDopplerFactor(float factor) {
  pImpl->dopplerFactor = std::max(0.0f, factor);
}

// =============================================================================
// Markers/Cues API
// =============================================================================

void AudioManager::AddMarker(VoiceID id, float time, const std::string &name,
                             std::function<void()> callback) {
  for (size_t i = 0; i < pImpl->voicePool.GetVoiceCount(); ++i) {
    Voice *voice = pImpl->voicePool.GetVoiceAt(i);
    if (voice && voice->id == id) {
      Marker marker;
      marker.time = time;
      marker.name = name;
      marker.callback = std::move(callback);
      voice->markers.push_back(marker);
      return;
    }
  }
}

void AudioManager::RemoveMarker(VoiceID id, const std::string &name) {
  for (size_t i = 0; i < pImpl->voicePool.GetVoiceCount(); ++i) {
    Voice *voice = pImpl->voicePool.GetVoiceAt(i);
    if (voice && voice->id == id) {
      voice->markers.erase(
          std::remove_if(voice->markers.begin(), voice->markers.end(),
                         [&name](const Marker &m) { return m.name == name; }),
          voice->markers.end());
      return;
    }
  }
}

void AudioManager::ClearMarkers(VoiceID id) {
  for (size_t i = 0; i < pImpl->voicePool.GetVoiceCount(); ++i) {
    Voice *voice = pImpl->voicePool.GetVoiceAt(i);
    if (voice && voice->id == id) {
      voice->markers.clear();
      return;
    }
  }
}

// =============================================================================
// Interactive Music API
// =============================================================================

MusicManager &AudioManager::GetMusicManager() { return *pImpl->musicManager; }

// =============================================================================
// RTPC Curves API
// =============================================================================

void AudioManager::BindRTPC(const std::string &paramName,
                            const RTPCCurve &curve,
                            std::function<void(float)> callback) {
  // Create binding
  auto binding = std::make_shared<RTPCBinding>();
  binding->parameterName = paramName;
  binding->curve = curve;
  binding->callback = std::move(callback);
  pImpl->rtpcBindings.push_back(binding);

  // Get or create parameter and bind to it
  Parameter *param = GetParam(paramName);
  if (param) {
    // Expires once UnbindRTPC drops the binding, turning this into a no-op.
    param->Bind([weak = std::weak_ptr<RTPCBinding>(binding)](float value) {
      auto b = weak.lock();
      if (b && b->callback)
        b->callback(b->curve.Evaluate(value));
    });
  }
}

void AudioManager::UnbindRTPC(const std::string &paramName) {
  pImpl->rtpcBindings.erase(
      std::remove_if(pImpl->rtpcBindings.begin(), pImpl->rtpcBindings.end(),
                     [&paramName](const auto &b) {
                       return b->parameterName == paramName;
                     }),
      pImpl->rtpcBindings.end());
}

// =============================================================================
// Profiler API
// =============================================================================

AudioStats AudioManager::GetStats() const {
  AudioStats stats;

  // Voice counts from VoicePool
  stats.activeVoices = pImpl->voicePool.GetRealVoiceCount();
  stats.virtualVoices = pImpl->voicePool.GetVirtualVoiceCount();
  stats.totalVoices = pImpl->voicePool.GetActiveVoiceCount();
  stats.maxVoices = pImpl->voicePool.GetMaxVoices();

  // Engine stats
  stats.sampleRate =
      static_cast<uint32_t>(pImpl->engine.getBackendSamplerate());
  stats.bufferSize =
      static_cast<uint32_t>(pImpl->engine.getBackendBufferSize());
  stats.channels = static_cast<uint32_t>(pImpl->engine.getBackendChannels());

  stats.cpuUsage = pImpl->mixLoad.GetPercent();

  // Decoded sounds and impulse responses
  stats.memoryUsed = pImpl->event.GetMemoryUsage();
  if (pImpl->musicManager)
    stats.memoryUsed += pImpl->musicManager->GetMemoryUsage();
  for (const auto &[_, reverb] : pImpl->convolutionReverbs)
    stats.memoryUsed += reverb->GetMemoryUsage();

  return stats;
}

// =============================================================================
// Zone Crossfading API
// =============================================================================

void AudioManager::SetZoneCrossfadeEnabled(bool enabled) {
  pImpl->zoneCrossfadeEnabled = enabled;
}

bool AudioManager::IsZoneCrossfadeEnabled() const {
  return pImpl->zoneCrossfadeEnabled;
}

// =============================================================================
// Dynamic Zones API
// =============================================================================

AudioZone *AudioManager::GetZone(const std::string &eventName) {
  for (auto &zone : pImpl->zones) {
    if (zone->GetEventName() == eventName) {
      return zone.get();
    }
  }
  return nullptr;
}

void AudioManager::SetZonePosition(const std::string &eventName,
                                   const Vector3 &pos) {
  if (AudioZone *zone = GetZone(eventName)) {
    zone->SetPosition(pos);
  }
}

void AudioManager::SetZoneRadii(const std::string &eventName, float inner,
                                float outer) {
  if (AudioZone *zone = GetZone(eventName)) {
    zone->SetRadii(inner, outer);
  }
}

// =============================================================================
// Bus Compressor API
// =============================================================================

void AudioManager::SetBusCompressor(const std::string &busName,
                                    const CompressorSettings &settings) {
  auto busResult = GetBus(busName);
  if (busResult) {
    busResult.Value()->SetCompressor(settings);
  }
}

void AudioManager::SetBusCompressorEnabled(const std::string &busName,
                                           bool enabled) {
  auto busResult = GetBus(busName);
  if (busResult) {
    busResult.Value()->SetCompressorEnabled(enabled);
  }
}

void AudioManager::SetBusLimiter(const std::string &busName,
                                 float thresholdDb) {
  auto busResult = GetBus(busName);
  if (busResult) {
    CompressorSettings settings;
    settings.threshold = thresholdDb;
    settings.limiterMode = true;
    settings.attackMs = 1.0f;   // Fast attack for limiting
    settings.releaseMs = 50.0f; // Moderate release
    busResult.Value()->SetCompressor(settings);
    busResult.Value()->SetCompressorEnabled(true);
  }
}

// =============================================================================
// Convolution Reverb API
// =============================================================================

bool AudioManager::CreateConvolutionReverb(const std::string &name,
                                           const std::string &irPath) {
  if (!pImpl->IsInitialized())
    return false; // the sample rate is not known yet
  auto loaded = Detail::LoadSound(irPath, false, pImpl->provider);
  if (!loaded) {
    ORPHEUS_WARN(loaded.GetError().What());
    return false;
  }
  const auto &wav = static_cast<SoLoud::Wav &>(*loaded.Value().source);
  auto reverb = std::make_unique<ConvolutionReverb>(
      static_cast<float>(pImpl->engine.getBackendSamplerate()));
  if (!reverb->SetImpulseResponse(wav.mData, wav.mSampleCount, wav.mChannels,
                                  wav.mBaseSamplerate))
    return false;

  // The audio thread uses the reverbs, so swap them while it is locked out.
  auto &slot = pImpl->convolutionReverbs[name];
  auto &playing = pImpl->reverbSend->convolutions;
  pImpl->engine.lockAudioMutex_internal();
  playing.erase(std::remove(playing.begin(), playing.end(), slot.get()),
                playing.end());
  playing.push_back(reverb.get());
  pImpl->engine.unlockAudioMutex_internal();
  slot = std::move(reverb);
  return true;
}

void AudioManager::SetConvolutionReverbWet(const std::string &name, float wet) {
  auto it = pImpl->convolutionReverbs.find(name);
  if (it != pImpl->convolutionReverbs.end()) {
    it->second->SetWet(wet);
  }
}

void AudioManager::SetConvolutionReverbEnabled(const std::string &name,
                                               bool enabled) {
  auto it = pImpl->convolutionReverbs.find(name);
  if (it != pImpl->convolutionReverbs.end()) {
    it->second->SetEnabled(enabled);
  }
}

ConvolutionReverb *AudioManager::GetConvolutionReverb(const std::string &name) {
  auto it = pImpl->convolutionReverbs.find(name);
  if (it != pImpl->convolutionReverbs.end()) {
    return it->second.get();
  }
  return nullptr;
}

// =============================================================================
// HDR Audio API
// =============================================================================

void AudioManager::SetTargetLoudness(float lufs) {
  pImpl->hdrMixer.SetTargetLoudness(lufs);
}

float AudioManager::GetTargetLoudness() const {
  return pImpl->hdrMixer.GetTargetLoudness();
}

void AudioManager::SetHDREnabled(bool enabled) {
  pImpl->hdrMixer.SetEnabled(enabled);
}

bool AudioManager::IsHDREnabled() const { return pImpl->hdrMixer.IsEnabled(); }

float AudioManager::GetMomentaryLUFS() const {
  return pImpl->hdrMixer.GetMomentaryLUFS();
}

float AudioManager::GetShortTermLUFS() const {
  return pImpl->hdrMixer.GetShortTermLUFS();
}

float AudioManager::GetTruePeakDB() const {
  return pImpl->hdrMixer.GetTruePeakDB();
}

// =============================================================================
// Surround Audio API
// =============================================================================

SpeakerLayout AudioManager::GetSpeakerLayout() const {
  return pImpl->Layout();
}

void AudioManager::SetVoiceSurroundGains(AudioHandle handle,
                                         const SpeakerGains &gains) {
  pImpl->ChangeSpeakers(handle, [&](VoiceSpeakers &speakers) {
    speakers.custom = true;
    speakers.gains = gains;
  });
}

void AudioManager::SetVoiceLFEGain(AudioHandle handle, float lfeGain) {
  pImpl->ChangeSpeakers(handle, [&](VoiceSpeakers &speakers) {
    speakers.lfe = std::clamp(lfeGain, 0.0f, 1.0f);
  });
}

void AudioManager::SetVoiceCenterBias(AudioHandle handle, float centerBias) {
  pImpl->ChangeSpeakers(handle, [&](VoiceSpeakers &speakers) {
    speakers.centerBias = std::clamp(centerBias, 0.0f, 1.0f);
  });
}

// =============================================================================
// Output and Sound Handles
// =============================================================================

void AudioManager::SetOutputVolume(float volume) {
  if (pImpl->IsInitialized() && std::isfinite(volume))
    pImpl->engine.setGlobalVolume(std::max(0.0f, volume));
}

float AudioManager::GetOutputVolume() const {
  return pImpl->IsInitialized() ? pImpl->engine.getGlobalVolume() : -1.0f;
}

BackendInfo AudioManager::GetBackendInfo() const {
  BackendInfo info;
  if (!pImpl->IsInitialized())
    return info;
  auto &engine = pImpl->engine;
  if (const char *name = engine.getBackendString())
    info.name = name;
  info.sampleRate = engine.getBackendSamplerate();
  info.channels = engine.getBackendChannels();
  return info;
}

uint32_t AudioManager::GetPlayingSoundCount() const {
  if (!pImpl->IsInitialized())
    return 0;
  // Buses and reverb inputs are protected voices; sounds never are.
  auto &engine = pImpl->engine;
  uint32_t count = 0;
  engine.lockAudioMutex_internal();
  for (unsigned int slot = 0; slot < engine.mHighestVoice; ++slot) {
    const auto *voice = engine.mVoice[slot];
    if (voice && !(voice->mFlags & SoLoud::AudioSourceInstance::PROTECTED))
      ++count;
  }
  engine.unlockAudioMutex_internal();
  return count;
}

bool AudioManager::IsSoundPlaying(AudioHandle handle) const {
  return pImpl->IsInitialized() && handle != 0 &&
         pImpl->engine.isValidVoiceHandle(handle);
}

void AudioManager::StopSound(AudioHandle handle) {
  if (IsSoundPlaying(handle))
    pImpl->engine.stop(handle);
}

void AudioManager::SetSoundVolume(AudioHandle handle, float volume) {
  if (IsSoundPlaying(handle) && std::isfinite(volume))
    pImpl->engine.setVolume(handle, std::max(0.0f, volume));
}

float AudioManager::GetSoundVolume(AudioHandle handle) const {
  return IsSoundPlaying(handle) ? pImpl->engine.getVolume(handle) : 0.0f;
}

void AudioManager::SetSoundPan(AudioHandle handle, float pan) {
  if (IsSoundPlaying(handle) && std::isfinite(pan))
    pImpl->engine.setPan(handle, std::clamp(pan, -1.0f, 1.0f));
}

void AudioManager::SetSoundLooping(AudioHandle handle, bool looping) {
  if (IsSoundPlaying(handle))
    pImpl->engine.setLooping(handle, looping);
}

Status AudioManager::CheckSound(const unsigned char *data, std::size_t size,
                                bool stream) {
  if (!data || size == 0)
    return Error(ErrorCode::InvalidFormat, "audio data is empty");
  if (size > std::numeric_limits<unsigned int>::max())
    return Error(ErrorCode::InvalidFormat, "audio data is too large");
  // Neither copies nor takes ownership; the data outlives the decoder.
  auto *bytes = const_cast<unsigned char *>(data);
  const auto length = static_cast<unsigned int>(size);
  SoLoud::result result;
  double seconds = 0;
  if (stream) {
    SoLoud::WavStream sound;
    result = sound.loadMem(bytes, length, false, false);
    seconds = result == SoLoud::SO_NO_ERROR ? sound.getLength() : 0;
  } else {
    SoLoud::Wav sound;
    result = sound.loadMem(bytes, length, false, false);
    seconds = result == SoLoud::SO_NO_ERROR ? sound.getLength() : 0;
  }
  if (result == SoLoud::FILE_LOAD_FAILED)
    return Error(ErrorCode::InvalidFormat,
                 "not a decodable WAV/OGG/MP3/FLAC file");
  if (result != SoLoud::SO_NO_ERROR)
    return Error(ErrorCode::InvalidFormat,
                 "decoding failed with code " + std::to_string(result));
  if (!std::isfinite(seconds) || seconds <= 0)
    return Error(ErrorCode::InvalidFormat, "decoded to zero or invalid length");
  return Ok();
}

// =============================================================================
// Ray-traced Acoustics API
// =============================================================================

void AudioManager::SetRayTracingEnabled(bool enabled) {
  pImpl->rayTracer.SetEnabled(enabled);
}

bool AudioManager::IsRayTracingEnabled() const {
  return pImpl->rayTracer.IsEnabled();
}

void AudioManager::SetRayCount(int count) {
  pImpl->rayTracer.SetRayCount(count);
}

void AudioManager::SetGeometryCallback(GeometryCallback callback) {
  pImpl->rayTracer.SetGeometryCallback(std::move(callback));
}

AcousticRayTracer &AudioManager::GetRayTracer() { return pImpl->rayTracer; }

// =============================================================================
// Audio Codec API
// =============================================================================

std::unique_ptr<AudioDecoder>
AudioManager::CreateDecoder(const std::string &path) {
  return DecoderFactory::CreateDecoder(path);
}

AudioCodec AudioManager::DetectCodec(const std::string &path) {
  return DecoderFactory::DetectCodec(path);
}

} // namespace Orpheus
