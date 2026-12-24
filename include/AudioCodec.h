/**
 * @file AudioCodec.h
 * @brief Audio codec support for Vorbis and Opus compression.
 *
 * Provides compressed audio playback including:
 * - Vorbis decoding (music, ambience)
 * - Opus decoding (dialogue, SFX)
 * - Static and streaming playback modes
 * - Seamless looping support
 */
#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Orpheus {

/**
 * @brief Supported audio codecs.
 */
enum class AudioCodec {
  PCM,    ///< Uncompressed PCM audio
  Vorbis, ///< Ogg Vorbis (music, ambience)
  Opus    ///< Opus (dialogue, low latency)
};

/**
 * @brief Playback mode for compressed audio.
 */
enum class PlaybackMode {
  Static,   ///< Fully decode to memory
  Streaming ///< Incremental decode during playback
};

/**
 * @brief Audio format information.
 */
struct AudioFormat {
  int sampleRate = 44100;
  int channels = 2;
  int bitsPerSample = 16;
  size_t totalSamples = 0;
  float duration = 0.0f;
};

/**
 * @brief Metadata for compressed audio assets.
 */
struct AudioAssetInfo {
  std::string path;
  AudioCodec codec = AudioCodec::PCM;
  PlaybackMode mode = PlaybackMode::Static;
  int targetBitrate = 128; // kbps
  bool looping = false;
  AudioFormat format;
};

/**
 * @brief Abstract base class for audio decoders.
 */
class AudioDecoder {
public:
  virtual ~AudioDecoder() = default;

  /**
   * @brief Open an audio file for decoding.
   * @param path Path to the audio file.
   * @return true if successful.
   */
  virtual bool Open(const std::string &path) = 0;

  /**
   * @brief Decode audio samples.
   * @param output Output buffer for PCM samples.
   * @param frames Number of frames to decode.
   * @return Number of frames actually decoded.
   */
  virtual size_t Decode(float *output, size_t frames) = 0;

  /**
   * @brief Seek to a position in the audio.
   * @param seconds Time position in seconds.
   * @return true if successful.
   */
  virtual bool Seek(float seconds) = 0;

  /**
   * @brief Reset decoder to beginning.
   */
  virtual void Reset() = 0;

  /**
   * @brief Check if end of stream reached.
   */
  virtual bool IsEOF() const = 0;

  /**
   * @brief Get audio format information.
   */
  virtual const AudioFormat &GetFormat() const = 0;

  /**
   * @brief Get the codec type.
   */
  virtual AudioCodec GetCodec() const = 0;
};

/**
 * @brief Base for decoders that decode the whole file when it is opened.
 *
 * Seeking is exact and Decode() is only a copy, at the cost of holding the
 * decoded audio in memory (about 21 MB per minute of 44.1kHz stereo).
 */
class DecodedFile : public AudioDecoder {
public:
  size_t Decode(float *output, size_t frames) override;
  bool Seek(float seconds) override;
  void Reset() override { m_Position = 0; }
  bool IsEOF() const override { return m_Position >= m_Samples.size(); }
  const AudioFormat &GetFormat() const override { return m_Format; }

protected:
  /// Takes interleaved samples. Returns false if there are none.
  bool SetSamples(std::vector<float> samples, int channels, int sampleRate);

private:
  std::vector<float> m_Samples;
  AudioFormat m_Format;
  size_t m_Position = 0;
};

/**
 * @brief Ogg Vorbis decoder.
 *
 * Suitable for music, ambience, and long-form audio.
 */
class VorbisDecoder : public DecodedFile {
public:
  bool Open(const std::string &path) override;
  AudioCodec GetCodec() const override { return AudioCodec::Vorbis; }
};

/**
 * @brief Ogg Opus decoder. Always produces 48kHz stereo.
 *
 * Suitable for dialogue, short SFX, and networked audio. Needs a build with
 * ORPHEUS_ENABLE_OPUS; otherwise Open() returns false.
 */
class OpusDecoder : public DecodedFile {
public:
  bool Open(const std::string &path) override;
  AudioCodec GetCodec() const override { return AudioCodec::Opus; }

  /**
   * @brief Check whether this build can decode Opus.
   */
  [[nodiscard]] static bool IsSupported();
};

/**
 * @brief Streaming buffer for incremental decoding.
 */
class StreamingBuffer {
public:
  static constexpr size_t kDefaultBufferSize = 4096; // samples

  explicit StreamingBuffer(size_t bufferSize = kDefaultBufferSize)
      : m_BufferSize(bufferSize) {}

  /**
   * @brief Fill buffer from decoder.
   * @param decoder Source decoder.
   * @return Number of samples buffered.
   */
  size_t Fill(AudioDecoder &decoder) {
    m_Buffer.resize(m_BufferSize *
                    static_cast<size_t>(decoder.GetFormat().channels));
    size_t decoded = decoder.Decode(m_Buffer.data(), m_BufferSize);
    m_ValidSamples = decoded * decoder.GetFormat().channels;
    m_ReadPosition = 0;
    return decoded;
  }

  /**
   * @brief Read samples from buffer.
   * @param output Output buffer.
   * @param samples Number of samples to read.
   * @return Number of samples actually read.
   */
  size_t Read(float *output, size_t samples) {
    size_t available = m_ValidSamples - m_ReadPosition;
    size_t toRead = std::min(samples, available);

    if (toRead > 0) {
      std::copy(m_Buffer.begin() + m_ReadPosition,
                m_Buffer.begin() + m_ReadPosition + toRead, output);
      m_ReadPosition += toRead;
    }

    return toRead;
  }

  /**
   * @brief Check if buffer needs refill.
   */
  bool NeedsRefill() const { return m_ReadPosition >= m_ValidSamples; }

  /**
   * @brief Get buffer fill level (0-1).
   */
  float GetFillLevel() const {
    if (m_ValidSamples == 0) {
      return 0.0f;
    }
    return 1.0f - static_cast<float>(m_ReadPosition) /
                      static_cast<float>(m_ValidSamples);
  }

private:
  std::vector<float> m_Buffer;
  size_t m_BufferSize;
  size_t m_ValidSamples = 0;
  size_t m_ReadPosition = 0;
};

/**
 * @brief Factory for creating decoders.
 */
class DecoderFactory {
public:
  /**
   * @brief Create decoder for a file.
   * @param path File path.
   * @param codec Codec type, or PCM to detect it from the extension.
   * @return Decoder instance or nullptr on failure.
   */
  static std::unique_ptr<AudioDecoder>
  CreateDecoder(const std::string &path,
                AudioCodec codec = AudioCodec::PCM) {
    // Auto-detect codec from extension
    if (codec == AudioCodec::PCM) {
      codec = DetectCodec(path);
    }

    std::unique_ptr<AudioDecoder> decoder;

    switch (codec) {
    case AudioCodec::Vorbis:
      decoder = std::make_unique<VorbisDecoder>();
      break;
    case AudioCodec::Opus:
      decoder = std::make_unique<OpusDecoder>();
      break;
    default:
      return nullptr;
    }

    if (decoder && decoder->Open(path)) {
      return decoder;
    }

    return nullptr;
  }

  /**
   * @brief Detect codec from file extension.
   */
  static AudioCodec DetectCodec(const std::string &path) {
    size_t dot = path.rfind('.');
    if (dot == std::string::npos) {
      return AudioCodec::PCM;
    }

    std::string ext = path.substr(dot + 1);
    // Convert to lowercase
    for (char &c : ext) {
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }

    if (ext == "ogg" || ext == "oga") {
      return AudioCodec::Vorbis;
    }
    if (ext == "opus") {
      return AudioCodec::Opus;
    }

    return AudioCodec::PCM;
  }
};

/**
 * @brief Get codec name as string.
 */
inline const char *CodecToString(AudioCodec codec) {
  switch (codec) {
  case AudioCodec::PCM:
    return "PCM";
  case AudioCodec::Vorbis:
    return "Vorbis";
  case AudioCodec::Opus:
    return "Opus";
  }
  return "Unknown";
}

} // namespace Orpheus
