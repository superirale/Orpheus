// End-to-end mixing tests: they compare output levels against a full-volume
// reference.
#include "mixing_harness.h"
#include <catch2/generators/catch_generators.hpp>

using namespace MixTest;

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
    auto id = g.audio.PlayEvent("sfx", {0, 0, -50.5f}); // midway from 1 to 100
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
    CHECK(g.Sounds().size() == 1);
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
  CHECK(g.Sounds().size() == 1);
  CHECK_FALSE(g.GetBus("SFX")->HasActiveHandles());
  CHECK(g.GetBus("Music")->HasActiveHandles());
  g.Step(0.05f);
  CHECK(g.Sounds().size() == 1);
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

TEST_CASE("Only sounds count as playing, not buses or reverbs", "[mixing]") {
  Game g;
  g.Add("sfx", "SFX");
  g.Add("tune", "Music");
  REQUIRE(g.audio.CreateReverbBus("hall", ReverbPreset::Hall));
  g.Render(512);
  CHECK(g.audio.GetPlayingSoundCount() == 0);

  const auto handle = g.audio.PlayEventDirect("sfx");
  REQUIRE(handle);
  REQUIRE(g.audio.PlayEvent("sfx"));
  REQUIRE(g.audio.GetMusicManager().TryPlaySegment("tune", 0));
  g.Step(0.01f);
  CHECK(g.audio.GetPlayingSoundCount() == 3);
  CHECK(g.audio.GetPlayingSoundCount() == g.Sounds().size());

  g.audio.StopSound(handle.Value());
  CHECK_FALSE(g.audio.IsSoundPlaying(handle.Value()));
  CHECK(g.audio.GetPlayingSoundCount() == 2);
}

TEST_CASE("Output volume scales everything at once", "[mixing]") {
  const float ref = Reference();
  Game g;
  g.Add("sfx", "SFX");
  CHECK(g.audio.GetOutputVolume() == 1.0f);
  REQUIRE(g.audio.PlayEvent("sfx"));
  g.Step(0.01f);
  g.audio.SetOutputVolume(0.5f);
  CHECK(g.audio.GetOutputVolume() == 0.5f);
  CHECK(g.Peak() / ref == Level(0.5f));
  g.audio.SetOutputVolume(-1.0f);
  CHECK(g.audio.GetOutputVolume() == 0.0f);
  CHECK(g.Peak() == Level(0));
}

TEST_CASE("Direct sounds take volume, pan and looping", "[mixing]") {
  const float ref = Reference();
  Game g;
  g.Add("sfx", "SFX", 0.8f);
  g.Add("blip", "SFX", 1, 1, "short.wav");

  const auto sfx = g.audio.PlayEventDirect("sfx");
  REQUIRE(sfx);
  const auto handle = sfx.Value();
  CHECK(g.audio.IsSoundPlaying(handle));
  CHECK(g.audio.GetSoundVolume(handle) == Approx(0.8f));
  g.audio.SetSoundVolume(handle, 0.5f);
  CHECK(g.audio.GetSoundVolume(handle) == Approx(0.5f));
  CHECK(g.Peak() / ref == Level(0.5f));

  g.audio.SetSoundPan(handle, -1.0f);
  CHECK(g.Peak(1) == Level(0));
  CHECK(g.Peak(0) > 0.01f);

  const auto blip = g.audio.PlayEventDirect("blip");
  REQUIRE(blip);
  SECTION("ends") {
    g.Render(8192); // more than its 0.05 s
    CHECK_FALSE(g.audio.IsSoundPlaying(blip.Value()));
    CHECK(g.audio.GetSoundVolume(blip.Value()) == 0.0f);
  }
  SECTION("loops") {
    g.audio.SetSoundLooping(blip.Value(), true);
    g.Render(8192);
    CHECK(g.audio.IsSoundPlaying(blip.Value()));
  }
}

TEST_CASE("Backend info describes the opened output", "[mixing]") {
  Game g;
  const auto info = g.audio.GetBackendInfo();
  CHECK_FALSE(info.name.empty());
  CHECK(info.sampleRate == kRate);
  CHECK(info.channels == 2);
}

TEST_CASE("Output and sound calls are safe before Init", "[mixing]") {
  AudioManager audio;
  CHECK(audio.GetOutputVolume() == -1.0f);
  CHECK(audio.GetBackendInfo().name.empty());
  CHECK(audio.GetPlayingSoundCount() == 0);
  CHECK_FALSE(audio.IsSoundPlaying(1));
  audio.SetOutputVolume(0.5f);
  audio.StopSound(1);
  audio.SetSoundVolume(1, 0.5f);
  audio.SetSoundPan(1, 0.5f);
  audio.SetSoundLooping(1, true);
  CHECK(audio.GetSoundVolume(1) == 0.0f);
}

TEST_CASE("CheckSound decodes without playing", "[mixing]") {
  const auto wav = Wav(Square(0.1f));
  const bool stream = GENERATE(false, true);
  CHECK(AudioManager::CheckSound(wav.data(), wav.size(), stream));

  const std::vector<unsigned char> junk(256, 0x5a);
  const auto bad = AudioManager::CheckSound(junk.data(), junk.size(), stream);
  REQUIRE_FALSE(bad);
  CHECK(bad.GetError().Code() == ErrorCode::InvalidFormat);

  CHECK_FALSE(AudioManager::CheckSound(nullptr, 0, stream));
}
