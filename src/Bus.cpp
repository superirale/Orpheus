#include "../include/Bus.h"

#include "BusFilters_Internal.h"
#include "MixLoad_Internal.h"

#include <soloud.h>
#include <soloud_bus.h>

#include <algorithm>
#include <vector>

namespace Orpheus {

// PIMPL implementation struct
struct BusImpl {
  struct RoutedHandle {
    SoLoud::handle handle;
    float sourceVolume;
    float gain;
    bool reverb;
  };

  std::shared_ptr<Bus> parent;
  std::shared_ptr<Detail::ReverbSend> send;
  Compressor compressor;

  // The filters must outlive the buses that use them, so they come first.
  Detail::TapFilter tap;
  Detail::ReturnFilter reverbReturn;
  Detail::CompressorFilter compressorFilter{&compressor};
  Detail::FaderFilter fader;
  std::unique_ptr<SoLoud::Bus> reverbInput; // plays into `bus`
  std::unique_ptr<SoLoud::Bus> bus;
  SoLoud::handle busHandle = 0;
  SoLoud::handle reverbInputHandle = 0;

  std::vector<RoutedHandle> handles;
  SoLoud::Soloud *engine = nullptr;
  float volume = 1.0f;
  float targetVolume = 1.0f;
  float startVolume = 1.0f;
  float fadeTime = 0.0f;
  float duckGain = 1.0f;

  BusImpl()
      : reverbInput(std::make_unique<SoLoud::Bus>()),
        bus(std::make_unique<SoLoud::Bus>()) {}

  RoutedHandle *Find(AudioHandle h) {
    for (auto &routed : handles)
      if (routed.handle == h)
        return &routed;
    return nullptr;
  }

  SoLoud::handle Play(SoLoud::Bus &native, SoLoud::Bus *into) {
    native.setChannels(engine->getBackendChannels());
    native.mBaseSamplerate = static_cast<float>(engine->getBackendSamplerate());
    const auto handle = engine->play(native, 1.0f, 0.0f, true);
    engine->setPanAbsolute(handle, 1, 1, 1, 1, 1, 1); // pass through unchanged
    engine->setVolume(handle, 1.0f);
    // Makes the bus look up its own handle. Destroying a bus that never did
    // would stop every voice playing directly on the engine, i.e. Master.
    native.annexSound(0);
    if (into)
      into->annexSound(handle);
    return handle;
  }

  // Also restarts the bus if something stopped every sound in the engine.
  void EnsurePlaying() {
    if (!engine || engine->isValidVoiceHandle(busHandle))
      return;
    if (parent)
      parent->m_Impl->EnsurePlaying();
    busHandle = Play(*bus, parent ? parent->m_Impl->bus.get() : nullptr);
    reverbInputHandle = send ? Play(*reverbInput, bus.get()) : 0;
    ApplyFader();
    engine->setPause(busHandle, false);
    if (reverbInputHandle)
      engine->setPause(reverbInputHandle, false);
  }

  void ApplyFader() {
    if (!engine)
      return;
    const float gain = volume * duckGain;
    engine->setFilterParameter(busHandle, Detail::kFaderSlot, 0, gain);
    // Reverb follows the bus volume. Master scales the reverbs themselves.
    if (reverbInputHandle)
      engine->setFilterParameter(reverbInputHandle, Detail::kSendSlot, 0,
                                 parent ? gain : 1.0f);
  }

  template <typename F> void Locked(F &&change) {
    if (engine)
      engine->lockAudioMutex_internal();
    change();
    if (engine)
      engine->unlockAudioMutex_internal();
  }
};

Bus::Bus(const std::string &name)
    : m_Impl(std::make_unique<BusImpl>()), m_Name(name) {}

Bus::~Bus() = default;

Bus::Bus(Bus &&) noexcept = default;
Bus &Bus::operator=(Bus &&) noexcept = default;

void Bus::Attach(NativeEngineHandle engine, std::shared_ptr<Bus> parent,
                 std::shared_ptr<Detail::ReverbSend> send,
                 Detail::MixLoad *load) {
  Detach();
  auto &impl = *m_Impl;
  if (load)
    impl.bus = std::make_unique<Detail::MeteredBus>(load);
  impl.engine = static_cast<SoLoud::Soloud *>(engine.ptr);
  impl.parent = std::move(parent);
  impl.send = std::move(send);
  impl.tap.send = impl.reverbReturn.send = impl.send.get();
  impl.reverbInput->setFilter(Detail::kSendSlot, &impl.tap);
  if (!impl.parent && impl.send)
    impl.bus->setFilter(Detail::kSendSlot, &impl.reverbReturn);
  impl.bus->setFilter(Detail::kCompressorSlot, &impl.compressorFilter);
  impl.bus->setFilter(Detail::kFaderSlot, &impl.fader);
  impl.EnsurePlaying();
}

void Bus::Detach() {
  auto &impl = *m_Impl;
  if (!impl.engine)
    return;
  impl.engine->stop(impl.busHandle);
  // Fresh native buses hold no reference to the engine or to old instances.
  impl.bus = std::make_unique<SoLoud::Bus>();
  impl.reverbInput = std::make_unique<SoLoud::Bus>();
  impl.busHandle = impl.reverbInputHandle = 0;
  impl.handles.clear();
  impl.engine = nullptr;
  impl.parent.reset();
  impl.send.reset();
}

void Bus::AddHandle(NativeEngineHandle engine, AudioHandle h) {
  if (!m_Impl->engine)
    Attach(engine);
  m_Impl->EnsurePlaying();
  const auto handle = static_cast<SoLoud::handle>(h);
  auto &soloud = *m_Impl->engine;
  if (const auto channels = soloud.getBackendChannels(); channels > 2)
    Detail::SetSpeakers(
        soloud, handle,
        Detail::FrontSpeakers(Detail::SourceChannels(soloud, handle), channels,
                              Detail::kHalfPower, Detail::kHalfPower));
  m_Impl->bus->annexSound(handle);
  m_Impl->handles.push_back({handle, soloud.getVolume(handle), 1.0f, false});
}

bool Bus::SetHandleGain(AudioHandle h, float gain) {
  auto *routed = m_Impl->Find(h);
  if (!routed)
    return false;
  routed->gain = gain;
  m_Impl->engine->setVolume(routed->handle, routed->sourceVolume * gain);
  return true;
}

void Bus::SetHandleReverb(AudioHandle h, bool enabled) {
  auto *routed = m_Impl->Find(h);
  if (!routed || routed->reverb == enabled || !m_Impl->reverbInputHandle)
    return;
  routed->reverb = enabled;
  (enabled ? m_Impl->reverbInput : m_Impl->bus)->annexSound(routed->handle);
}

bool Bus::HasActiveHandles() const {
  for (const auto &routed : m_Impl->handles) {
    if (m_Impl->engine->isValidVoiceHandle(routed.handle))
      return true;
  }
  return false;
}

void Bus::Update(float dt) {
  if (m_Impl->fadeTime > 0.0f) {
    float step =
        (m_Impl->targetVolume - m_Impl->startVolume) * (dt / m_Impl->fadeTime);
    if ((m_Impl->targetVolume > m_Impl->startVolume &&
         m_Impl->volume + step >= m_Impl->targetVolume) ||
        (m_Impl->targetVolume < m_Impl->startVolume &&
         m_Impl->volume + step <= m_Impl->targetVolume) ||
        (m_Impl->targetVolume == m_Impl->startVolume)) {
      m_Impl->volume = m_Impl->targetVolume;
      m_Impl->fadeTime = 0.0f;
    } else {
      m_Impl->volume += step;
    }
  }

  if (!m_Impl->engine)
    return;
  m_Impl->EnsurePlaying();
  m_Impl->ApplyFader();
  auto &handles = m_Impl->handles;
  handles.erase(std::remove_if(handles.begin(), handles.end(),
                               [&](const auto &routed) {
                                 return !m_Impl->engine->isValidVoiceHandle(
                                     routed.handle);
                               }),
                handles.end());
}

void Bus::SetVolume(float v) {
  m_Impl->volume = v;
  m_Impl->targetVolume = v;
  m_Impl->fadeTime = 0.0f;
  m_Impl->ApplyFader();
}

void Bus::SetTargetVolume(float v, float fadeSeconds) {
  m_Impl->startVolume = m_Impl->volume;
  m_Impl->targetVolume = v;
  m_Impl->fadeTime = fadeSeconds > 0.0f ? fadeSeconds : 0.001f;
}

void Bus::SetDuckGain(float gain) { m_Impl->duckGain = gain; }
float Bus::GetDuckGain() const { return m_Impl->duckGain; }
float Bus::GetOutputGain() const { return m_Impl->volume * m_Impl->duckGain; }

float Bus::GetVolume() const { return m_Impl->volume; }
float Bus::GetTargetVolume() const { return m_Impl->targetVolume; }
const std::string &Bus::GetName() const { return m_Name; }

NativeBusHandle Bus::Raw() { return NativeBusHandle{m_Impl->bus.get()}; }

// Compressor methods
void Bus::SetCompressor(const CompressorSettings &settings) {
  m_Impl->Locked([&] { m_Impl->compressor.SetSettings(settings); });
}

void Bus::SetCompressorEnabled(bool enabled) {
  m_Impl->Locked([&] { m_Impl->compressor.SetEnabled(enabled); });
}

bool Bus::IsCompressorEnabled() const {
  return m_Impl->compressor.IsEnabled();
}

const CompressorSettings &Bus::GetCompressorSettings() const {
  return m_Impl->compressor.GetSettings();
}

float Bus::GetCompressorGainReduction() const {
  return m_Impl->compressor.GetGainReduction();
}

} // namespace Orpheus
