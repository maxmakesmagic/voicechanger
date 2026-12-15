#include "DelayEffects.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

using namespace voicechanger;
using Samples = std::vector<float>;
constexpr unsigned second = static_cast<unsigned>(AUDIO_SAMPLE_RATE_EXACT);
constexpr double twoPi = 6.283185307179586;

void require(bool ok, const char *message)
{
  if (!ok) {
    throw std::runtime_error(message);
  }
}

template <class Stage>
Samples process(Stage &stage, Samples samples)
{
  static_assert(!Stage::needsSpeech && !Stage::needsPitch && Stage::latencySamples == 0);
  require(samples.size() % AUDIO_BLOCK_SAMPLES == 0, "incomplete input block");
  for (unsigned i = 0; i < samples.size(); i += AUDIO_BLOCK_SAMPLES) {
    stage.process(samples.data() + i, {});
  }
  return samples;
}

template <class Stage>
void checkReset(Stage &stage)
{
  Samples input(32768);
  for (unsigned i = 0; i < input.size(); ++i) {
    input[i] = 8000 * std::sin(twoPi * 113 * i / second);
  }
  stage.reset();
  const auto first = process(stage, input);
  stage.reset();
  require(first == process(stage, input), "reset changed the sound");
  const Samples quiet(65536);
  const auto tail = process(stage, quiet);
  require(std::all_of(tail.begin() + second, tail.end(), [](float x) { return x == 0; }),
          "effect did not fall silent");
  process(stage, input);
  stage.reset();
  require(process(stage, quiet) == quiet, "sound carried over after reset");
}

void testFlanger()
{
  Flanger stage{4, 3, 0.5f};
  Samples input(16384);
  // A quarter and three quarters of a sweep put the delay at each extreme.
  const unsigned high = second / 16, low = 3 * second / 16;
  input[high] = input[low] = 8000;
  const auto output = process(stage, input);
  require(output[high] == 4000 && output[low] == 4000, "wrong flanger dry gain");
  require(output[high + 140] + output[high + 141] + output[high + 142] > 3900,
          "flanger missed its longest delay");
  require(output[low + 8] > 0 && output[low + 9] > 0 &&
          output[low + 8] + output[low + 9] > 3900,
          "flanger skipped the fractional delay at the bottom of its sweep");
  Flanger dry{5, 10, 0};
  require(process(dry, input) == input, "dry flanger changed speech");
  checkReset(stage);
}

void testMultiTapDelay()
{
  static_assert(sizeof(MultiTapDelay<500>) < 45000, "share one half-second PCM buffer");
  static_assert(sizeof(MultiTapDelay<2>) < 256, "short taps should use less memory");
  MultiTapDelay<500> stage{{10, 500}, {0.5f, 0.25f}, 1};
  Samples input(65536), expected(input.size());
  for (unsigned start : {127U, 23000U}) {
    const float pulse = start == 127 ? 8000 : -8000;
    input[start] = expected[start] = pulse;
    expected[start + 441] = pulse / 2;
    expected[start + 22050] = pulse / 4;
  }
  require(process(stage, input) == expected, "echo timing, gain or repeat count changed");
  MultiTapDelay<2> wet{{1.75f, 2}, {1, 0.5f}, 0};
  const auto output = process(wet, input);
  require(output[127] == 0 && output[127 + 77] == 8000 && output[127 + 88] == 4000,
          "short taps changed the dry gain or rounded the times to whole milliseconds");
  checkReset(stage);
}

void testGranular()
{
  Granular stage{20, 60, 1};
  Samples input(24576);
  // A ramp labels every sample with its original time. Replaying older
  // grains moves backward and skipping ahead moves faster than the ramp.
  for (unsigned i = 0; i < input.size(); ++i) {
    input[i] = static_cast<float>(i);
  }
  const auto output = process(stage, input);
  bool repeated = false, skipped = false;
  constexpr int halfGrain = 441;
  for (unsigned i = 2646; i < input.size(); ++i) {
    require(output[i] <= i + 0.01f && output[i] >= i - 2646.01f,
            "grain exceeded its 60 ms scatter range");
    require(std::abs(output[i] - output[i - 1]) < 11, "grain changed without a crossfade");
    const float advance = output[i] - output[i - halfGrain];
    repeated |= advance < -halfGrain;
    skipped |= advance > 2 * halfGrain;
  }
  require(repeated && skipped, "grains did not rearrange the speech");
  Granular dry{5, 200, 0};
  require(process(dry, input) == input, "dry grains changed speech");
  checkReset(stage);
}

void testConvolution()
{
  Convolution stage{0.5f, -0.25f, 0.125f};
  Samples input(512), expected(input.size());
  // These responses overlap across the block boundary and cancel in part.
  input[127] = 4000.5f;
  input[128] = 8001;
  expected[127] = 2000.25f;
  expected[128] = 3000.375f;
  expected[129] = -1500.1875f;
  expected[130] = 1000.125f;
  require(process(stage, input) == expected, "wrong convolution across blocks");
  checkReset(stage);
}

double amplitude(const Samples &output, int hz)
{
  // Integrate a whole second after the filters have settled. This separates
  // tones one hertz apart without assuming the output phase.
  double sine = 0, cosine = 0;
  for (unsigned i = 0; i < second; ++i) {
    const double angle = twoPi * hz * i / second;
    const float sample = output[output.size() - second + i];
    sine += sample * std::sin(angle);
    cosine += sample * std::cos(angle);
  }
  return 2 * std::hypot(sine, cosine) / second;
}

void testFrequencyShift()
{
  Samples input(65536);
  for (int hz : {100, 1700}) {
    for (unsigned i = 0; i < input.size(); ++i) {
      input[i] += 4000 * std::sin(twoPi * hz * i / second);
    }
  }
  FrequencyShift bypass{0};
  require(process(bypass, input) == input, "zero offset changed the sound");
  for (int shift : {-37, 37}) {
    FrequencyShift stage(static_cast<float>(shift));
    const auto output = process(stage, input);
    for (int hz : {100, 1700}) {
      require(std::abs(amplitude(output, hz + shift) - 4000) < 40,
              "frequency offset was missing or applied in the wrong direction");
      require(amplitude(output, hz - shift) < 40 && amplitude(output, hz) < 40,
              "frequency shift left the mirror tone or the original");
    }
    checkReset(stage);
  }
}

} // namespace

int main()
{
  try {
    testFlanger();
    testMultiTapDelay();
    testGranular();
    testConvolution();
    testFrequencyShift();
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
