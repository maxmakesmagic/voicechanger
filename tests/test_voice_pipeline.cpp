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
  Choir reference;
  VoicePipeline voice{Layer{0.5f, Dry{}}, Layer{1.0f, EngineStage{Choir{}}},
                      Layer{0.25f, Dry{}}};
  static_assert(decltype(voice)::latencySamples == 896);
  for (int pass = 0; pass < 2; ++pass) {
    for (int i = 0; i < 20; ++i) {
      Block block{};
      if (i == 0 || i == 10 || i == 19) {
        block[11] = 4000;
      }
      Block wet = block;
      reference.processBlock(wet.data());
      voice.processBlock(block.data());
      if (i == 7 || i == 17) {
        wet[11] += 3000;
      }
      require(block == wet, "dry speech out of sync with Choir or stale delay");
    }
    voice.reset();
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
    testEvents();
    testAlignment();
    testPitch();
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
