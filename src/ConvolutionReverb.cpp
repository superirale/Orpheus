#include "../include/ConvolutionReverb.h"
#include "ResourceIO.h"

#include <cmath>
#include <soloud_wav.h>
#include <utility>

namespace Orpheus {

ConvolutionReverb::ConvolutionReverb(float sampleRate)
    : m_SampleRate(sampleRate), m_Cos(BLOCK_SIZE), m_Sin(BLOCK_SIZE),
      m_WorkRe(FFT_SIZE), m_WorkIm(FFT_SIZE) {
  for (size_t k = 0; k < BLOCK_SIZE; ++k) {
    const double angle = -2.0 * 3.14159265358979323846 *
                         static_cast<double>(k) / static_cast<double>(FFT_SIZE);
    m_Cos[k] = static_cast<float>(std::cos(angle));
    m_Sin[k] = static_cast<float>(std::sin(angle));
  }
}

bool ConvolutionReverb::LoadImpulseResponse(const std::string &irPath) {
  auto loaded = Detail::LoadSound(irPath, false, {});
  if (!loaded)
    return false;
  const auto &wav = static_cast<SoLoud::Wav &>(*loaded.Value().source);
  if (!SetImpulseResponse(wav.mData, wav.mSampleCount, wav.mChannels,
                          wav.mBaseSamplerate))
    return false;
  m_IrPath = irPath;
  return true;
}

bool ConvolutionReverb::SetImpulseResponse(const float *samples, size_t frames,
                                           size_t channels, float sampleRate) {
  if (!samples || frames == 0 || channels == 0 || sampleRate <= 0)
    return false;

  // Resample both sides and measure the louder one
  const double step = static_cast<double>(sampleRate) / m_SampleRate;
  const size_t length = (std::max)(
      size_t{1}, static_cast<size_t>(static_cast<double>(frames) / step));
  std::array<std::vector<float>, 2> ir;
  double energy = 0;
  for (size_t side = 0; side < 2; ++side) {
    const float *source = samples + (std::min)(side, channels - 1) * frames;
    ir[side].resize(length);
    double sum = 0;
    for (size_t i = 0; i < length; ++i) {
      const double at = static_cast<double>(i) * step;
      const size_t index = (std::min)(static_cast<size_t>(at), frames - 1);
      const float next = index + 1 < frames ? source[index + 1] : 0.0f;
      const float fraction =
          static_cast<float>(at - static_cast<double>(index));
      ir[side][i] = source[index] + (next - source[index]) * fraction;
      sum += static_cast<double>(ir[side][i]) * ir[side][i];
    }
    energy = (std::max)(energy, sum);
  }
  if (!(energy > 0) || !std::isfinite(energy))
    return false;
  const float scale = static_cast<float>(1.0 / std::sqrt(energy));

  constexpr size_t kBins = BLOCK_SIZE + 1;
  const size_t partitions = (length + BLOCK_SIZE - 1) / BLOCK_SIZE;
  const Spectrum silence{std::vector<float>(kBins), std::vector<float>(kBins)};
  for (size_t side = 0; side < 2; ++side) {
    Channel &channel = m_Channels[side];
    channel.ir.assign(partitions, silence);
    channel.history.assign(partitions, silence);
    channel.input.assign(BLOCK_SIZE, 0.0f);
    channel.output.assign(BLOCK_SIZE, 0.0f);
    channel.tail.assign(BLOCK_SIZE, 0.0f);
    channel.latest = 0;
    for (size_t p = 0; p < partitions; ++p) {
      std::fill(m_WorkRe.begin(), m_WorkRe.end(), 0.0f);
      std::fill(m_WorkIm.begin(), m_WorkIm.end(), 0.0f);
      const size_t start = p * BLOCK_SIZE;
      const size_t count = (std::min)(BLOCK_SIZE, length - start);
      for (size_t i = 0; i < count; ++i)
        m_WorkRe[i] = ir[side][start + i] * scale;
      Transform(m_WorkRe, m_WorkIm);
      std::copy_n(m_WorkRe.begin(), kBins, channel.ir[p].re.begin());
      std::copy_n(m_WorkIm.begin(), kBins, channel.ir[p].im.begin());
    }
  }
  m_InputPos = 0;
  m_IrPath.clear();
  m_Loaded = true;
  return true;
}

void ConvolutionReverb::Process(float *samples, size_t numSamples) {
  if (!m_Enabled || !m_Loaded || !samples)
    return;
  Channel &channel = m_Channels[0];
  for (size_t i = 0; i < numSamples; ++i) {
    channel.input[m_InputPos] = samples[i];
    if (++m_InputPos == BLOCK_SIZE) {
      ProcessBlock(channel);
      m_InputPos = 0;
    }
    samples[i] =
        samples[i] * (1.0f - m_Wet) + channel.output[m_InputPos] * m_Wet;
  }
}

void ConvolutionReverb::AddWet(const float *inLeft, const float *inRight,
                               float *outLeft, float *outRight,
                               size_t numSamples) {
  if (!m_Enabled || !m_Loaded || numSamples == 0) {
    m_AppliedWet = 0.0f; // fade in when enabled again
    return;
  }
  const float step = (m_Wet - m_AppliedWet) / static_cast<float>(numSamples);
  for (size_t i = 0; i < numSamples; ++i) {
    m_Channels[0].input[m_InputPos] = inLeft[i];
    m_Channels[1].input[m_InputPos] = inRight[i];
    if (++m_InputPos == BLOCK_SIZE) {
      ProcessBlock(m_Channels[0]);
      ProcessBlock(m_Channels[1]);
      m_InputPos = 0;
    }
    m_AppliedWet += step;
    outLeft[i] += m_Channels[0].output[m_InputPos] * m_AppliedWet;
    outRight[i] += m_Channels[1].output[m_InputPos] * m_AppliedWet;
  }
}

void ConvolutionReverb::Reset() {
  for (Channel &channel : m_Channels) {
    for (Spectrum &block : channel.history) {
      std::fill(block.re.begin(), block.re.end(), 0.0f);
      std::fill(block.im.begin(), block.im.end(), 0.0f);
    }
    std::fill(channel.input.begin(), channel.input.end(), 0.0f);
    std::fill(channel.output.begin(), channel.output.end(), 0.0f);
    std::fill(channel.tail.begin(), channel.tail.end(), 0.0f);
    channel.latest = 0;
  }
  m_InputPos = 0;
}

void ConvolutionReverb::ProcessBlock(Channel &channel) {
  const size_t partitions = channel.ir.size();

  std::copy(channel.input.begin(), channel.input.end(), m_WorkRe.begin());
  std::fill(m_WorkRe.begin() + BLOCK_SIZE, m_WorkRe.end(), 0.0f);
  std::fill(m_WorkIm.begin(), m_WorkIm.end(), 0.0f);
  Transform(m_WorkRe, m_WorkIm);
  Spectrum &newest = channel.history[channel.latest];
  std::copy_n(m_WorkRe.begin(), BLOCK_SIZE + 1, newest.re.begin());
  std::copy_n(m_WorkIm.begin(), BLOCK_SIZE + 1, newest.im.begin());

  // Multiply each past block with the IR partition that is as old
  std::fill(m_WorkRe.begin(), m_WorkRe.end(), 0.0f);
  std::fill(m_WorkIm.begin(), m_WorkIm.end(), 0.0f);
  for (size_t p = 0; p < partitions; ++p) {
    const Spectrum &x =
        channel.history[(channel.latest + partitions - p) % partitions];
    const Spectrum &h = channel.ir[p];
    for (size_t k = 0; k <= BLOCK_SIZE; ++k) {
      m_WorkRe[k] += x.re[k] * h.re[k] - x.im[k] * h.im[k];
      m_WorkIm[k] += x.re[k] * h.im[k] + x.im[k] * h.re[k];
    }
  }
  channel.latest = (channel.latest + 1) % partitions;

  // Inverse transform: conjugate, transform, scale. The result is real, so
  // the upper half of the spectrum mirrors the lower one.
  for (size_t k = 0; k <= BLOCK_SIZE; ++k)
    m_WorkIm[k] = -m_WorkIm[k];
  for (size_t k = 1; k < BLOCK_SIZE; ++k) {
    m_WorkRe[FFT_SIZE - k] = m_WorkRe[k];
    m_WorkIm[FFT_SIZE - k] = -m_WorkIm[k];
  }
  Transform(m_WorkRe, m_WorkIm);

  // Overlap-add
  constexpr float kScale = 1.0f / static_cast<float>(FFT_SIZE);
  for (size_t i = 0; i < BLOCK_SIZE; ++i) {
    channel.output[i] = channel.tail[i] + m_WorkRe[i] * kScale;
    channel.tail[i] = m_WorkRe[i + BLOCK_SIZE] * kScale;
  }
}

// In-place radix-2 FFT
void ConvolutionReverb::Transform(std::vector<float> &re,
                                  std::vector<float> &im) const {
  for (size_t i = 1, j = 0; i < FFT_SIZE; ++i) {
    size_t bit = FFT_SIZE >> 1;
    for (; j & bit; bit >>= 1)
      j ^= bit;
    j ^= bit;
    if (i < j) {
      std::swap(re[i], re[j]);
      std::swap(im[i], im[j]);
    }
  }
  for (size_t half = 1; half < FFT_SIZE; half <<= 1) {
    const size_t stride = BLOCK_SIZE / half;
    for (size_t start = 0; start < FFT_SIZE; start += 2 * half) {
      for (size_t j = 0; j < half; ++j) {
        const float c = m_Cos[j * stride], s = m_Sin[j * stride];
        const size_t a = start + j, b = a + half;
        const float r = re[b] * c - im[b] * s;
        const float i = re[b] * s + im[b] * c;
        re[b] = re[a] - r;
        im[b] = im[a] - i;
        re[a] += r;
        im[a] += i;
      }
    }
  }
}

size_t ConvolutionReverb::GetMemoryUsage() const {
  size_t samples = 0;
  for (const auto &channel : m_Channels)
    for (const auto *spectra : {&channel.ir, &channel.history})
      for (const auto &spectrum : *spectra)
        samples += spectrum.re.size() + spectrum.im.size();
  return samples * sizeof(float);
}

} // namespace Orpheus
