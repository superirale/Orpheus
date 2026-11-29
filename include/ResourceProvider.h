#pragma once

#include "Error.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace Orpheus {
// Each Open must return a fresh, independently positioned reader. Read/Seek
// may run on the mixer thread: they must not throw or call back into Orpheus.
// Seek is absolute; Read returns bytes read, or zero at EOF/on failure.
class ResourceReader {
public:
  virtual ~ResourceReader() = default;
  virtual std::size_t Read(unsigned char *destination,
                           std::size_t bytes) noexcept = 0;
  virtual bool Seek(std::uint64_t offset) noexcept = 0;
  virtual std::uint64_t Position() const noexcept = 0;
  virtual std::uint64_t Size() const noexcept = 0;
};

// Empty provider preserves native disk loading. A configured provider is
// authoritative (no silent disk fallback). Open is called on the main thread.
// Streams retain their reader until playback/fades finish, without buffering
// the entire encoded track. SoLoud limits resources to INT_MAX bytes.
using ResourceProvider =
    std::function<Result<std::unique_ptr<ResourceReader>>(const std::string &)>;
} // namespace Orpheus
