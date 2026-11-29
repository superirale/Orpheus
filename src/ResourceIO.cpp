#include "ResourceIO.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <fstream>
#include <iterator>
#include <soloud_wav.h>
#include <soloud_wavstream.h>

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
} // namespace

Result<LoadedSound> LoadSound(const std::string &path, bool stream,
                              const ResourceProvider &provider) {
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
  return sound;
}

Result<std::string> ReadResourceText(const std::string &path,
                                     const ResourceProvider &provider) {
  if (!provider) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
      return Error(ErrorCode::FileNotFound,
                   "Failed to open JSON file: " + path);
    std::string text((std::istreambuf_iterator<char>(file)), {});
    if (file.bad())
      return Error(ErrorCode::InvalidFormat,
                   "Failed to read JSON file: " + path);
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
                 "Failed to read JSON resource: " + path);
  return text;
}
} // namespace Orpheus::Detail
