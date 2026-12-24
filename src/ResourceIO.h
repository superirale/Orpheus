#pragma once
#include "../include/ResourceProvider.h"
#include <memory>
#include <soloud.h>
#include <soloud_file.h>
#include <vector>

namespace Orpheus::Detail {
// Members are ordered so the source stops/destroys its instances before its
// borrowed reader is closed. WavStream::loadFile does not own that reader.
struct LoadedSound {
  LoadedSound() = default;
  LoadedSound(const LoadedSound &) = delete;
  LoadedSound &operator=(const LoadedSound &) = delete;
  LoadedSound(LoadedSound &&) noexcept = default;
  LoadedSound &operator=(LoadedSound &&other) noexcept {
    if (this != &other) {
      source.reset(); // stop instances before dropping their borrowed reader
      reader.reset();
      reader = std::move(other.reader);
      source = std::move(other.source);
      length = other.length;
      bytes = other.bytes;
    }
    return *this;
  }
  std::shared_ptr<SoLoud::File> reader;
  std::shared_ptr<SoLoud::AudioSource> source;
  double length = 0; // seconds
  std::size_t bytes = 0; // decoded samples in memory; 0 when streaming
};
Result<LoadedSound> LoadSound(const std::string &path, bool stream,
                              const ResourceProvider &provider);
Result<std::string> ReadResourceText(const std::string &path,
                                     const ResourceProvider &provider);
// Decodes a complete Ogg Opus file to interleaved 48 kHz stereo.
Result<std::vector<float>> DecodeOpus(const std::vector<unsigned char> &file);
struct PlayingSound {
  SoLoud::handle handle;
  LoadedSound sound;
};
} // namespace Orpheus::Detail
