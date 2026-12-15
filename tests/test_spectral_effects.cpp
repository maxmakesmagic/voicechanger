#include "SpectralVoices.h"
#include "VoiceEffects.h"
#include "VoicePipeline.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {

using namespace voicechanger;
using namespace voicechanger::spectral;
using Levels = std::array<float, bands>;
using Block = std::array<int16_t, AUDIO_BLOCK_SAMPLES>;

void require(bool condition, const char *message)
{
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void testCarriers()
{
  FilteredNoise wind;
  const float first = wind.generate({800}, 1.0f);
  require(first > 0 && first < 0.2f, "noise cutoff did not soften a step");
  require(wind.generate({800}, 1.0f) > first, "filter lost history");
  Sawtooth sawtooth;
  require(sawtooth.generate({110, 1}, 0.75f) == 0.75f, "noise mix was ignored");
  SampleLoop<3> loop;
  const SampleLoop<3>::Settings sample{0.5f, {1, 0, -1}};
  for (int i = 0; i < 6; ++i) {
    require(loop.generate(sample, 0) == 0.5f * sample.samples[i % 3], "loop did not repeat");
  }
}

void testBands()
{
  Levels levels{};
  levels[1] = 1;
  InvertBands::shape(levels.data(), 1);
  require(levels[bands - 2] == 1 && levels[1] == 0, "wrong inversion");
  SmearBands smear;
  smear.shape(levels.data(), 1);
  require(levels.back() > 0 && levels[bands - 3] == levels.back(), "missing neighbors");
  const float last = levels.back();
  levels.fill(0);
  smear.shape(levels.data(), 0);
  require(levels.back() > 0 && levels.back() < last, "smear did not decay");

  DelayBands delay;
  for (int frame = 0; frame < 160; ++frame) {
    levels.fill(frame == 0 ? 1 : 0);
    delay.shape(levels.data(), 1);
    for (int band = 0; band < bands; ++band) {
      require(levels[band] == (frame == 4 * band ? 1 : 0), "band delay or wrap changed");
    }
  }
}

void testFreeze()
{
  FreezeBands freeze;
  Levels vowel{};
  vowel[3] = 1;
  Levels levels = vowel;
  freeze.shape(levels.data(), 0.1f);
  for (int frame = 0; frame < 2000; ++frame) {
    levels.fill(0);
    levels.back() = frame == 0 ? 4 : 0;
    freeze.shape(levels.data(), frame == 0 ? 0.1f : 0);
    require(levels == vowel, "a hiss or pause erased the frozen vowel");
  }
  using Frozen = Processor<Noise, FreezeBands, AlignedMix>;
  VoicePipeline pipeline{Layer{1.0f, EngineStage{Frozen{
    2.0f, 22.0f, -51.0f, {}, {1, 0, 0}}}}};
  static_assert(Processor<Noise, DirectBands, WetDuckMix>::latencySamples == 896);
  static_assert(Processor<Noise, DirectBands, DuckMix>::latencySamples == 0);
  static_assert(sustains<decltype(pipeline)>);
  static_assert(!sustains<Processor<Noise, HoldBands, AlignedMix>>);
  Block block{};
  for (int b = 0; b < 400; ++b) {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      block[i] = b < 40 ? 8000 * std::sin((b * AUDIO_BLOCK_SAMPLES + i) * 0.03) : 0;
    }
    pipeline.processBlock(block.data());
  }
  require(block != Block{}, "the vowel faded during a pause");
  pipeline.reset();
  for (int b = 0; b < 16; ++b) {
    block.fill(0);
    pipeline.processBlock(block.data());
    require(block == Block{}, "the frozen vowel survived reset");
  }
}

} // namespace

int main()
{
  try {
    testCarriers();
    testBands();
    testFreeze();
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
