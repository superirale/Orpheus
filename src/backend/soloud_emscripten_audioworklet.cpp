/**
 * @file soloud_emscripten_audioworklet.cpp
 * @brief Custom SoLoud backend using Emscripten's native AudioWorklet API.
 *
 * Async init flow:
 *   emscripten_start_wasm_audio_worklet_thread_async()
 *     └─> onAudioWorkletThreadStarted()
 *           └─> emscripten_create_wasm_audio_worklet_processor_async()
 *                 └─> onProcessorCreated()
 *                       └─> emscripten_create_wasm_audio_worklet_node()
 *                             connect node → context.destination
 *                             call postinit_internal()
 *                             post orpheus_mark_ready() to main thread
 */

#ifdef __EMSCRIPTEN__

#include "soloud.h"
#include <cstdint>
#include <cstdlib>
#include <emscripten/webaudio.h>

namespace SoLoud {

// ---------------------------------------------------------------------------
// Module-level state
// ---------------------------------------------------------------------------
static Soloud *g_soloud = nullptr;
static EMSCRIPTEN_WEBAUDIO_T g_audioCtx = 0;
static EMSCRIPTEN_AUDIO_WORKLET_NODE_T g_workletNode = 0;
static int g_channels = 2;

static float *g_mixBuffer = nullptr;
static size_t g_mixBufSamples = 0;

// Notification functions defined in example_web.cpp, called on the main thread
extern "C" void orpheus_mark_ready();
extern "C" void orpheus_mark_failed();

// ---------------------------------------------------------------------------
// Cleanup
// ---------------------------------------------------------------------------
static void audioworklet_deinit(Soloud * /*aSoloud*/) {
  free(g_mixBuffer);
  g_mixBuffer = nullptr;
  g_mixBufSamples = 0;
  g_soloud = nullptr;
}

// ---------------------------------------------------------------------------
// Audio process callback — runs on the Wasm audio worklet thread
// ---------------------------------------------------------------------------
static bool audioWorkletProcess(int /*numInputs*/,
                                const AudioSampleFrame * /*inputs*/,
                                int numOutputs, AudioSampleFrame *outputs,
                                int /*numParams*/,
                                const AudioParamFrame * /*params*/,
                                void * /*userData*/) {
  if (!g_soloud || numOutputs < 1)
    return true;

  const int samplesPerChan = outputs[0].samplesPerChannel;
  const int channels = outputs[0].numberOfChannels;
  const int totalSamples = samplesPerChan * channels;

  if ((size_t)totalSamples > g_mixBufSamples) {
    free(g_mixBuffer);
    g_mixBuffer = (float *)malloc((size_t)totalSamples * sizeof(float));
    g_mixBufSamples = (size_t)totalSamples;
  }

  // SoLoud produces interleaved: [L0,R0, L1,R1, ...]
  g_soloud->mix(g_mixBuffer, samplesPerChan);

  // AudioSampleFrame is planar: data[ch * samplesPerChan + i]
  float *out = outputs[0].data;
  for (int ch = 0; ch < channels; ++ch)
    for (int i = 0; i < samplesPerChan; ++i)
      out[ch * samplesPerChan + i] = g_mixBuffer[i * channels + ch];

  return true;
}

// ---------------------------------------------------------------------------
// Stage 3: processor created → make the node, finish SoLoud init
// ---------------------------------------------------------------------------
static void onProcessorCreated(EMSCRIPTEN_WEBAUDIO_T ctx, bool success,
                               void * /*userData*/) {
  if (!success) {
    orpheus_mark_failed();
    return;
  }

  int outputChannelCounts[] = {g_channels};
  EmscriptenAudioWorkletNodeCreateOptions opts = {
      .numberOfInputs = 0,
      .numberOfOutputs = 1,
      .outputChannelCounts = outputChannelCounts,
      .channelCount = (unsigned long)g_channels,
      .channelCountMode = WEBAUDIO_CHANNEL_COUNT_MODE_EXPLICIT,
      .channelInterpretation = WEBAUDIO_CHANNEL_INTERPRETATION_SPEAKERS,
  };

  g_workletNode = emscripten_create_wasm_audio_worklet_node(
      ctx, "orpheus-processor", &opts, audioWorkletProcess, nullptr);
  emscripten_audio_node_connect(g_workletNode, ctx, 0, 0);

  // Finalise SoLoud with real context parameters.
  // The WebAudio spec mandates a 128-sample render quantum; the sample rate
  // may differ from the 44100 we used for pre-init above.
  constexpr unsigned int kQuantum = 128;
  g_soloud->postinit_internal(
      (unsigned int)emscripten_audio_context_sample_rate(ctx), kQuantum, 0,
      (unsigned int)g_channels);
  g_soloud->mBackendString = "Emscripten AudioWorklet";
  g_soloud->mBackendCleanupFunc = audioworklet_deinit;

  // Signal main thread — orpheus_mark_ready() and orpheus_mark_failed() are
  // simple std::atomic<bool> stores into shared Wasm memory
  // (SharedArrayBuffer). Calling them directly from the audio worklet thread is
  // thread-safe and avoids emscripten_audio_worklet_post_function_v which is
  // only valid from within the audioWorkletProcess() callback, not from init
  // callbacks.
  orpheus_mark_ready();
}

// ---------------------------------------------------------------------------
// Stage 2: audio thread started → register processor
// ---------------------------------------------------------------------------
static void onAudioWorkletThreadStarted(EMSCRIPTEN_WEBAUDIO_T ctx, bool success,
                                        void * /*userData*/) {
  if (!success) {
    orpheus_mark_failed();
    return;
  }

  WebAudioWorkletProcessorCreateOptions procOpts = {
      .name = "orpheus-processor",
      .numAudioParams = 0,
      .audioParamDescriptors = nullptr,
  };
  emscripten_create_wasm_audio_worklet_processor_async(
      ctx, &procOpts, onProcessorCreated, nullptr);
}

// ---------------------------------------------------------------------------
// Public entry point — called from AudioManager::Init() on Emscripten
// ---------------------------------------------------------------------------
result emscripten_audioworklet_init_async(Soloud *aSoloud,
                                          unsigned int /*aFlags*/,
                                          unsigned int aSamplerate,
                                          unsigned int /*aBuffer*/,
                                          unsigned int aChannels) {
  g_soloud = aSoloud;
  g_channels = (int)aChannels;

  EmscriptenWebAudioCreateAttributes ctxAttrs = {
      .latencyHint = "interactive",
      .sampleRate = aSamplerate,
  };
  g_audioCtx = emscripten_create_audio_context(&ctxAttrs);
  if (!g_audioCtx)
    return UNKNOWN_ERROR;

  // 64 KB stack for the audio worklet thread
  static uint8_t s_stack[64 * 1024];
  emscripten_start_wasm_audio_worklet_thread_async(
      g_audioCtx, s_stack, sizeof(s_stack), onAudioWorkletThreadStarted,
      nullptr);

  return SO_NO_ERROR;
}

} // namespace SoLoud

#endif // __EMSCRIPTEN__
