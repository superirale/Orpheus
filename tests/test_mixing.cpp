// End-to-end mixing tests: they render real audio through AudioManager without
// an audio device and compare output levels against a full-volume reference.
#include "include/AudioManager.h"
#include "include/Bus.h"
#include "include/MusicManager.h"
#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstring>
#include <soloud.h>
#include <vector>

using namespace Orpheus;
using Catch::Approx;

namespace {
constexpr int kRate = 44100;

std::vector<unsigned char> SquareWave(float seconds) {
  const int samples = static_cast<int>(kRate * seconds);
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
  word(24, kRate, 4);
  word(28, kRate * 2, 4);
  word(32, 2, 2);
  word(34, 16, 2);
  std::memcpy(data.data() + 36, "data", 4);
  word(40, samples * 2, 4);
  for (int i = 0; i < samples; ++i)
    word(44 + i * 2, i % 400 < 200 ? 4000u : 61536u, 2);
  return data;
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

  Game() {
    audio.SetResourceProvider(
        [](const std::string &path) -> Result<std::unique_ptr<ResourceReader>> {
          std::unique_ptr<ResourceReader> reader = std::make_unique<Reader>(
              SquareWave(path == "short.wav" ? 0.05f : 5.0f));
          return reader;
        });
    if (!audio.InitHeadless(kRate, 512))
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
  float Peak() {
    std::vector<float> out(512 * 2);
    Engine().mix(out.data(), 512); // let SoLoud's volume ramp settle
    Engine().mix(out.data(), 512);
    float peak = 0;
    for (float s : out)
      peak = std::max(peak, std::abs(s));
    return peak;
  }
  // Pitch of the only playing sound.
  float Pitch() {
    for (unsigned int index = 0; index < 64; ++index) {
      const SoLoud::handle h = (index << 12) | 1;
      if (Engine().isValidVoiceHandle(h))
        return Engine().getRelativePlaySpeed(h);
    }
    FAIL("no playing sound");
    return 0;
  }
};

// Output level of one full-volume sound.
float Reference() {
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
auto Level(float expected) { return Approx(expected).margin(0.02); }
} // namespace

TEST_CASE("Event volume, its bus and Master multiply", "[mixing]") {
  const float ref = Reference();
  Game g;
  g.Add("sfx", "SFX", 0.5f);
  REQUIRE(g.audio.PlayEvent("sfx"));
  CHECK(g.Peak() / ref == Level(0.5f)); // correct before the first Update
  g.Step(0.05f);
  CHECK(g.Peak() / ref == Level(0.5f));

  g.GetBus("Music")->SetVolume(0);
  g.Step(0.01f);
  CHECK(g.Peak() / ref == Level(0.5f)); // unrelated bus

  g.GetBus("SFX")->SetVolume(0.4f);
  g.Step(0.05f);
  CHECK(g.Peak() / ref == Level(0.2f));

  g.GetBus("Master")->SetVolume(0.5f);
  g.Step(0.05f);
  CHECK(g.Peak() / ref == Level(0.1f));

  g.GetBus("Master")->SetVolume(0);
  g.Step(0.01f);
  CHECK(g.Peak() == Level(0));
}

TEST_CASE("Direct playback uses the event's bus", "[mixing]") {
  const float ref = Reference();
  Game g;
  g.Add("sfx", "SFX");
  g.GetBus("SFX")->SetVolume(0.3f);
  REQUIRE(g.audio.PlayEventDirect("sfx"));
  g.Step(0.01f);
  CHECK(g.Peak() / ref == Level(0.3f));
}

TEST_CASE("Unknown buses fall back to Master", "[mixing]") {
  const float ref = Reference();
  Game g;
  g.Add("lost", "NoSuchBus");
  g.GetBus("Master")->SetVolume(0.3f);
  REQUIRE(g.audio.PlayEvent("lost"));
  g.Step(0.01f);
  CHECK(g.Peak() / ref == Level(0.3f));
}

TEST_CASE("Re-creating a bus keeps control of playing sounds", "[mixing]") {
  Game g;
  g.Add("sfx", "SFX");
  REQUIRE(g.audio.PlayEvent("sfx"));
  g.audio.CreateBus("SFX");
  g.GetBus("SFX")->SetVolume(0);
  g.Step(0.01f);
  CHECK(g.Peak() == Level(0));
}

TEST_CASE("Snapshots change the level of playing events", "[mixing]") {
  const float ref = Reference();
  Game g;
  g.Add("sfx", "SFX", 0.5f);
  REQUIRE(g.audio.PlayEvent("sfx"));
  g.audio.CreateSnapshot("quiet");
  g.audio.SetSnapshotBusVolume("quiet", "SFX", 0.2f);
  REQUIRE(g.audio.ApplySnapshot("quiet", 0.1f));
  g.Step(0.2f);
  CHECK(g.Peak() / ref == Level(0.1f));
  g.audio.ResetEventVolume("sfx", 0.1f);
  g.Step(0.2f);
  CHECK(g.Peak() / ref == Level(0.5f));
}

TEST_CASE("Positional events fade with distance; 2D events do not",
          "[mixing]") {
  const float ref = Reference();
  Game g;
  g.Add("sfx", "SFX");
  SECTION("positional") {
    auto id = g.audio.PlayEvent("sfx", {50.5f, 0, 0}); // midway from 1 to 100
    REQUIRE(id);
    CHECK(g.Peak() / ref == Level(0.5f));
    g.Step(0.01f);
    CHECK(g.Peak() / ref == Level(0.5f));
    g.audio.SetVoicePosition(id.Value(), {0, 0, 0});
    g.Step(0.01f);
    CHECK(g.Peak() / ref == Level(1.0f));
    g.audio.SetListenerPosition(g.listener, 200, 0, 0);
    g.Step(0.01f);
    CHECK(g.Peak() == Level(0));
  }
  SECTION("2D") {
    REQUIRE(g.audio.PlayEvent("sfx"));
    g.audio.SetListenerPosition(g.listener, 200, 0, 0);
    g.Step(0.01f);
    CHECK(g.Peak() / ref == Level(1.0f));
  }
}

TEST_CASE("Audio zones scale the event and bus volume", "[mixing]") {
  const float ref = Reference();
  Game g;
  g.Add("zone", "SFX", 0.8f);
  g.GetBus("SFX")->SetVolume(0.5f);
  g.audio.AddAudioZone("zone", {15, 0, 0}, 10, 20); // halfway through the fade
  g.Step(0.02f);
  CHECK(g.Peak() / ref == Level(0.2f));
}

TEST_CASE("Doppler multiplies the event pitch", "[mixing]") {
  Game g;
  g.Add("car", "SFX", 1, 1.5f);
  auto id = g.audio.PlayEvent("car", {10, 0, 0});
  REQUIRE(id);
  g.Step(0.01f);
  CHECK(g.Pitch() == Approx(1.5f));
  g.audio.SetVoiceVelocity(id.Value(), {34.3f, 0, 0}); // receding
  g.Step(0.01f);
  CHECK(g.Pitch() == Approx(1.5f / 1.1f));
  g.audio.SetDopplerEnabled(false);
  g.Step(0.01f);
  CHECK(g.Pitch() == Approx(1.5f));
}

TEST_CASE("Reused voices do not inherit velocity from the last sound",
          "[mixing]") {
  Game g;
  g.Add("short", "SFX", 1, 1, "short.wav");
  g.Add("long", "SFX");
  auto id = g.audio.PlayEvent("short", {10, 0, 0});
  REQUIRE(id);
  g.audio.SetVoiceVelocity(id.Value(), {100, 0, 0});
  for (int i = 0; i < 20; ++i) {
    g.Peak();
    g.Step(0.01f);
  }
  REQUIRE(g.audio.GetActiveVoiceCount() == 0);
  REQUIRE(g.audio.PlayEvent("long", {10, 0, 0}));
  g.Step(0.01f);
  CHECK(g.Pitch() == Approx(1.0f));
}

TEST_CASE("Music follows the Music bus through fades", "[mixing]") {
  const float ref = Reference();
  Game g;
  g.Add("a", "");
  g.Add("b", "Music");
  auto &music = g.audio.GetMusicManager();
  g.GetBus("Music")->SetVolume(0.5f);
  REQUIRE(music.TryPlaySegment("a", 0));
  CHECK(g.Peak() / ref == Level(0.5f));
  g.Step(0.05f);
  CHECK(g.Peak() / ref == Level(0.5f));

  SECTION("crossfade") {
    REQUIRE(music.TryPlaySegment("b", 0.2f));
    g.Step(0.3f);
    CHECK(g.Engine().getVoiceCount() == 1);
    CHECK(g.Peak() / ref == Level(0.5f));
  }
  SECTION("fade out") {
    music.Stop(1.0f);
    g.Step(0.5f);
    CHECK(g.Peak() / ref == Level(0.25f));
    g.Step(0.5f);
    CHECK(g.Peak() == Level(0));
  }
  SECTION("stinger volume") {
    music.Stop(0);
    REQUIRE(music.TryPlayStinger("b", 0.6f));
    g.Step(0.05f);
    CHECK(g.Peak() / ref == Level(0.3f));
  }
}

TEST_CASE("Only the sidechain bus triggers ducking", "[mixing]") {
  const float ref = Reference();
  Game g;
  g.audio.CreateBus("Dialogue");
  g.Add("music", "Music");
  g.Add("sfx", "SFX");
  g.Add("line", "Dialogue", 1, 1, "short.wav");
  g.audio.AddDuckingRule("Music", "Dialogue", 0.2f, 0.05f, 0.05f, 0);
  g.GetBus("Music")->SetVolume(0.5f);
  REQUIRE(g.audio.GetMusicManager().TryPlaySegment("music", 0));
  REQUIRE(g.audio.PlayEvent("sfx"));
  g.GetBus("SFX")->SetVolume(0);
  g.Step(0.2f);
  CHECK_FALSE(g.audio.IsDucking("Music"));
  CHECK(g.Peak() / ref == Level(0.5f));

  REQUIRE(g.audio.PlayEvent("line"));
  g.GetBus("Dialogue")->SetVolume(0);
  g.Step(0.2f);
  CHECK(g.audio.IsDucking("Music"));
  CHECK(g.GetBus("Music")->GetVolume() == Approx(0.5f)); // user volume intact

  SECTION("releases when the line ends") {
    CHECK(g.Peak() / ref == Level(0.1f)); // 0.5 bus * 0.2 duck
    for (int i = 0; i < 10; ++i)
      g.Peak();
    g.Step(0.2f);
    CHECK_FALSE(g.audio.IsDucking("Music"));
    CHECK(g.Peak() / ref == Level(0.5f));
  }
  SECTION("releases when the rule is removed") {
    g.audio.RemoveDuckingRule("Music", "Dialogue");
    g.Step(0.01f);
    CHECK(g.Peak() / ref == Level(0.5f));
  }
}

TEST_CASE("A stolen voice stops sounding", "[mixing]") {
  Game g;
  g.Add("far", "SFX");
  g.Add("near", "Music");
  g.audio.SetMaxVoices(1);
  REQUIRE(g.audio.PlayEvent("far", {50, 0, 0}));
  g.Step(0.01f);
  REQUIRE(g.audio.PlayEvent("near", {0, 0, 0}));
  CHECK(g.Engine().getVoiceCount() == 1);
  CHECK_FALSE(g.GetBus("SFX")->HasActiveHandles());
  CHECK(g.GetBus("Music")->HasActiveHandles());
  g.Step(0.05f);
  CHECK(g.Engine().getVoiceCount() == 1);
  CHECK(g.audio.GetRealVoiceCount() == 1);
  CHECK(g.audio.GetVirtualVoiceCount() == 1);
}

TEST_CASE("Mix zones blend the snapshot by distance", "[mixing]") {
  Game g;
  g.audio.CreateSnapshot("cave");
  g.audio.SetSnapshotBusVolume("cave", "Music", 0.2f);
  g.audio.AddMixZone("cave", "cave", {0, 0, 0}, 10, 20, 128, 0.2f, 0.2f);
  const auto volumeAt = [&](float x) {
    g.audio.SetListenerPosition(g.listener, x, 0, 0);
    g.Step(0.3f);
    return g.GetBus("Music")->GetVolume();
  };
  CHECK(volumeAt(19.9f) == Approx(0.992f).margin(0.001)); // barely inside
  CHECK(volumeAt(15) == Approx(0.6f).margin(0.001));      // halfway
  CHECK(volumeAt(5) == Approx(0.2f).margin(0.001));       // fully inside
  g.Step(0.3f);
  CHECK(volumeAt(50) > 0.2f); // leaving restores the mix
  g.Step(0.5f);
  CHECK(g.GetBus("Music")->GetVolume() == Approx(1.0f));
}

TEST_CASE("Mix zone fades take the configured time", "[mixing]") {
  Game g;
  g.audio.CreateSnapshot("cave");
  g.audio.SetSnapshotBusVolume("cave", "Music", 0.0f);
  g.audio.AddMixZone("cave", "cave", {0, 0, 0}, 10, 20, 128, 1.0f, 1.0f);
  g.Step(0.5f);
  CHECK(g.GetBus("Music")->GetVolume() == Approx(0.5f).margin(0.02));
}

TEST_CASE("Unbinding an RTPC leaves other bindings working", "[mixing]") {
  AudioManager audio;
  RTPCCurve curve;
  curve.AddPoint(0, 0);
  curve.AddPoint(1, 1);
  float p = -1, q = -1;
  audio.BindRTPC("p", curve, [&](float v) { p = v; });
  audio.BindRTPC("q", curve, [&](float v) { q = v; });
  audio.UnbindRTPC("p");
  audio.SetGlobalParameter("p", 0.7f);
  CHECK(p == -1);
  CHECK(q == -1);
  audio.SetGlobalParameter("q", 0.3f);
  CHECK(q == Approx(0.3f));
  audio.BindRTPC("p", curve, [&](float v) { p = v; });
  audio.SetGlobalParameter("p", 0.5f);
  CHECK(p == Approx(0.5f));
}

TEST_CASE("Update is safe before Init and after Shutdown", "[mixing]") {
  AudioManager idle;
  idle.CreateListener();
  idle.Update(0.01f);
  Game g;
  g.Add("sfx", "SFX");
  REQUIRE(g.audio.PlayEvent("sfx"));
  g.audio.Shutdown();
  g.audio.Update(0.01f);
}
