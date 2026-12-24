#include "../include/AudioCodec.h"
#include "ResourceIO.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <soloud_wav.h>
#include <utility>

namespace Orpheus {

size_t DecodedFile::Decode(float *output, size_t frames) {
  const size_t channels = static_cast<size_t>(m_Format.channels);
  const size_t count =
      (std::min)(frames * channels, m_Samples.size() - m_Position);
  std::copy_n(m_Samples.data() + m_Position, count, output);
  m_Position += count;
  return count / channels;
}

bool DecodedFile::Seek(float seconds) {
  if (m_Samples.empty() || !(seconds >= 0.0f))
    return false;
  const double frame = static_cast<double>(seconds) * m_Format.sampleRate;
  m_Position = static_cast<size_t>((std::min)(
                   frame, static_cast<double>(m_Format.totalSamples))) *
               static_cast<size_t>(m_Format.channels);
  return true;
}

bool DecodedFile::SetSamples(std::vector<float> samples, int channels,
                             int sampleRate) {
  m_Samples = std::move(samples);
  m_Position = 0;
  m_Format.channels = channels;
  m_Format.sampleRate = sampleRate;
  m_Format.bitsPerSample = 32;
  m_Format.totalSamples = m_Samples.size() / static_cast<size_t>(channels);
  m_Format.duration =
      static_cast<float>(m_Format.totalSamples) / static_cast<float>(sampleRate);
  return !m_Samples.empty();
}

bool VorbisDecoder::Open(const std::string &path) {
  // SoLoud also accepts WAV, FLAC and MP3; this class promises Ogg Vorbis.
  char magic[4] = {};
  std::ifstream(path, std::ios::binary).read(magic, sizeof magic);
  if (std::string(magic, sizeof magic) != "OggS")
    return false;
  SoLoud::Wav wav;
  if (wav.load(path.c_str()) != SoLoud::SO_NO_ERROR)
    return false;
  const size_t frames = wav.mSampleCount, channels = wav.mChannels;
  std::vector<float> samples(frames * channels);
  for (size_t c = 0; c < channels; ++c)
    for (size_t i = 0; i < frames; ++i)
      samples[i * channels + c] = wav.mData[c * frames + i];
  return SetSamples(std::move(samples), static_cast<int>(channels),
                    static_cast<int>(wav.mBaseSamplerate));
}

bool OpusDecoder::Open(const std::string &path) {
  std::ifstream file(path, std::ios::binary);
  const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)),
                                         {});
  auto decoded = Detail::DecodeOpus(bytes);
  return decoded && SetSamples(std::move(decoded.Value()), 2, 48000);
}

bool OpusDecoder::IsSupported() {
#ifdef ORPHEUS_HAS_OPUS
  return true;
#else
  return false;
#endif
}

} // namespace Orpheus
