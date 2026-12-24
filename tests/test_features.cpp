// Tests of the spatial, dynamics, reverb, HDR and codec features. They check
// the audio that comes out, not just the settings.
#include "include/ReverbBus.h"
#include "mixing_harness.h"
#include <numeric>
#include <soloud_wav.h>

using namespace MixTest;

namespace {
float Rms(const std::vector<float> &out, std::size_t from = 0) {
  double sum = 0;
  for (std::size_t i = from; i < out.size(); ++i)
    sum += static_cast<double>(out[i]) * out[i];
  return static_cast<float>(std::sqrt(sum / static_cast<double>(out.size() - from)));
}
double Position(Game &g) {
  REQUIRE(g.Sounds().size() == 1);
  return g.Engine().getStreamPosition(g.Sounds()[0]);
}
std::vector<float> Sine(float seconds, float level, float hz, int rate) {
  std::vector<float> signal(static_cast<std::size_t>(seconds * static_cast<float>(rate)));
  for (std::size_t i = 0; i < signal.size(); ++i)
    signal[i] = level * static_cast<float>(std::sin(
                            2 * 3.14159265358979 * hz * static_cast<double>(i) / rate));
  return signal;
}
} // namespace

// ---------------------------------------------------------------- voices

TEST_CASE("A stolen sound resumes where it would be by now", "[voices]") {
  Game g;
  g.Add("bed", "SFX", 0.8f, 1.5f);
  g.Add("hit", "SFX", 1, 1, "short.wav");
  g.audio.SetMaxVoices(1);
  REQUIRE(g.audio.PlayEvent("bed", {0, 0, -50}));
  g.Render(kRate / 2);
  g.Step(0.01f);
  const double before = Position(g);
  CHECK(before == Approx(0.75).margin(0.03)); // 0.5 s at 1.5x

  REQUIRE(g.audio.PlayEvent("hit"));
  CHECK(g.audio.GetVirtualVoiceCount() == 1);
  g.Step(1.0f); // the clock runs while "hit" holds the slot
  g.Render(kRate / 10); // "hit" ends
  g.Step(0.03f);
  CHECK(g.audio.GetRealVoiceCount() == 1);
  CHECK(Position(g) == Approx(before + 1.03 * 1.5).margin(0.06));
  CHECK(g.Pitch() == Approx(1.5f));
}

TEST_CASE("A stolen sound that would have ended does not come back",
          "[voices]") {
  Game g;
  g.Add("boom", "SFX", 1, 1, "short.wav");
  g.Add("near", "SFX");
  g.audio.SetMaxVoices(1);
  int fired = 0;
  auto boom = g.audio.PlayEvent("boom", {0, 0, -50});
  REQUIRE(boom);
  g.audio.AddMarker(boom.Value(), 0.03f, "late", [&] { ++fired; });
  REQUIRE(g.audio.PlayEvent("near"));
  CHECK(g.audio.GetVirtualVoiceCount() == 1);
  g.Step(0.1f);
  CHECK(g.audio.GetVirtualVoiceCount() == 0);
  CHECK(fired == 1); // markers still run while the voice is silent
}

TEST_CASE("Virtual playlists move on to the next sound", "[voices]") {
  Game g;
  EventDescriptor ed;
  ed.name = "list";
  ed.bus = "SFX";
  ed.sounds = {"short.wav", "long.wav"};
  ed.playlistMode = PlaylistMode::Sequential;
  g.audio.RegisterEvent(ed);
  g.audio.SetListenerPosition(g.listener, 500, 0, 0); // out of earshot
  REQUIRE(g.audio.PlayEvent("list", {0, 0, 0}));
  g.Step(0.5f);
  CHECK(g.Sounds().empty());
  CHECK(g.audio.GetVirtualVoiceCount() == 1);
  g.audio.SetListenerPosition(g.listener, 0, 0, 0);
  g.Step(0.02f);
  CHECK(Position(g) == Approx(0.45).margin(0.05)); // in long.wav
}

TEST_CASE("Missing files do not leave virtual voices behind", "[voices]") {
  Game g;
  g.Add("bad", "SFX", 1, 1, "missing.wav");
  g.Add("near", "SFX");
  g.audio.SetMaxVoices(1);
  REQUIRE(g.audio.PlayEvent("near"));
  REQUIRE(g.audio.PlayEvent("bad", {0, 0, -50})); // no slot: starts virtual
  g.Step(0.01f);
  CHECK(g.audio.GetActiveVoiceCount() == 1);
}

TEST_CASE("Every pooled voice is mixed", "[voices]") {
  Game g; // SoLoud alone would stop at 16
  g.Add("quiet", "SFX", 0.02f);
  REQUIRE(g.audio.PlayEvent("quiet"));
  g.Step(0.01f);
  const float one = g.Peak();
  for (int i = 0; i < 29; ++i)
    REQUIRE(g.audio.PlayEvent("quiet"));
  g.Step(0.01f);
  // Same waveform, but the later ones start mid-cycle: compare energy bounds
  CHECK(g.Sounds().size() == 30);
  CHECK(g.Engine().getActiveVoiceCount() >= 30);
  CHECK(g.Peak() > one * 20);
}

// ---------------------------------------------------------------- panning

TEST_CASE("Positional sounds pan with the listener's orientation",
          "[panning]") {
  // A centered sound plays at cos(45 deg) in both channels
  const float full = Reference() * std::sqrt(2.0f) * 0.9f;
  Game g;
  g.Add("sfx", "SFX");
  auto id = g.audio.PlayEvent("sfx", {10, 0, 0}); // right of a -z listener
  REQUIRE(id);
  const float nearly = full * 0.9f; // some distance attenuation
  CHECK(g.Peak(1) > nearly); // correct before the first Update
  CHECK(g.Peak(0) < 0.001f);

  g.audio.SetVoicePosition(id.Value(), {-10, 0, 0});
  g.Step(0.01f);
  CHECK(g.Peak(0) > nearly);
  CHECK(g.Peak(1) < 0.001f);

  g.audio.SetListenerOrientation(g.listener, {0, 0, 1}, {0, 1, 0}); // turn round
  g.Step(0.01f);
  CHECK(g.Peak(0) < 0.001f);
  CHECK(g.Peak(1) > nearly);

  g.audio.SetVoicePosition(id.Value(), {0, 0, 10}); // ahead
  g.Step(0.01f);
  CHECK(g.Peak(0) == Approx(g.Peak(1)).epsilon(0.01));

  g.audio.SetVoicePosition(id.Value(), {0.1f, 0, 0}); // almost on top
  g.Step(0.01f);
  CHECK(g.Peak(0) == Approx(g.Peak(1)).epsilon(0.25));
}

// --------------------------------------------------------------- dynamics

TEST_CASE("Bus compressor reduces only its own bus", "[dynamics]") {
  Game g;
  g.files["loud.wav"] = Wav(Square(5, 0.8f));
  g.Add("loud", "SFX", 1, 1, "loud.wav");
  REQUIRE(g.audio.PlayEvent("loud"));
  g.Step(0.01f);
  const float before = Rms(g.Render(4096));
  CompressorSettings settings;
  settings.threshold = -20;
  settings.ratio = 4;
  settings.attackMs = 1;
  g.audio.SetBusCompressor("Music", settings);
  g.audio.SetBusCompressorEnabled("Music", true);
  g.Render(kRate / 4);
  CHECK(Rms(g.Render(4096)) == Approx(before).epsilon(0.02));

  g.audio.SetBusCompressor("SFX", settings);
  g.audio.SetBusCompressorEnabled("SFX", true);
  g.Render(kRate / 4);
  // The bus carries 0.8 * cos(45 deg) = -4.95 dB: 15.05 dB over, 3/4 removed
  const float expected = std::pow(10.0f, -15.05f * 0.75f / 20);
  CHECK(Rms(g.Render(4096)) / before == Approx(expected).epsilon(0.05));
  CHECK(g.GetBus("SFX")->GetCompressorGainReduction() ==
        Approx(11.3f).margin(0.3));

  settings.makeupGain = 6;
  g.audio.SetBusCompressor("SFX", settings);
  g.Render(kRate / 4);
  CHECK(Rms(g.Render(4096)) / before == Approx(expected * 2).epsilon(0.06));
}

TEST_CASE("Limiter output never exceeds the threshold", "[dynamics]") {
  Compressor limiter(48000);
  CompressorSettings settings;
  settings.threshold = -6;
  settings.limiterMode = true;
  settings.attackMs = 1;
  limiter.SetSettings(settings);
  limiter.SetEnabled(true);
  std::vector<float> stereo(2 * 1000, 0.1f);
  std::fill(stereo.begin() + 500, stereo.begin() + 1000, 1.0f); // left only
  limiter.ProcessPlanar(stereo.data(), 1000, 2);
  for (float s : stereo)
    REQUIRE(std::abs(s) <= 0.5012f);
  CHECK(stereo[1400] == Approx(0.1f));  // untouched before the peak
  CHECK(stereo[1999] < 0.06f);          // right follows left: linked gain
}

// ---------------------------------------------------------------- reverb

TEST_CASE("Convolution reverb plays the impulse response", "[reverb]") {
  Game g;
  // An echo 0.1 s later, recorded at another sample rate
  std::vector<float> ir(5000, 0.0f);
  ir[2205] = 0.5f;
  g.files["ir.wav"] = Wav(ir, 22050);
  std::vector<float> click(kRate, 0.0f);
  std::fill(click.begin() + 100, click.begin() + 400, 0.5f);
  g.files["click.wav"] = Wav(click);
  g.Add("click", "SFX", 1, 1, "click.wav");
  CHECK_FALSE(g.audio.CreateConvolutionReverb("bad", "missing.wav"));
  REQUIRE(g.audio.CreateConvolutionReverb("echo", "ir.wav"));
  g.audio.SetConvolutionReverbWet("echo", 1.0f);

  const auto wetEnergy = [&](bool positional) {
    if (positional)
      REQUIRE(g.audio.PlayEvent("click", {0, 0, -1}));
    else
      REQUIRE(g.audio.PlayEvent("click"));
    g.Step(0.01f);
    const auto out = g.Render(kRate / 2);
    return Rms(out, 2 * 2048); // after the dry click
  };
  CHECK(wetEnergy(true) < 1e-5f); // off by default
  g.Render(kRate);
  g.audio.SetConvolutionReverbEnabled("echo", true);
  CHECK(wetEnergy(false) < 1e-5f); // 2D sounds stay dry
  g.Render(kRate);
  g.Step(0.01f);

  REQUIRE(g.audio.PlayEvent("click", {0, 0, -1}));
  g.Step(0.01f);
  const auto out = g.Render(kRate / 2);
  const auto peakAt = [&](std::size_t from, std::size_t to) {
    std::size_t best = from;
    for (std::size_t i = from; i < to; ++i)
      if (std::abs(out[2 * i]) > std::abs(out[2 * best]) + 1e-4f)
        best = i;
    return best;
  };
  const auto dry = peakAt(0, 2048), echo = peakAt(2048, 20000);
  // Resampled to 44.1 kHz the impulse is {0.5, 1, 0.5}, scaled to unit energy
  CHECK(std::abs(out[2 * echo]) ==
        Approx(std::abs(out[2 * dry]) * 2 / std::sqrt(1.5f)).epsilon(0.05));
  const double delay = static_cast<double>(echo - dry) / kRate;
  CHECK(delay > 0.099);
  CHECK(delay < 0.1 + 1100.0 / kRate); // plus one block of latency
}

TEST_CASE("Convolution matches the direct sum", "[reverb]") {
  std::vector<float> ir(3000), input(6000);
  unsigned int seed = 1;
  const auto noise = [&] {
    seed = seed * 1103515245u + 12345u;
    return static_cast<float>((seed >> 16) & 0x7fff) / 16384.0f - 1.0f;
  };
  for (auto &v : ir)
    v = noise();
  for (auto &v : input)
    v = noise();
  ConvolutionReverb reverb(kRate);
  REQUIRE(reverb.SetImpulseResponse(ir.data(), ir.size(), 1, kRate));
  reverb.SetWet(1);
  reverb.SetEnabled(true);
  const float scale = 1 / std::sqrt(std::inner_product(ir.begin(), ir.end(),
                                                       ir.begin(), 0.0f));
  auto output = input;
  reverb.Process(output.data(), output.size());
  const std::size_t latency = ConvolutionReverb::BLOCK_SIZE - 1;
  for (std::size_t n = latency; n < output.size(); n += 97) {
    double expected = 0;
    for (std::size_t k = 0; k < ir.size() && k <= n - latency; ++k)
      expected += static_cast<double>(ir[k]) * input[n - latency - k];
    REQUIRE(output[n] == Approx(expected * scale).margin(0.001));
  }
}

TEST_CASE("Reverb buses add a tail that follows zones and bus volume",
          "[reverb]") {
  Game g;
  g.Add("hit", "SFX", 1, 1, "short.wav");
  REQUIRE(g.audio.CreateReverbBus("hall", ReverbPreset::Hall));
  const auto tail = [&] {
    g.Render(6 * kRate); // let the previous tail fade
    g.Step(0.01f);
    REQUIRE(g.audio.PlayEvent("hit", {0, 0, -1}));
    g.Step(0.01f);
    return Rms(g.Render(kRate / 2), 2 * 4096);
  };
  const float free = tail();
  CHECK(free > 0.0005f);

  g.audio.AddReverbZone("zone", "hall", {100, 0, 0}, 10, 20);
  g.Step(0.01f);
  CHECK(tail() < free * 0.01f); // the listener is outside
  g.audio.RemoveReverbZone("zone");
  g.audio.AddReverbZone("here", "hall", {0, 0, 0}, 10, 20);
  g.Step(0.01f);
  CHECK(tail() == Approx(free).epsilon(0.1));

  g.GetBus("SFX")->SetVolume(0);
  CHECK(tail() < free * 0.01f); // muting the bus mutes its reverb
  g.GetBus("SFX")->SetVolume(1);
  g.GetBus("Master")->SetVolume(0);
  CHECK(tail() == Approx(0).margin(1e-6));
  g.GetBus("Master")->SetVolume(1);
  CHECK(tail() == Approx(free).epsilon(0.1)); // nothing piled up meanwhile

  g.audio.CreateSnapshot("dry");
  g.audio.SetSnapshotReverbParams("dry", "hall", 0, 0.5f, 0.5f, 1);
  REQUIRE(g.audio.ApplySnapshot("dry", 0));
  CHECK(tail() < free * 0.01f);
}

TEST_CASE("Buses and reverbs may outlive the AudioManager", "[reverb]") {
  std::shared_ptr<Bus> bus;
  std::shared_ptr<ReverbBus> reverb;
  {
    Game g;
    g.Add("sfx", "SFX");
    REQUIRE(g.audio.CreateReverbBus("hall", ReverbPreset::Hall));
    REQUIRE(g.audio.PlayEvent("sfx", {0, 0, -1}));
    bus = g.GetBus("SFX");
    reverb = g.audio.GetReverbBus("hall").Value();
  }
  bus->SetVolume(0.5f);
  bus->Update(0.01f);
  bus->SetCompressorEnabled(true);
  CHECK_FALSE(bus->HasActiveHandles());
  reverb->SetWet(0.5f, 1.0f);
}

TEST_CASE("Audio works again after Shutdown and Init", "[mixing]") {
  Game g;
  g.audio.CreateBus("Extra");
  g.Add("sfx", "Extra");
  REQUIRE(g.audio.CreateReverbBus("hall", ReverbPreset::Hall));
  REQUIRE(g.audio.PlayEvent("sfx"));
  g.audio.Shutdown();
  REQUIRE(g.audio.InitHeadless(kRate, 512));
  g.Step(0.02f);
  REQUIRE(g.audio.PlayEvent("sfx", {0, 0, -1}));
  g.Step(0.01f);
  CHECK(g.Peak() > 0.05f);
}

TEST_CASE("Buses recover when every engine voice is stopped", "[mixing]") {
  const float ref = Reference();
  Game g;
  g.Add("sfx", "SFX");
  g.Engine().stopAll();
  REQUIRE(g.audio.PlayEvent("sfx"));
  g.Step(0.01f);
  CHECK(g.Peak() / ref == Level(1));
}

// ------------------------------------------------------------------ zones

TEST_CASE("Box and polygon zones use their real shape", "[zones]") {
  const float ref = Reference();
  Game g;
  g.Add("zone", "SFX");
  const auto levelAt = [&](Vector3 p) {
    g.audio.SetListenerPosition(g.listener, p);
    g.Step(0.02f);
    return g.Peak() / ref;
  };
  SECTION("box") {
    g.audio.AddBoxZone("zone", {-50, -1, -2}, {50, 1, 2}, 4);
    CHECK(levelAt({49, 0, 0}) == Level(1));
    CHECK(levelAt({0, 0, 4}) == Level(0.5f)); // 2 of 4 units outside
    CHECK(levelAt({0, 0, 10}) == Level(0));   // inside the bounding sphere
    g.audio.SetZonePosition("zone", {0, 0, 10});
    CHECK(levelAt({0, 0, 10}) == Level(1));
  }
  SECTION("polygon") { // L shape; the notch is at x > 10, z > 10
    g.audio.AddPolygonZone(
        "zone", {{0, 0}, {40, 0}, {40, 10}, {10, 10}, {10, 40}, {0, 40}}, 0, 5,
        4);
    CHECK(levelAt({5, 1, 35}) == Level(1));
    CHECK(levelAt({35, 1, 5}) == Level(1));
    CHECK(levelAt({25, 1, 25}) == Level(0));
    CHECK(levelAt({12, 1, 30}) == Level(0.5f));
    CHECK(levelAt({5, 7, 5}) == Level(0.5f)); // above
  }
  SECTION("degenerate polygon is ignored") {
    g.audio.AddPolygonZone("zone", {{0, 0}, {1, 1}}, 0, 5, 4);
    CHECK(g.audio.GetZone("zone") == nullptr);
  }
}

// ------------------------------------------------------------ ray tracing

TEST_CASE("Ray tracing muffles blocked sounds", "[raytracing]") {
  const float ref = Reference();
  Game g;
  g.Add("sfx", "SFX");
  bool wall = false;
  // A wall across z = -5, open above y = 3, with a reflecting ceiling at y = 6
  g.audio.SetGeometryCallback([&](const AcousticVector &o,
                                  const AcousticVector &d, float maxDistance) {
    RayHit best;
    best.distance = maxDistance;
    const auto plane = [&](float t, AcousticVector normal, auto &&inside) {
      const AcousticVector p = o + d * t;
      if (t > 0.0001f && t < best.distance && inside(p)) {
        best.hit = true;
        best.distance = t;
        best.point = p;
        best.normal = normal;
        best.material = AcousticMaterial::Carpet();
      }
    };
    if (wall && d.z != 0)
      plane((-5 - o.z) / d.z, {0, 0, d.z > 0 ? -1.0f : 1.0f},
            [](const AcousticVector &p) { return p.y < 3; });
    if (d.y > 0)
      plane((6 - o.y) / d.y, {0, -1, 0},
            [](const AcousticVector &) { return true; });
    return best;
  });
  g.audio.SetRayCount(1024);
  REQUIRE(g.audio.PlayEvent("sfx", {0, 0, -10}));
  g.Step(0.02f);
  const float open = g.Peak() / ref;
  wall = true;
  g.Step(1.0f);
  CHECK(g.Peak() / ref == Approx(open).epsilon(0.05)); // off by default

  g.audio.SetRayTracingEnabled(true);
  g.Step(1.0f);
  const float blocked = g.Peak() / ref;
  CHECK(blocked < open * 0.95f);
  CHECK(blocked > 0.001f); // the ceiling still carries some of it
  const float cutoff = g.Engine().getFilterParameter(g.Sounds()[0], 0, 2);
  CHECK(cutoff < 20000);

  wall = false;
  g.Step(1.0f);
  CHECK(g.Peak() / ref == Approx(open).epsilon(0.05));

  // A closed box around the source lets nothing out
  g.audio.SetGeometryCallback(
      [](const AcousticVector &, const AcousticVector &d, float) {
        RayHit hit;
        hit.hit = true;
        hit.distance = 1;
        hit.point = {0, 0, -10};
        hit.normal = d * -1.0f;
        return hit;
      });
  g.Step(1.0f);
  CHECK(g.Peak() / ref == Level(0));
}

TEST_CASE("Occlusion updates every voice", "[occlusion]") {
  Game g;
  g.Add("a", "SFX");
  std::map<float, int> queries;
  g.audio.SetOcclusionQueryCallback(
      [&](const Vector3 &source, const Vector3 &) {
        ++queries[source.x];
        return std::vector<OcclusionHit>{};
      });
  for (float x : {1.0f, 2.0f, 3.0f})
    REQUIRE(g.audio.PlayEvent("a", {x, 0, 0}));
  g.Step(1.0f);
  for (float x : {1.0f, 2.0f, 3.0f})
    CHECK(queries[x] >= 9); // 10 per second each
}

// -------------------------------------------------------------------- HDR

TEST_CASE("Loudness follows BS.1770 at any sample rate", "[hdr]") {
  for (int rate : {44100, 48000, 96000}) {
    const auto sine = Sine(1.0f, 1.0f, 997, rate);
    LoudnessAnalyzer mono(static_cast<float>(rate));
    mono.Process(sine.data(), sine.size());
    CHECK(mono.GetMomentaryLUFS() == Approx(-3.01f).margin(0.05));

    auto both = sine;
    both.insert(both.end(), sine.begin(), sine.end());
    LoudnessAnalyzer stereo(static_cast<float>(rate));
    stereo.ProcessPlanar(both.data(), sine.size(), 2);
    CHECK(stereo.GetMomentaryLUFS() == Approx(0.0f).margin(0.05));
  }
}

TEST_CASE("HDR brings both channels to the target loudness", "[hdr]") {
  Game g;
  g.files["sine.wav"] = Wav(Sine(5, 0.1f, 997, kRate));
  g.Add("tone", "SFX", 1, 1, "sine.wav");
  REQUIRE(g.audio.PlayEvent("tone"));
  g.Step(0.01f);
  g.Render(kRate / 2);
  const float before = g.audio.GetShortTermLUFS();
  CHECK(before == Approx(-23.0f).margin(0.3)); // two channels at 0.0707
  const float quiet = g.Peak(0);
  g.audio.SetTargetLoudness(before + 6);
  g.audio.SetHDREnabled(true);
  g.Render(kRate);
  CHECK(g.Peak(0) / quiet == Approx(2.0f).epsilon(0.05));
  CHECK(g.Peak(1) / quiet == Approx(2.0f).epsilon(0.05));
}

TEST_CASE("HDR limits loud peaks without breaking them up", "[hdr]") {
  HDRMixer mixer(kRate);
  mixer.SetEnabled(true);
  mixer.SetTargetLoudness(0);
  auto ramp = Sine(1.0f, 0.99f, 100, kRate);
  mixer.Process(ramp.data(), ramp.size());
  for (int i = 0; i < 20; ++i) {
    ramp = Sine(1.0f, 0.99f, 100, kRate);
    mixer.Process(ramp.data(), ramp.size());
  }
  float jump = 0;
  for (std::size_t i = 1; i < ramp.size(); ++i) {
    REQUIRE(std::abs(ramp[i]) <= 1.0f);
    jump = std::max(jump, std::abs(ramp[i] - ramp[i - 1]));
  }
  CHECK(jump < 0.1f);
}

// ----------------------------------------------------------------- codecs

namespace {
// 440 Hz in the left channel, silence in the right, half a second.
void CheckTone(AudioDecoder &decoder, int rate) {
  const auto &format = decoder.GetFormat();
  CHECK(format.sampleRate == rate);
  REQUIRE(format.channels == 2);
  CHECK(format.duration == Approx(0.5f).margin(0.03));
  std::vector<float> all(2 * format.totalSamples);
  std::size_t frames = 0;
  while (std::size_t n = decoder.Decode(all.data() + 2 * frames, 1000))
    frames += n;
  CHECK(frames == format.totalSamples);
  CHECK(decoder.IsEOF());
  int crossings = 0;
  float left = 0, right = 0;
  for (std::size_t i = frames / 4; i < frames * 3 / 4; ++i) {
    crossings += all[2 * i] < 0 && all[2 * i + 2] >= 0;
    left = std::max(left, std::abs(all[2 * i]));
    right = std::max(right, std::abs(all[2 * i + 1]));
  }
  CHECK(crossings / (0.5 * static_cast<double>(frames) / rate) ==
        Approx(440).epsilon(0.02));
  CHECK(left > 0.2f);
  CHECK(right < left * 0.1f);

  REQUIRE(decoder.Seek(0.25f));
  CHECK_FALSE(decoder.IsEOF());
  float sample[2];
  REQUIRE(decoder.Decode(sample, 1) == 1);
  CHECK(sample[0] == all[2 * static_cast<std::size_t>(rate / 4)]);
}
} // namespace

TEST_CASE("Vorbis files are really decoded", "[codec]") {
  AudioManager audio;
  auto decoder = audio.CreateDecoder(ORPHEUS_TEST_DATA "/tone.ogg");
  REQUIRE(decoder);
  CHECK(decoder->GetCodec() == AudioCodec::Vorbis);
  CheckTone(*decoder, 44100);
  CHECK_FALSE(audio.CreateDecoder(ORPHEUS_TEST_DATA "/missing.ogg"));
  CHECK_FALSE(VorbisDecoder().Open(__FILE__));
}

TEST_CASE("Opus files are decoded, or refused without support", "[codec]") {
  AudioManager audio;
  auto decoder = audio.CreateDecoder(ORPHEUS_TEST_DATA "/tone.opus");
  EventDescriptor ed;
  ed.name = "opus";
  ed.path = ORPHEUS_TEST_DATA "/tone.opus";
  audio.RegisterEvent(ed);
  REQUIRE(audio.InitHeadless(kRate, 512));
  auto played = audio.PlayEvent("opus");
  if (!OpusDecoder::IsSupported()) {
    CHECK_FALSE(decoder);
    REQUIRE_FALSE(played);
    CHECK(played.GetError().Message().find("ORPHEUS_ENABLE_OPUS") !=
          std::string::npos);
    return;
  }
  REQUIRE(decoder);
  CHECK(decoder->GetCodec() == AudioCodec::Opus);
  CheckTone(*decoder, 48000);
  REQUIRE(played);
  auto &engine = *static_cast<SoLoud::Soloud *>(audio.GetNativeEngine().ptr);
  std::vector<float> out(2 * 4096);
  engine.mix(out.data(), 4096);
  CHECK(Rms(out) > 0.05f);
}
