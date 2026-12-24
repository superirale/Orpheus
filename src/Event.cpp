#include "../include/Event.h"
#include "../include/Log.h"
#include "ResourceIO.h"
#include <algorithm>

#include <random>
#include <vector>

#include <soloud.h>
#include <soloud_biquadresonantfilter.h>
#include <soloud_wav.h>
#include <soloud_wavstream.h>

namespace Orpheus {

// Thread-local random engine for randomization
static thread_local std::mt19937 s_RandomEngine{std::random_device{}()};

static float RandomFloat(float min, float max) {
  if (min >= max) {
    return min;
  }
  std::uniform_real_distribution<float> dist(min, max);
  return dist(s_RandomEngine);
}

// PIMPL implementation struct
struct AudioEventImpl {
  SoLoud::Soloud *engine = nullptr;
  SoundBank *bank = nullptr;
  SoLoud::BiquadResonantFilter occlusionFilter;
  std::vector<Detail::PlayingSound> activeSounds;
  ResourceProvider provider;
  BusRouterCallback busRouter;

  AudioEventImpl(SoLoud::Soloud *eng, SoundBank &bk) : engine(eng), bank(&bk) {
    occlusionFilter.setParams(SoLoud::BiquadResonantFilter::LOWPASS, 22000.0f,
                              0.5f);
  }
};

AudioEvent::AudioEvent(NativeEngineHandle engine, SoundBank &bank)
    : m_Impl(std::make_unique<AudioEventImpl>(
          static_cast<SoLoud::Soloud *>(engine.ptr), bank)) {}

AudioEvent::~AudioEvent() { StopAll(); }

AudioEvent::AudioEvent(AudioEvent &&) noexcept = default;
AudioEvent &AudioEvent::operator=(AudioEvent &&) noexcept = default;

void AudioEvent::SetBusRouter(BusRouterCallback router) {
  m_Impl->busRouter = std::move(router);
}

void AudioEvent::SetResourceProvider(ResourceProvider provider) {
  m_Impl->provider = std::move(provider);
}

void AudioEvent::Update() {
  if (!m_Impl->engine)
    return;
  auto &sounds = m_Impl->activeSounds;
  sounds.erase(std::remove_if(sounds.begin(), sounds.end(),
                              [&](const auto &sound) {
                                return !m_Impl->engine->isValidVoiceHandle(
                                    sound.handle);
                              }),
               sounds.end());
}

void AudioEvent::StopAll() {
  if (!m_Impl)
    return;
  if (m_Impl->engine)
    for (auto &sound : m_Impl->activeSounds)
      m_Impl->engine->stop(sound.handle);
  m_Impl->activeSounds.clear();
}

Result<AudioHandle> AudioEvent::TryPlay(const std::string &name,
                                        const std::string &bus,
                                        bool startPaused) {
  auto event = m_Impl->bank->FindEvent(name);
  if (!event)
    return event.GetError();
  auto descriptor = event.Value();
  if (!bus.empty())
    descriptor.bus = bus;
  return TryPlayFromEvent(descriptor.path, descriptor, startPaused);
}

Result<AudioHandle> AudioEvent::TryPlayFromEvent(const std::string &path,
                                                 const EventDescriptor &ed,
                                                 bool startPaused) {
  if (!m_Impl->engine)
    return Error(ErrorCode::NotInitialized, "Audio engine is not initialized");
  Update();
  auto loaded = Detail::LoadSound(path, ed.stream, m_Impl->provider);
  if (!loaded)
    return loaded.GetError();
  auto sound = std::move(loaded.Value());
  sound.source->setFilter(0, &m_Impl->occlusionFilter);
  const auto handle = m_Impl->engine->play(*sound.source, -1.0f, 0.0f, true);
  if (!handle)
    return Error(ErrorCode::PlaybackFailed, "Cannot play audio '" + path + "'");
  m_Impl->engine->setVolume(handle, RandomFloat(ed.volumeMin, ed.volumeMax));
  m_Impl->engine->setRelativePlaySpeed(handle,
                                       RandomFloat(ed.pitchMin, ed.pitchMax));
  m_Impl->activeSounds.push_back({handle, std::move(sound)});
  if (m_Impl->busRouter)
    m_Impl->busRouter(handle, ed.bus.empty() ? "Master" : ed.bus);
  if (!startPaused)
    m_Impl->engine->setPause(handle, false);
  return handle;
}

AudioHandle AudioEvent::Play(const std::string &name, const std::string &bus) {
  auto result = TryPlay(name, bus);
  if (!result) {
    ORPHEUS_WARN(result.GetError().What());
    return 0;
  }
  return result.Value();
}
AudioHandle AudioEvent::PlayFromEvent(const std::string &path,
                                      const EventDescriptor &ed) {
  auto result = TryPlayFromEvent(path, ed);
  if (!result) {
    ORPHEUS_WARN(result.GetError().What());
    return 0;
  }
  return result.Value();
}

std::size_t AudioEvent::GetMemoryUsage() const {
  std::size_t bytes = 0;
  for (const auto &playing : m_Impl->activeSounds)
    bytes += playing.sound.bytes;
  return bytes;
}

NativeFilterHandle AudioEvent::GetOcclusionFilter() {
  return NativeFilterHandle{&m_Impl->occlusionFilter};
}

} // namespace Orpheus
