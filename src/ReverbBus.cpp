#include "../include/ReverbBus.h"
#include "../include/Bus.h"
#include "BusFilters_Internal.h"

#include <algorithm>

#include <soloud.h>
#include <soloud_bus.h>
#include <soloud_freeverbfilter.h>

namespace Orpheus {

// PIMPL implementation struct
struct ReverbBusImpl {
  std::string name;
  std::shared_ptr<Detail::ReverbSend> send;
  Detail::SendReceiver receiver;
  // Freeverb outputs only the wet signal; the fader sets its level.
  SoLoud::FreeverbFilter reverb;
  Detail::FaderFilter fader;
  std::unique_ptr<SoLoud::Bus> bus = std::make_unique<SoLoud::Bus>();
  SoLoud::Soloud *engine = nullptr;
  SoLoud::handle busHandle = 0;

  float wet = 0.5f;
  float roomSize = 0.5f;
  float damp = 0.5f;
  float width = 1.0f;
  bool freeze = false;
  bool active = false;
  float influence = 1.0f;

  void SetFilter(unsigned int slot, unsigned int parameter, float value,
                 float fadeTime = 0.0f) {
    if (!engine || busHandle == 0)
      return;
    if (fadeTime > 0.0f) {
      // Setting it first cancels a running fade, which SoLoud would otherwise
      // finish when the new target equals the current value.
      engine->setFilterParameter(
          busHandle, slot, parameter,
          engine->getFilterParameter(busHandle, slot, parameter));
      engine->fadeFilterParameter(busHandle, slot, parameter, value, fadeTime);
    } else {
      engine->setFilterParameter(busHandle, slot, parameter, value);
    }
  }
  void ApplyWet(float fadeTime) {
    SetFilter(kFader, 0, wet * influence, fadeTime);
  }
  static constexpr unsigned int kReverb = 0, kFader = 1;
};

ReverbBus::ReverbBus(const std::string &name)
    : m_Impl(std::make_unique<ReverbBusImpl>()) {
  m_Impl->name = name;
}

ReverbBus::~ReverbBus() = default;

ReverbBus::ReverbBus(ReverbBus &&) noexcept = default;
ReverbBus &ReverbBus::operator=(ReverbBus &&) noexcept = default;

bool ReverbBus::Init(NativeEngineHandle engine,
                     std::shared_ptr<Detail::ReverbSend> send, Bus *output) {
  Shutdown();
  auto *soloudEngine = static_cast<SoLoud::Soloud *>(engine.ptr);
  if (!soloudEngine)
    return false;

  auto &impl = *m_Impl;
  impl.reverb.setParams(impl.freeze ? 1.0f : 0.0f, impl.roomSize, impl.damp,
                        impl.width);
  impl.bus->setFilter(ReverbBusImpl::kReverb, &impl.reverb);
  impl.bus->setFilter(ReverbBusImpl::kFader, &impl.fader);
  const auto rate = static_cast<float>(soloudEngine->getBackendSamplerate());
  impl.bus->mBaseSamplerate = rate;

  impl.busHandle = soloudEngine->play(*impl.bus, 1.0f, 0.0f, true);
  if (impl.busHandle == 0)
    return false;
  impl.engine = soloudEngine;
  impl.send = std::move(send);
  impl.receiver.send = impl.send.get();
  impl.receiver.mBaseSamplerate = rate;
  const auto input = impl.bus->play(impl.receiver);
  soloudEngine->setPanAbsolute(input, 1, 1);
  soloudEngine->setProtectVoice(input, true); // internal, not a sound
  Detail::SetSpeakers(*soloudEngine, impl.busHandle,
                      Detail::ReverbSpeakers(soloudEngine->getBackendChannels()));
  if (output)
    static_cast<SoLoud::Bus *>(output->Raw().ptr)->annexSound(impl.busHandle);
  impl.ApplyWet(0.0f);
  soloudEngine->setPause(impl.busHandle, false);
  impl.active = true;
  return true;
}

void ReverbBus::Shutdown() {
  auto &impl = *m_Impl;
  if (!impl.engine)
    return;
  impl.engine->stop(impl.busHandle);
  impl.bus = std::make_unique<SoLoud::Bus>();
  impl.receiver.mSoloud = nullptr;
  impl.busHandle = 0;
  impl.engine = nullptr;
  impl.send.reset();
  impl.receiver.send = nullptr;
  impl.active = false;
}

void ReverbBus::SetZoneInfluence(float influence) {
  influence = std::clamp(influence, 0.0f, 1.0f);
  if (influence == m_Impl->influence)
    return;
  m_Impl->influence = influence;
  m_Impl->ApplyWet(0.1f); // short fade for smoothness
}

void ReverbBus::ApplyPreset(ReverbPreset preset) {
  switch (preset) {
  case ReverbPreset::Room:
    SetParams(0.3f, 0.4f, 0.7f, 0.8f);
    break;
  case ReverbPreset::Hall:
    SetParams(0.5f, 0.6f, 0.5f, 1.0f);
    break;
  case ReverbPreset::Cave:
    SetParams(0.6f, 0.85f, 0.3f, 1.0f);
    break;
  case ReverbPreset::Cathedral:
    SetParams(0.7f, 0.95f, 0.2f, 1.0f);
    break;
  case ReverbPreset::Underwater:
    SetParams(0.9f, 0.7f, 0.8f, 0.5f);
    break;
  }
}

void ReverbBus::SetParams(float wet, float roomSize, float damp, float width) {
  m_Impl->wet = std::clamp(wet, 0.0f, 1.0f);
  m_Impl->roomSize = std::clamp(roomSize, 0.0f, 1.0f);
  m_Impl->damp = std::clamp(damp, 0.0f, 1.0f);
  m_Impl->width = std::clamp(width, 0.0f, 1.0f);

  m_Impl->reverb.setParams(m_Impl->freeze ? 1.0f : 0.0f, m_Impl->roomSize,
                           m_Impl->damp, m_Impl->width);

  m_Impl->ApplyWet(0.0f);
  m_Impl->SetFilter(ReverbBusImpl::kReverb, SoLoud::FreeverbFilter::ROOMSIZE,
                    m_Impl->roomSize);
  m_Impl->SetFilter(ReverbBusImpl::kReverb, SoLoud::FreeverbFilter::DAMP,
                    m_Impl->damp);
  m_Impl->SetFilter(ReverbBusImpl::kReverb, SoLoud::FreeverbFilter::WIDTH,
                    m_Impl->width);
}

void ReverbBus::SetWet(float wet, float fadeTime) {
  m_Impl->wet = std::clamp(wet, 0.0f, 1.0f);
  m_Impl->ApplyWet(fadeTime);
}

void ReverbBus::SetRoomSize(float roomSize, float fadeTime) {
  m_Impl->roomSize = std::clamp(roomSize, 0.0f, 1.0f);
  m_Impl->SetFilter(ReverbBusImpl::kReverb, SoLoud::FreeverbFilter::ROOMSIZE,
                    m_Impl->roomSize, fadeTime);
}

void ReverbBus::SetDamp(float damp, float fadeTime) {
  m_Impl->damp = std::clamp(damp, 0.0f, 1.0f);
  m_Impl->SetFilter(ReverbBusImpl::kReverb, SoLoud::FreeverbFilter::DAMP,
                    m_Impl->damp, fadeTime);
}

void ReverbBus::SetWidth(float width, float fadeTime) {
  m_Impl->width = std::clamp(width, 0.0f, 1.0f);
  m_Impl->SetFilter(ReverbBusImpl::kReverb, SoLoud::FreeverbFilter::WIDTH,
                    m_Impl->width, fadeTime);
}

void ReverbBus::SetFreeze(bool freeze) {
  m_Impl->freeze = freeze;
  m_Impl->SetFilter(ReverbBusImpl::kReverb, SoLoud::FreeverbFilter::FREEZE,
                    freeze ? 1.0f : 0.0f);
}

float ReverbBus::GetWet() const { return m_Impl->wet; }
float ReverbBus::GetRoomSize() const { return m_Impl->roomSize; }
float ReverbBus::GetDamp() const { return m_Impl->damp; }
float ReverbBus::GetWidth() const { return m_Impl->width; }
bool ReverbBus::IsFreeze() const { return m_Impl->freeze; }
bool ReverbBus::IsActive() const { return m_Impl->active; }
const std::string &ReverbBus::GetName() const { return m_Impl->name; }

NativeBusHandle ReverbBus::GetBus() { return NativeBusHandle{m_Impl->bus.get()}; }
AudioHandle ReverbBus::GetBusHandle() const {
  return static_cast<AudioHandle>(m_Impl->busHandle);
}

void ReverbBus::SendToReverb(NativeEngineHandle, AudioHandle, float) {}

} // namespace Orpheus
