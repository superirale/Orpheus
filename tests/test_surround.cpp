// Surround output, reverb zone priorities and the profiler, measured on what
// the engine really renders.
#include "include/ReverbBus.h"
#include "include/SurroundAudio.h"
#include "mixing_harness.h"

#include <chrono>
#include <soloud_filter.h>
#include <thread>

using namespace MixTest;

namespace {
enum { FL, FR, C, LFE, SL, SR, BL, BR };

// Peaks of all channels, relative to the loudest one.
std::vector<float> Speakers(Game &g) {
  g.Step(0.01f);
  g.Render(512);
  const auto out = g.Render(1024);
  std::vector<float> peaks(static_cast<std::size_t>(g.Channels()));
  for (std::size_t i = 0; i < out.size(); ++i) {
    float &peak = peaks[i % peaks.size()];
    peak = std::max(peak, std::abs(out[i]));
  }
  const float top = *std::max_element(peaks.begin(), peaks.end());
  REQUIRE(top > 0.001f);
  for (float &peak : peaks)
    peak /= top;
  return peaks;
}

void CheckSpeakers(const std::vector<float> &actual,
                   const std::vector<float> &expected) {
  REQUIRE(actual.size() == expected.size());
  for (std::size_t c = 0; c < actual.size(); ++c) {
    INFO("channel " << c);
    CHECK(actual[c] == Approx(expected[c]).margin(0.02));
  }
}
} // namespace

TEST_CASE("Panner uses the two speakers next to the direction", "[surround]") {
  const auto gains = [](float degrees, SpeakerLayout layout) {
    const float angle = degrees * 3.14159265f / 180;
    return SurroundPanner::CalculateGains(std::sin(angle), -std::cos(angle), 0,
                                          layout)
        .gains;
  };
  for (const auto layout : {SpeakerLayout::Quad, SpeakerLayout::Surround51,
                            SpeakerLayout::Surround71}) {
    for (float degrees = 0; degrees < 360; degrees += 7.5f) {
      INFO(static_cast<int>(layout) << " channels, " << degrees << " degrees");
      const auto g = gains(degrees, layout);
      float power = 0;
      int used = 0;
      for (float gain : g) {
        CHECK(gain >= 0);
        power += gain * gain;
        used += gain > 0.01f;
      }
      CHECK(power == Approx(1).margin(0.001));
      CHECK(used <= 2);
      if (layout != SpeakerLayout::Quad)
        CHECK(g[LFE] == 0);
    }
  }
  CHECK(gains(0, SpeakerLayout::Surround51)[C] == Approx(1));
  CHECK(gains(30, SpeakerLayout::Surround51)[FR] == Approx(1).margin(0.001));
  CHECK(gains(110, SpeakerLayout::Surround51)[SR] == Approx(1).margin(0.001));
  CHECK(gains(270, SpeakerLayout::Surround71)[SL] == Approx(1).margin(0.001));
  CHECK(gains(210, SpeakerLayout::Surround71)[BL] == Approx(1).margin(0.001));
  // At the listener: everywhere but the LFE
  const auto here =
      SurroundPanner::CalculateGains(0, 0, 0, SpeakerLayout::Surround51).gains;
  for (int c : {FL, FR, C, SL, SR})
    CHECK(here[c] == Approx(std::sqrt(0.2f)));
  CHECK(here[LFE] == 0);
}

TEST_CASE("Positional sounds use the surround speakers", "[surround]") {
  Game g(SpeakerLayout::Surround51);
  CHECK(g.audio.GetSpeakerLayout() == SpeakerLayout::Surround51);
  g.Add("s", "SFX");
  auto id = g.audio.PlayEvent("s", {0, 0, -5}).Value(); // listener faces -z
  CheckSpeakers(Speakers(g), {0, 0, 1, 0, 0, 0});
  g.audio.SetVoicePosition(id, {0, 0, 5});
  CheckSpeakers(Speakers(g), {0, 0, 0, 0, 1, 1});
  g.audio.SetVoicePosition(id, {5, 0, 5});
  auto s = Speakers(g);
  CHECK(s[SR] == 1);
  CHECK(s[SL] < 0.5f);
  CHECK(s[FL] + s[FR] + s[C] + s[LFE] < 0.01f);
  // Turning around moves it to the front
  g.audio.SetVoicePosition(id, {0, 0, 5});
  g.audio.SetListenerOrientation(g.listener, {0, 0, 1}, {0, 1, 0});
  CheckSpeakers(Speakers(g), {0, 0, 1, 0, 0, 0});
}

TEST_CASE("7.1 output separates sides and backs", "[surround]") {
  Game g(SpeakerLayout::Surround71);
  g.Add("s", "SFX");
  auto id = g.audio.PlayEvent("s", {-5, 0, 0}).Value();
  CheckSpeakers(Speakers(g), {0, 0, 0, 0, 1, 0, 0, 0});
  g.audio.SetVoicePosition(id, {0, 0, 5});
  CheckSpeakers(Speakers(g), {0, 0, 0, 0, 0, 0, 1, 1});
}

TEST_CASE("2D sounds and music stay in the front speakers", "[surround]") {
  Game g(SpeakerLayout::Surround51);
  g.Add("s", "SFX");
  SECTION("event") { REQUIRE(g.audio.PlayEvent("s")); }
  SECTION("direct") { REQUIRE(g.audio.PlayEventDirect("s")); }
  SECTION("music") {
    REQUIRE(g.audio.GetMusicManager().TryPlaySegment("s", 0));
  }
  // Also from the very first block: nothing may leak while volumes ramp.
  const auto out = g.Render(512);
  for (std::size_t i = 0; i < out.size(); ++i)
    if (i % 6 >= 2)
      REQUIRE(out[i] == 0);
  CheckSpeakers(Speakers(g), {1, 1, 0, 0, 0, 0});
}

TEST_CASE("Speaker settings of a voice last", "[surround]") {
  Game g(SpeakerLayout::Surround51);
  g.Add("s", "SFX");
  AudioHandle handle = 0;
  bool positional = false;
  SECTION("voice ID") {
    handle = g.audio.PlayEvent("s", {0, 0, -5}).Value();
    positional = true;
  }
  SECTION("direct handle") { handle = g.audio.PlayEventDirect("s").Value(); }
  g.Step(0.01f);

  g.audio.SetVoiceLFEGain(handle, positional ? 0.5f : 0.5f * 0.70711f);
  if (positional)
    CheckSpeakers(Speakers(g), {0, 0, 1, 0.5f, 0, 0});
  else
    CheckSpeakers(Speakers(g), {1, 1, 0, 0.5f, 0, 0});

  g.audio.SetVoiceLFEGain(handle, 0);
  g.audio.SetVoiceCenterBias(handle, 1);
  CheckSpeakers(Speakers(g), {0, 0, 1, 0, 0, 0});
  g.audio.SetVoiceCenterBias(handle, 0);

  SpeakerGains gains;
  gains.gains = {0, 0.5f, 0, 0, 1, 0};
  g.audio.SetVoiceSurroundGains(handle, gains);
  CheckSpeakers(Speakers(g), {0, 0.5f, 0, 0, 1, 0});
}

TEST_CASE("Chosen speakers survive losing the voice slot", "[surround]") {
  Game g(SpeakerLayout::Surround51);
  g.Add("s", "SFX");
  auto id = g.audio.PlayEvent("s", {0, 0, -5}).Value();
  g.Step(0.01f);
  SpeakerGains gains;
  gains.gains[SL] = 1;
  g.audio.SetVoiceSurroundGains(id, gains);
  g.audio.SetVoicePosition(id, {0, 0, -5000});
  g.Step(0.02f);
  REQUIRE(g.audio.GetVirtualVoiceCount() == 1);
  g.audio.SetVoicePosition(id, {0, 0, -5});
  g.Step(0.02f);
  CheckSpeakers(Speakers(g), {0, 0, 0, 0, 1, 0});
}

TEST_CASE("Chosen speakers also work in stereo", "[surround]") {
  Game g;
  g.Add("s", "SFX");
  auto id = g.audio.PlayEvent("s", {5, 0, 0}).Value();
  g.Step(0.01f);
  SpeakerGains gains;
  gains.gains[FL] = 1;
  g.audio.SetVoiceSurroundGains(id, gains);
  CheckSpeakers(Speakers(g), {1, 0});
}

TEST_CASE("Mono output hears sounds from every side", "[surround]") {
  Game g(SpeakerLayout::Mono);
  g.Add("s", "SFX");
  auto id = g.audio.PlayEvent("s", {5, 0, 0}).Value();
  g.Step(0.01f);
  const float right = g.Peak();
  g.audio.SetVoicePosition(id, {-5, 0, 0});
  g.Step(0.01f);
  CHECK(right > 0.01f);
  CHECK(g.Peak() == Approx(right).epsilon(0.01));
}

TEST_CASE("Reverbs surround the listener", "[surround][reverb]") {
  Game g(SpeakerLayout::Surround51);
  g.Add("hit", "SFX", 1, 1, "short.wav");
  SECTION("reverb bus") {
    REQUIRE(g.audio.CreateReverbBus("hall", ReverbPreset::Hall));
  }
  SECTION("convolution") {
    std::vector<float> ir(kRate / 2);
    for (std::size_t i = 0; i < ir.size(); ++i)
      ir[i] = i % 97 ? 0 : 0.5f;
    g.files["ir.wav"] = Wav(ir);
    REQUIRE(g.audio.CreateConvolutionReverb("echo", "ir.wav"));
    g.audio.SetConvolutionReverbWet("echo", 1);
    g.audio.SetConvolutionReverbEnabled("echo", true);
  }
  // Behind the listener: also proves that the rear feeds the reverb
  REQUIRE(g.audio.PlayEvent("hit", {0, 0, 2}));
  g.Step(0.01f);
  g.Render(5120); // past the dry sound
  const auto s = Speakers(g);
  for (int c : {FL, FR, SL, SR})
    CHECK(s[c] > 0.3f);
  CHECK(s[C] == 0);
  CHECK(s[LFE] == 0);
}

TEST_CASE("Important reverb zones replace the ones around them", "[reverb]") {
  Game g;
  for (const char *name : {"hall", "cave"})
    REQUIRE(g.audio.CreateReverbBus(name, 0.5f, 0.5f, 1.0f, 1.0f));
  const auto level = [&](const char *name) {
    const auto handle = g.audio.GetReverbBus(name).Value()->GetBusHandle();
    return g.Engine().getFilterParameter(handle, 1, 0); // its fader
  };
  const auto moveTo = [&](float x) {
    g.audio.SetListenerPosition(g.listener, x, 0, 0);
    g.Step(0.01f);
    g.Render(kRate / 4); // finish the fade
  };
  g.audio.AddReverbZone("outer", "hall", {0, 0, 0}, 100, 200, 100);

  SECTION("higher priority wins and crossfades") {
    g.audio.AddReverbZone("inner", "cave", {0, 0, 0}, 10, 20, 200);
    moveTo(0);
    CHECK(level("cave") == Level(1));
    CHECK(level("hall") == Level(0));
    moveTo(15);
    CHECK(level("cave") > 0.1f);
    CHECK(level("cave") < 0.9f);
    CHECK(level("cave") + level("hall") == Level(1));
    moveTo(50);
    CHECK(level("cave") == Level(0));
    CHECK(level("hall") == Level(1));
  }
  SECTION("equal priorities play together") {
    g.audio.AddReverbZone("inner", "cave", {0, 0, 0}, 10, 20, 100);
    moveTo(0);
    CHECK(level("cave") == Level(1));
    CHECK(level("hall") == Level(1));
  }
  SECTION("a lower priority zone on the same bus fills the rest") {
    g.audio.AddReverbZone("inner", "hall", {0, 0, 0}, 10, 20, 200);
    moveTo(15);
    CHECK(level("hall") == Level(1));
  }
}

TEST_CASE("Profiler measures the time spent mixing", "[profiler]") {
  // Takes at least 3 ms for each block of 11.6 ms
  struct Slow : SoLoud::Filter {
    struct Instance : SoLoud::FilterInstance {
      Instance() { initParams(1); }
      void filter(float *, unsigned int, unsigned int, float, double) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
      }
    };
    SoLoud::FilterInstance *createInstance() override { return new Instance; }
  } slow;
  Game g;
  CHECK(g.audio.GetStats().cpuUsage == 0);
  g.Render(kRate / 2);
  CHECK(g.audio.GetStats().cpuUsage > 0);
  g.Engine().setGlobalFilter(3, &slow);
  g.Render(kRate);
  CHECK(g.audio.GetStats().cpuUsage >= 25);
  g.Engine().setGlobalFilter(3, nullptr);
}

TEST_CASE("Profiler counts the audio in memory", "[profiler]") {
  Game g;
  g.Add("s", "SFX", 1, 1, "short.wav");
  const std::size_t sound = Square(0.05f).size() * sizeof(float);
  CHECK(g.audio.GetStats().memoryUsed == 0);
  REQUIRE(g.audio.PlayEvent("s"));
  REQUIRE(g.audio.PlayEvent("s"));
  g.Step(0.01f);
  CHECK(g.audio.GetStats().memoryUsed == 2 * sound);
  g.Render(kRate / 5);
  g.Step(0.02f); // finished sounds are released
  CHECK(g.audio.GetStats().memoryUsed == 0);
  REQUIRE(g.audio.CreateConvolutionReverb("ir", "short.wav"));
  CHECK(g.audio.GetStats().memoryUsed >= sound);
}

// Hidden: opens the real audio device, silently.
TEST_CASE("5.1 and 7.1 open on the audio device", "[.resource-device]") {
  for (const auto layout :
       {SpeakerLayout::Surround51, SpeakerLayout::Surround71}) {
    AudioManager audio;
    if (!audio.Init(layout))
      SKIP("No native audio device");
    static_cast<SoLoud::Soloud *>(audio.GetNativeEngine().ptr)
        ->setGlobalVolume(0);
    CHECK(audio.GetSpeakerLayout() == layout);
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    CHECK(audio.GetStats().cpuUsage > 0); // the device asks for audio
  }
}
