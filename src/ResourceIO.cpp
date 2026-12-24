#include "ResourceIO.h"
#include "../include/AudioCodec.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <fstream>
#include <iterator>
#include <soloud_wav.h>
#include <soloud_wavstream.h>
#ifdef ORPHEUS_HAS_OPUS
#include <opusfile.h>
#endif

namespace Orpheus::Detail {
namespace {
class ReaderFile final : public SoLoud::File {
public:
  explicit ReaderFile(std::unique_ptr<ResourceReader> reader)
      : reader_(std::move(reader)) {}
  int eof() override {
    return failed_ || reader_->Position() >= reader_->Size();
  }
  unsigned int read(unsigned char *destination, unsigned int bytes) override {
    unsigned int total = 0;
    while (!failed_ && total < bytes) {
      const auto n = reader_->Read(destination + total, bytes - total);
      if (n > bytes - total) {
        failed_ = true;
        break;
      }
      if (!n) {
        if (reader_->Position() < reader_->Size())
          failed_ = true;
        break;
      }
      total += static_cast<unsigned int>(n);
    }
    return total;
  }
  unsigned int length() override {
    return static_cast<unsigned int>(reader_->Size());
  }
  unsigned int pos() override {
    return static_cast<unsigned int>(reader_->Position());
  }
  void seek(int offset) override {
    if (offset < 0 || !reader_->Seek(static_cast<unsigned int>(offset)))
      failed_ = true;
  }
  bool Failed() const { return failed_; }

private:
  std::unique_ptr<ResourceReader> reader_;
  bool failed_ = false;
};
Result<std::shared_ptr<ReaderFile>> Open(const std::string &path,
                                         const ResourceProvider &provider) {
  try {
    auto result = provider(path);
    if (!result)
      return Error(result.GetError().Code(),
                   "Resource '" + path + "': " + result.GetError().Message());
    auto reader = std::move(result.Value());
    if (!reader || reader->Size() > INT_MAX || !reader->Seek(0))
      return Error(
          ErrorCode::InvalidFormat,
          "Resource '" + path +
              "': invalid reader, size or seek (maximum INT_MAX bytes)");
    return std::make_shared<ReaderFile>(std::move(reader));
  } catch (const std::exception &e) {
    return Error(ErrorCode::Unknown, "Resource '" + path + "': " + e.what());
  }
}

std::size_t DecodedBytes(const SoLoud::Wav &wav) {
  return static_cast<std::size_t>(wav.mSampleCount) * wav.mChannels *
         sizeof(float);
}

// SoLoud has no Opus support, so decode up front and play the samples.
Result<LoadedSound> LoadOpus(const std::string &path,
                             const ResourceProvider &provider) {
  auto file = ReadResourceText(path, provider);
  if (!file)
    return file.GetError();
  auto decoded = DecodeOpus({file.Value().begin(), file.Value().end()});
  if (!decoded)
    return Error(decoded.GetError().Code(),
                 "Cannot load audio '" + path +
                     "': " + decoded.GetError().Message());
  const auto &samples = decoded.Value();
  const std::size_t frames = samples.size() / 2;
  std::vector<float> planar(samples.size());
  for (std::size_t i = 0; i < frames; ++i) {
    planar[i] = samples[2 * i];
    planar[frames + i] = samples[2 * i + 1];
  }
  auto wav = std::make_shared<SoLoud::Wav>();
  wav->loadRawWave(planar.data(), static_cast<unsigned int>(planar.size()),
                   48000.0f, 2, true);
  LoadedSound sound;
  sound.length = wav->getLength();
  sound.bytes = DecodedBytes(*wav);
  sound.source = std::move(wav);
  return sound;
}
} // namespace

Result<std::vector<float>> DecodeOpus(const std::vector<unsigned char> &file) {
#ifdef ORPHEUS_HAS_OPUS
  OggOpusFile *opus = op_open_memory(file.data(), file.size(), nullptr);
  if (!opus)
    return Error(ErrorCode::InvalidFormat, "not a valid Ogg Opus file");
  std::vector<float> samples;
  float block[5760 * 2]; // the longest Opus packet, in stereo
  int frames;
  while ((frames = op_read_float_stereo(opus, block, 5760 * 2)) > 0 ||
         frames == OP_HOLE) { // OP_HOLE: damaged data was skipped
    if (frames > 0)
      samples.insert(samples.end(), block, block + 2 * frames);
  }
  op_free(opus);
  if (frames < 0 || samples.empty())
    return Error(ErrorCode::InvalidFormat, "corrupt Ogg Opus file");
  return samples;
#else
  (void)file;
  return Error(ErrorCode::InvalidFormat,
               "this build has no Opus support (ORPHEUS_ENABLE_OPUS is off)");
#endif
}

Result<LoadedSound> LoadSound(const std::string &path, bool stream,
                              const ResourceProvider &provider) {
  if (DecoderFactory::DetectCodec(path) == AudioCodec::Opus)
    return LoadOpus(path, provider);
  LoadedSound sound;
  std::shared_ptr<ReaderFile> reader;
  if (provider) {
    auto opened = Open(path, provider);
    if (!opened)
      return opened.GetError();
    reader = std::move(opened.Value());
  }
  SoLoud::result code;
  double duration;
  if (stream) {
    auto wav = std::make_shared<SoLoud::WavStream>();
    code = reader ? wav->loadFile(reader.get()) : wav->load(path.c_str());
    duration = wav->getLength();
    sound.reader = reader;
    sound.source = std::move(wav);
  } else {
    auto wav = std::make_shared<SoLoud::Wav>();
    code = reader ? wav->loadFile(reader.get()) : wav->load(path.c_str());
    duration = wav->getLength();
    sound.bytes = DecodedBytes(*wav);
    sound.source = std::move(wav);
  }
  if (code != SoLoud::SO_NO_ERROR || (reader && reader->Failed()) ||
      (duration <= 0 || !std::isfinite(duration)))
    return Error(
        code == SoLoud::FILE_NOT_FOUND ? ErrorCode::FileNotFound
                                       : ErrorCode::InvalidFormat,
        "Cannot load audio '" + path + "': SoLoud code " +
            std::to_string(code) +
            (reader && reader->Failed() ? " (reader seek/read failed)" : "") +
            ((duration <= 0 || !std::isfinite(duration))
                 ? " (invalid decoded length)"
                 : ""));
  sound.length = duration;
  return sound;
}

Result<std::string> ReadResourceText(const std::string &path,
                                     const ResourceProvider &provider) {
  if (!provider) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
      return Error(ErrorCode::FileNotFound,
                   "Failed to open file: " + path);
    std::string text((std::istreambuf_iterator<char>(file)), {});
    if (file.bad())
      return Error(ErrorCode::InvalidFormat,
                   "Failed to read file: " + path);
    return text;
  }
  auto opened = Open(path, provider);
  if (!opened)
    return opened.GetError();
  const auto &file = opened.Value();
  std::string text(file->length(), '\0');
  if (file->read(reinterpret_cast<unsigned char *>(text.data()),
                 file->length()) != file->length() ||
      file->Failed())
    return Error(ErrorCode::InvalidFormat,
                 "Failed to read resource: " + path);
  return text;
}
} // namespace Orpheus::Detail
