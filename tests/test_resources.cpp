#include "include/AudioManager.h"
#include "include/Event.h"
#include "include/MusicManager.h"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <climits>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <soloud.h>
#include <stdexcept>
#include <vector>

using namespace Orpheus;
namespace {
struct Stats {
  int alive = 0, opens = 0, seeks = 0, reads = 0;
};
class MemoryReader : public ResourceReader {
public:
  MemoryReader(std::shared_ptr<const std::vector<unsigned char>> bytes,
               std::shared_ptr<Stats> stats)
      : bytes_(std::move(bytes)), stats_(std::move(stats)) {
    ++stats_->alive;
  }
  ~MemoryReader() override { --stats_->alive; }
  std::size_t Read(unsigned char *out, std::size_t bytes) noexcept override {
    ++stats_->reads;
    const auto count =
        std::min({bytes, bytes_->size() - offset_, std::size_t(17)});
    std::memcpy(out, bytes_->data() + offset_, count);
    offset_ += count;
    return count;
  }
  bool Seek(std::uint64_t at) noexcept override {
    ++stats_->seeks;
    if (at > bytes_->size())
      return false;
    offset_ = static_cast<std::size_t>(at);
    return true;
  }
  std::uint64_t Position() const noexcept override { return offset_; }
  std::uint64_t Size() const noexcept override { return bytes_->size(); }

private:
  std::shared_ptr<const std::vector<unsigned char>> bytes_;
  std::shared_ptr<Stats> stats_;
  std::size_t offset_ = 0;
};
std::vector<unsigned char> Wave() {
  std::vector<unsigned char> data(44 + 8000);
  const auto word = [&](int at, unsigned int value, int count) {
    for (int i = 0; i < count; ++i)
      data[at + i] = static_cast<unsigned char>(value >> (8 * i));
  };
  std::memcpy(data.data(), "RIFF", 4);
  word(4, data.size() - 8, 4);
  std::memcpy(data.data() + 8, "WAVEfmt ", 8);
  word(16, 16, 4);
  word(20, 1, 2);
  word(22, 1, 2);
  word(24, 16000, 4);
  word(28, 32000, 4);
  word(32, 2, 2);
  word(34, 16, 2);
  std::memcpy(data.data() + 36, "data", 4);
  word(40, 8000, 4);
  for (int i = 44; i < int(data.size()); i += 2)
    word(i, (i / 2) % 32 < 16 ? 4000 : 61536, 2);
  return data;
}
struct Assets {
  std::shared_ptr<Stats> stats = std::make_shared<Stats>();
  std::map<std::string, std::shared_ptr<const std::vector<unsigned char>>>
      files;
  void Put(const std::string &path, std::vector<unsigned char> bytes) {
    files[path] =
        std::make_shared<const std::vector<unsigned char>>(std::move(bytes));
  }
  ResourceProvider Provider() const {
    return [files = files, stats = stats](const std::string &path)
               -> Result<std::unique_ptr<ResourceReader>> {
      auto it = files.find(path);
      if (it == files.end())
        return Error(ErrorCode::FileNotFound, "not packaged");
      ++stats->opens;
      std::unique_ptr<ResourceReader> reader =
          std::make_unique<MemoryReader>(it->second, stats);
      return reader;
    };
  }
};
struct Mixer {
  SoLoud::Soloud engine;
  Mixer() {
    const auto status = engine.init(SoLoud::Soloud::CLIP_ROUNDOFF,
                                    SoLoud::Soloud::NULLDRIVER, 16000, 512, 2);
    if (status == SoLoud::NOT_IMPLEMENTED)
      SKIP("System SoLoud lacks the null mixer backend; use fetched SoLoud for "
           "these tests");
    REQUIRE(status == SoLoud::SO_NO_ERROR);
  }
  ~Mixer() { engine.deinit(); }
  bool Mix(int frames = 512) {
    std::vector<float> samples(frames * 2);
    engine.mix(samples.data(), frames);
    return std::any_of(samples.begin(), samples.end(),
                       [](float n) { return n != 0; });
  }
};
EventDescriptor Descriptor(const std::string &name, const std::string &path,
                           bool stream = false) {
  EventDescriptor event;
  event.name = name;
  event.path = path;
  event.stream = stream;
  return event;
}
} // namespace

TEST_CASE("Virtual bank uses the configured reader and preserves disk defaults",
          "[resource]") {
  Assets assets;
  const std::string json = R"([{"name":"footstep","sound":"apk/step.wav"}])";
  assets.Put("apk/bank.json", {json.begin(), json.end()});
  SoundBank bank;
  bank.SetResourceProvider(assets.Provider());
  REQUIRE(bank.LoadFromJsonFile("apk/bank.json"));
  REQUIRE(bank.FindEvent("footstep").Value().path == "apk/step.wav");
  REQUIRE(assets.stats->alive == 0);
  auto missing = bank.LoadFromJsonFile("apk/missing.json");
  REQUIRE_FALSE(missing);
  REQUIRE(missing.GetError().Message().find("apk/missing.json") !=
          std::string::npos);
  REQUIRE_FALSE(bank.LoadFromJson("{}"));
  REQUIRE_FALSE(bank.LoadFromJson("["));
  REQUIRE_FALSE(
      bank.LoadFromJson(R"([{"name":"partial","sound":"apk/step.wav"},{}])"));
  REQUIRE_FALSE(bank.FindEvent("partial"));
  AudioManager manager;
  manager.SetResourceProvider(assets.Provider());
  REQUIRE(manager.LoadEventsFromFile("apk/bank.json"));
  REQUIRE(manager.LoadEventsFromJson(json));

  const auto path =
      std::filesystem::temp_directory_path() / "orpheus-resource-bank.json";
  {
    std::ofstream file(path);
    file << json;
  }
  SoundBank disk;
  REQUIRE(disk.LoadFromJsonFile(path.string()));
  bank.SetResourceProvider({});
  REQUIRE(bank.LoadFromJsonFile(path.string()));
  std::filesystem::remove(path);
}

TEST_CASE(
    "Virtual events decode and streamed readers survive until voices finish",
    "[resource]") {
  Mixer mixer;
  Assets assets;
  assets.Put("apk/tone.wav", Wave());
  SoundBank bank;
  bank.RegisterEvent(Descriptor("short", "apk/tone.wav"));
  bank.RegisterEvent(Descriptor("stream", "apk/tone.wav", true));
  AudioEvent events({&mixer.engine}, bank);
  events.SetResourceProvider(assets.Provider());
  auto shortVoice = events.TryPlay("short");
  REQUIRE(shortVoice);
  REQUIRE(assets.stats->alive == 0);
  auto first = events.TryPlay("stream"),
       second = events.TryPlayFromEvent("apk/tone.wav",
                                        bank.FindEvent("stream").Value());
  REQUIRE(first);
  REQUIRE(second);
  REQUIRE(first.Value() != second.Value());
  REQUIRE(assets.stats->alive == 2);
  // Remove callback-owned asset state; active sources must own their readers.
  events.SetResourceProvider({});
  assets.files.clear();
  REQUIRE(mixer.Mix());
  REQUIRE(mixer.engine.seek(first.Value(), 0.05) == SoLoud::SO_NO_ERROR);
  REQUIRE(mixer.Mix());
  REQUIRE(assets.stats->seeks > 2);
  for (int i = 0; i < 20; ++i)
    mixer.Mix();
  events.Update();
  REQUIRE(assets.stats->alive == 0);
  REQUIRE(mixer.engine.getVoiceCount() == 0);
}

TEST_CASE("Load failures carry paths and do not start silent voices",
          "[resource]") {
  Mixer mixer;
  Assets assets;
  assets.Put("apk/broken.wav", {'b', 'a', 'd'});
  SoundBank bank;
  bank.RegisterEvent(Descriptor("bad", "apk/broken.wav", true));
  AudioEvent events({&mixer.engine}, bank);
  events.SetResourceProvider(assets.Provider());
  auto corrupt = events.TryPlay("bad");
  REQUIRE_FALSE(corrupt);
  REQUIRE(corrupt.GetError().Code() == ErrorCode::InvalidFormat);
  REQUIRE(corrupt.GetError().Message().find("apk/broken.wav") !=
          std::string::npos);
  REQUIRE(corrupt.GetError().Message().find("SoLoud code") !=
          std::string::npos);
  auto missing =
      events.TryPlayFromEvent("apk/missing.wav", bank.FindEvent("bad").Value());
  REQUIRE_FALSE(missing);
  REQUIRE(missing.GetError().Code() == ErrorCode::FileNotFound);
  REQUIRE(assets.stats->alive == 0);
  REQUIRE(mixer.engine.getVoiceCount() == 0);
  events.SetResourceProvider(
      [](const std::string &) -> Result<std::unique_ptr<ResourceReader>> {
        throw std::runtime_error("host open failed");
      });
  auto exception = events.TryPlay("bad");
  REQUIRE_FALSE(exception);
  REQUIRE(exception.GetError().Message().find("host open failed") !=
          std::string::npos);
}

TEST_CASE("Virtual music loops, crossfades and reports queued errors without "
          "losing current music",
          "[resource]") {
  Mixer mixer;
  Assets assets;
  assets.Put("apk/a.wav", Wave());
  assets.Put("apk/b.wav", Wave());
  assets.Put("apk/bad.wav", {'b', 'a', 'd'});
  SoundBank bank;
  for (const auto &name : {"a", "b", "bad"})
    bank.RegisterEvent(Descriptor(name, std::string("apk/") + name + ".wav"));
  MusicManager music({&mixer.engine}, bank);
  music.SetResourceProvider(assets.Provider());
  REQUIRE(music.TryPlaySegment("a", 0));
  REQUIRE(music.IsPlaying());
  for (int i = 0; i < 20; ++i)
    mixer.Mix(); // longer than the fixture: looping must seek
  REQUIRE(music.IsPlaying());
  REQUIRE(assets.stats->alive == 1);
  auto failure = music.TryPlaySegment("bad", .2f);
  REQUIRE_FALSE(failure);
  REQUIRE(music.IsPlaying());
  REQUIRE(assets.stats->alive == 1);
  REQUIRE(music.GetLastError()->Message().find("apk/bad.wav") !=
          std::string::npos);
  REQUIRE(music.TryPlaySegment("b", .1f));
  REQUIRE(assets.stats->alive == 2);
  music.Update(.2f);
  music.Update(0);
  REQUIRE(assets.stats->alive == 1);
  REQUIRE_FALSE(music.GetLastError());
  music.QueueSegment("bad", TransitionSync::Immediate);
  music.Update(0);
  REQUIRE(music.GetLastError());
  REQUIRE(music.IsPlaying());
  music.QueueSegment("a", TransitionSync::NextBeat, .1f);
  music.Update(.6f);
  REQUIRE_FALSE(music.GetLastError());
  REQUIRE(assets.stats->alive == 2);
  REQUIRE(music.TryPlayStinger("a"));
  music.Stop(0);
  REQUIRE_FALSE(music.IsPlaying());
  REQUIRE(assets.stats->alive == 0);
}

TEST_CASE("Disk audio playback still works without a provider", "[resource]") {
  Mixer mixer;
  const auto bytes = Wave();
  const auto path =
      std::filesystem::temp_directory_path() / "orpheus-resource-disk.wav";
  {
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  }
  SoundBank bank;
  bank.RegisterEvent(Descriptor("disk", path.string()));
  AudioEvent events({&mixer.engine}, bank);
  REQUIRE(events.TryPlay("disk"));
  REQUIRE(mixer.Mix());
  events.StopAll();
  MusicManager music({&mixer.engine}, bank);
  REQUIRE(music.TryPlaySegment("disk", 0));
  REQUIRE(mixer.Mix());
  music.Stop(0);
  std::filesystem::remove(path);
}

TEST_CASE("Invalid resource providers fail safely before playback",
          "[resource]") {
  Mixer mixer;
  SoundBank bank;
  bank.RegisterEvent(Descriptor("test", "virtual/test.wav", true));
  AudioEvent events({&mixer.engine}, bank);
  events.SetResourceProvider(
      [](const std::string &) -> Result<std::unique_ptr<ResourceReader>> {
        return std::unique_ptr<ResourceReader>{};
      });
  REQUIRE_FALSE(events.TryPlay("test"));
  class InvalidReader final : public ResourceReader {
  public:
    explicit InvalidReader(bool large) : large_(large) {}
    std::size_t Read(unsigned char *, std::size_t) noexcept override {
      return 0;
    }
    bool Seek(std::uint64_t) noexcept override { return large_; }
    std::uint64_t Position() const noexcept override { return 0; }
    std::uint64_t Size() const noexcept override {
      return large_ ? std::uint64_t(INT_MAX) + 1 : 10;
    }
    bool large_;
  };
  for (bool large : {false, true}) {
    events.SetResourceProvider([large](const std::string &)
                                   -> Result<std::unique_ptr<ResourceReader>> {
      std::unique_ptr<ResourceReader> reader =
          std::make_unique<InvalidReader>(large);
      return reader;
    });
    auto failure = events.TryPlay("test");
    REQUIRE_FALSE(failure);
    REQUIRE(failure.GetError().Message().find("virtual/test.wav") !=
            std::string::npos);
  }
  REQUIRE(mixer.engine.getVoiceCount() == 0);
}

TEST_CASE("AudioManager propagates virtual event errors and releases providers "
          "at shutdown",
          "[.resource-device]") {
  AudioManager manager;
  Assets assets;
  assets.Put("apk/tone.wav", Wave());
  assets.Put("apk/bad.wav", {'b', 'a', 'd'});
  manager.SetResourceProvider(
      assets.Provider()); // must survive subsystem initialization
  auto initialized = manager.Init();
  if (!initialized)
    SKIP("No native audio device: " << initialized.GetError().Message());
  auto *engine = static_cast<SoLoud::Soloud *>(manager.GetNativeEngine().ptr);
  engine->setGlobalVolume(0);
  manager.RegisterEvent(Descriptor("stream", "apk/tone.wav", true));
  manager.RegisterEvent(Descriptor("bad", "apk/bad.wav", true));
  REQUIRE(manager.PlayEvent("stream"));
  auto bad = manager.PlayEvent("bad");
  REQUIRE_FALSE(bad);
  REQUIRE(bad.GetError().Message().find("apk/bad.wav") != std::string::npos);
  REQUIRE(manager.GetActiveVoiceCount() == 1);
  EventDescriptor playlist = Descriptor("playlist", "", true);
  playlist.sounds = {"apk/tone.wav"};
  playlist.playlistMode = PlaylistMode::Sequential;
  manager.RegisterEvent(playlist);
  REQUIRE(manager.PlayEvent("playlist"));
  REQUIRE(manager.PlayEventDirect("stream"));
  REQUIRE(manager.GetMusicManager().TryPlaySegment("stream", 0));
  manager.Update(.01f);
  REQUIRE(assets.stats->alive >= 3);
  manager.Shutdown();
  REQUIRE(assets.stats->alive == 0);
  manager.Shutdown();
}

TEST_CASE("Stopping a crossfade retains readers until its scheduled stop",
          "[resource]") {
  Mixer mixer;
  Assets assets;
  assets.Put("apk/a.wav", Wave());
  assets.Put("apk/b.wav", Wave());
  SoundBank bank;
  bank.RegisterEvent(Descriptor("a", "apk/a.wav"));
  bank.RegisterEvent(Descriptor("b", "apk/b.wav"));
  MusicManager music({&mixer.engine}, bank);
  music.SetResourceProvider(assets.Provider());
  REQUIRE(music.TryPlaySegment("a", 0));
  REQUIRE(music.TryPlaySegment("b", .5f));
  REQUIRE(assets.stats->alive == 2);
  music.Stop(.05f);
  REQUIRE_FALSE(music.IsPlaying());
  music.Update(.01f);
  REQUIRE(assets.stats->alive == 2);
  for (int i = 0; i < 10; ++i)
    mixer.Mix();
  music.Update(0);
  REQUIRE(assets.stats->alive == 0);
  REQUIRE(mixer.engine.getVoiceCount() == 0);
}
