// Renders real audio through AudioManager without an audio device.
#pragma once
#include "include/AudioManager.h"
#include "include/Bus.h"
#include "include/MusicManager.h"
#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <soloud.h>
#include <string>
#include <vector>

using namespace Orpheus;
using Catch::Approx;

namespace MixTest {
constexpr int kRate = 44100;

// 16-bit mono WAV file from samples in [-1, 1].
inline std::vector<unsigned char> Wav(const std::vector<float> &signal,
                                      int rate = kRate) {
  const int samples = static_cast<int>(signal.size());
  std::vector<unsigned char> data(44 + samples * 2);
  const auto word = [&](int at, unsigned int value, int count) {
    for (int i = 0; i < count; ++i)
      data[at + i] = static_cast<unsigned char>(value >> (8 * i));
  };
  std::memcpy(data.data(), "RIFF", 4);
  word(4, static_cast<unsigned int>(data.size() - 8), 4);
  std::memcpy(data.data() + 8, "WAVEfmt ", 8);
  word(16, 16, 4);
  word(20, 1, 2);
  word(22, 1, 2);
  word(24, static_cast<unsigned int>(rate), 4);
  word(28, static_cast<unsigned int>(rate * 2), 4);
  word(32, 2, 2);
  word(34, 16, 2);
  std::memcpy(data.data() + 36, "data", 4);
  word(40, samples * 2, 4);
  for (int i = 0; i < samples; ++i)
    word(44 + i * 2,
         static_cast<unsigned int>(static_cast<int>(signal[i] * 32767)), 2);
  return data;
}

inline std::vector<float> Square(float seconds, float level = 0.122f) {
  std::vector<float> signal(static_cast<std::size_t>(kRate * seconds));
  for (std::size_t i = 0; i < signal.size(); ++i)
    signal[i] = i % 400 < 200 ? level : -level;
  return signal;
}

class Reader : public ResourceReader {
public:
  explicit Reader(std::vector<unsigned char> bytes) : m_Bytes(std::move(bytes)) {}
  std::size_t Read(unsigned char *out, std::size_t n) noexcept override {
    n = std::min(n, m_Bytes.size() - m_At);
    std::memcpy(out, m_Bytes.data() + m_At, n);
    m_At += n;
    return n;
  }
  bool Seek(std::uint64_t at) noexcept override {
    if (at > m_Bytes.size())
      return false;
    m_At = static_cast<std::size_t>(at);
    return true;
  }
  std::uint64_t Position() const noexcept override { return m_At; }
  std::uint64_t Size() const noexcept override { return m_Bytes.size(); }

private:
  std::vector<unsigned char> m_Bytes;
  std::size_t m_At = 0;
};

struct Game {
  AudioManager audio;
  ListenerID listener = 0;
  std::map<std::string, std::vector<unsigned char>> files; // extra sounds

  explicit Game(SpeakerLayout layout = SpeakerLayout::Stereo) {
    audio.SetResourceProvider(
        [this](const std::string &path) -> Result<std::unique_ptr<ResourceReader>> {
          if (path == "missing.wav")
            return Error(ErrorCode::FileNotFound, path);
          std::unique_ptr<ResourceReader> reader = std::make_unique<Reader>(
              files.count(path) ? files[path]
                                : Wav(Square(path == "short.wav" ? 0.05f
                                                                 : 5.0f)));
          return reader;
        });
    if (!audio.InitHeadless(kRate, 512, layout))
      SKIP("SoLoud was built without the null driver");
    listener = audio.CreateListener();
  }

  SoLoud::Soloud &Engine() {
    return *static_cast<SoLoud::Soloud *>(audio.GetNativeEngine().ptr);
  }
  void Add(const std::string &name, const std::string &bus, float volume = 1,
           float pitch = 1, const std::string &path = "long.wav") {
    EventDescriptor ed;
    ed.name = name;
    ed.path = path;
    ed.bus = bus;
    ed.volumeMin = ed.volumeMax = volume;
    ed.pitchMin = ed.pitchMax = pitch;
    audio.RegisterEvent(ed);
  }
  std::shared_ptr<Bus> GetBus(const std::string &name) {
    return audio.GetBus(name).Value();
  }
  void Step(float seconds) {
    for (float t = 0; t < seconds - 0.001f; t += 0.01f)
      audio.Update(0.01f);
  }
  int Channels() { return static_cast<int>(Engine().getBackendChannels()); }
  // Interleaved.
  std::vector<float> Render(int frames) {
    std::vector<float> out;
    for (int at = 0; at < frames; at += 512) {
      std::vector<float> block(512 * Channels());
      Engine().mix(block.data(), 512);
      out.insert(out.end(), block.begin(), block.end());
    }
    return out;
  }
  // Peak of one output channel, or of all.
  float Peak(int channel = -1) {
    Render(512); // let volume ramps settle
    const auto out = Render(512);
    float peak = 0;
    for (std::size_t i = 0; i < out.size(); ++i)
      if (channel < 0 || static_cast<int>(i % Channels()) == channel)
        peak = std::max(peak, std::abs(out[i]));
    return peak;
  }
  // Every sound that is playing, not counting buses.
  std::vector<SoLoud::handle> Sounds() {
    std::vector<SoLoud::handle> handles;
    for (unsigned int slot = 0; slot < Engine().mHighestVoice; ++slot) {
      auto *voice = Engine().mVoice[slot];
      if (voice && !(voice->mFlags & SoLoud::AudioSourceInstance::PROTECTED))
        handles.push_back(Engine().getHandleFromVoice_internal(slot));
    }
    return handles;
  }
  // Pitch of the only playing sound.
  float Pitch() {
    REQUIRE(Sounds().size() == 1);
    return Engine().getRelativePlaySpeed(Sounds()[0]);
  }
};

// Output level of one full-volume sound.
inline float Reference() {
  static const float level = [] {
    Game g;
    g.Add("ref", "SFX");
    REQUIRE(g.audio.PlayEvent("ref"));
    g.Step(0.01f);
    return g.Peak();
  }();
  REQUIRE(level > 0.01f);
  return level;
}
inline auto Level(float expected) { return Approx(expected).margin(0.02); }
} // namespace MixTest
