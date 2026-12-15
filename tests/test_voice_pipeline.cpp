#include "PassThrough.h"
#include "SpectralVoices.h"
#include "VoiceControl.h"
#include "VoiceEffects.h"
#include "VoicePipeline.h"

#include <array>
#include <iostream>
#include <stdexcept>

namespace {

using namespace voicechanger;
using Block = std::array<int16_t, AUDIO_BLOCK_SAMPLES>;

void require(bool condition, const char *message)
{
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void testParallelAndSerial()
{
  VoicePipeline voice{Layer{0.5f, RingMod{52}, Resonance{1, 0.5f}},
                      Layer{0.25f, Dry{}}, Layer{0.5f, Dry{}}};
  static_assert(!decltype(voice)::needsSpeech && !decltype(voice)::needsPitch);
  static_assert(decltype(voice)::latencySamples == 0);

  Block input{8000};
  // The oscillator starts at zero. Reversing the two stages would let
  // the delayed impulse through after the carrier starts moving.
  voice.processBlock(input.data());
  require(input == Block{6000}, "layers shared samples or stages ran out of order");

  VoicePipeline loud{Layer{2.0f, Dry{}}, Layer{2.0f, Dry{}}};
  Block peaks{6000, 8000, -8000, INT16_MAX, INT16_MIN};
  loud.processBlock(peaks.data());
  require(peaks[0] == 24000 && peaks[1] == 28000 && peaks[2] == -28000 &&
          peaks[3] > 28000 && peaks[3] < 32000 && peaks[4] < -28000 && peaks[4] > -32000,
          "the limiter must act on the sum and preserve the sign");
}

void testSingleEngine()
{
  // A silent second layer forces the general mixer. Compare every possible
  // input, including the two limiter knees and the most negative sample.
  for (float gain : {0.5f, 1.0f, 1.3f, 2.0f}) {
    VoicePipeline solo{Layer{gain, EngineStage{PassThrough{}}}};
    VoicePipeline mixed{Layer{gain, EngineStage{PassThrough{}}}, Layer{0.0f, Dry{}}};
    for (int start = INT16_MIN; start <= INT16_MAX; start += AUDIO_BLOCK_SAMPLES) {
      Block input{};
      for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
        input[i] = static_cast<int16_t>(start + i);
      }
      Block expected = input;
      mixed.processBlock(expected.data());
      solo.processBlock(input.data());
      require(input == expected, "in-place processing changed the gain or peak limiter");
    }
  }
}

void testEvents()
{
  VoicePipeline voice{Layer{1.0f, Shutdown{100}}, Layer{1.0f, Shutdown{100}}};
  static_assert(decltype(voice)::needsSpeech && !decltype(voice)::needsPitch);
  VoiceControl control{voice};
  Block block{};
  for (int i = 0; i < 54; ++i) {
    block.fill(i < 2 ? 2000 : 0);
    control.processBlock(block.data());
    if (i < 53) {
      require(block == Block{}, "speech gate advanced more than once per block");
    }
  }
  float expected[AUDIO_BLOCK_SAMPLES];
  SpeechFrame end{};
  end.stopped = true;
  Shutdown{100}.process(expected, end);
  require(block != Block{}, "no shutdown sound");
  for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
    require(block[i] == static_cast<int16_t>(2 * expected[i]),
            "layers did not see the same event");
  }

  control.setEnabled(false);
  for (int i = 0; i < 2; ++i) {
    block.fill(3000);
    control.processBlock(block.data());
  }
  control.setEnabled(true);
  for (int i = 0; i < 60; ++i) {
    block.fill(0);
    control.processBlock(block.data());
    require(block == Block{}, "an event survived bypass");
  }
}

void testAlignment()
{
  using namespace voicechanger::spectral;
  Processor<Noise, DirectBands, AlignedMix> reference{
    2.0f, 22.0f, -51.0f, {}, {0.7f, 0.2f, 0.1f}};
  VoicePipeline single{Layer{1.0f, EngineStage{reference}}};
  static_assert(decltype(single)::latencySamples == 896);
  // Only parallel layers need a buffer for 896 samples of alignment.
  static_assert(sizeof(single) < sizeof(reference) + 896 * sizeof(float));
  VoicePipeline voice{Layer{0.5f, Dry{}}, Layer{1.0f, EngineStage{reference}},
                      Layer{0.25f, Dry{}}};
  static_assert(decltype(voice)::latencySamples == 896);
  for (int pass = 0; pass < 2; ++pass) {
    for (int i = 0; i < 20; ++i) {
      Block block{};
      if (i == 0 || i == 10 || i == 19) {
        block[11] = 4000;
      }
      Block wet = block;
      Block solo = block;
      reference.processBlock(wet.data());
      single.processBlock(solo.data());
      require(solo == wet, "single layer changed the processor output");
      voice.processBlock(block.data());
      if (i == 7 || i == 17) {
        wet[11] += 3000;
      }
      require(block == wet, "dry speech out of sync with spectral mix or stale delay");
    }
    voice.reset();
    single.reset();
    reference.reset();
  }
}

void testPitch()
{
  VoicePipeline voice{Layer{0.6f, Harmonic{0.5f}}};
  static_assert(decltype(voice)::needsSpeech && decltype(voice)::needsPitch);
  Block block{};
  for (int b = 0; b < 20; ++b) {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      const int n = b * AUDIO_BLOCK_SAMPLES + i;
      block[i] = static_cast<int16_t>(6000 * std::sin(n * 6.283185307 * 140 / 44100));
    }
    voice.processBlock(block.data());
  }
  require(block != Block{}, "harmonic layer did not receive a pitch estimate");
  voice.reset();
  block.fill(6000);
  voice.processBlock(block.data());
  require(block == Block{}, "reset retained a pitch estimate or oscillator state");
}

} // namespace

int main()
{
  try {
    testParallelAndSerial();
    testSingleEngine();
    testEvents();
    testAlignment();
    testPitch();
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
