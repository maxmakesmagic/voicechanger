#include "ToneEffects.h"

#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {

using namespace voicechanger;
using Block = std::array<float, AUDIO_BLOCK_SAMPLES>;

void require(bool ok, const char *message)
{
  if (!ok) {
    throw std::runtime_error(message);
  }
}

template <class Stage>
Block constant(Stage &stage, float value)
{
  Block block;
  block.fill(value);
  stage.process(block.data(), {});
  return block;
}

template <class Stage>
void checkLifecycle(Stage stage)
{
  static_assert(!Stage::needsSpeech && !Stage::needsPitch && !Stage::latencySamples);
  require(constant(stage, 0) == Block{}, "silent input generated sound");
  stage.reset();
  const auto first = constant(stage, 12000);
  constant(stage, -24000);
  stage.reset();
  require(constant(stage, 12000) == first, "reset changed the first block");
  // Even the lowest and most resonant filter must eventually go silent.
  for (int i = 0; i < 1100; ++i) {
    constant(stage, 0);
  }
  require(constant(stage, 0) == Block{}, "effect never reached silence");
}

void testDigital()
{
  BitCrusher crusher(8);
  Block samples{0, 127, 129, -129, 256, 32767, -32768};
  crusher.process(samples.data(), {});
  require(samples == Block{0, 0, 256, -256, 256, 32512, -32768},
          "bit depth did not give the expected signed levels");

  SampleRateReducer reducer(6);
  for (int start = 0; start < 512; start += AUDIO_BLOCK_SAMPLES) {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      samples[i] = start + i;
    }
    reducer.process(samples.data(), {});
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      require(samples[i] == ((start + i) / 6) * 6, "sample hold lost its place");
    }
  }
}

template <class Stage>
float gainAt(Stage stage, float hz)
{
  Block samples{};
  double input = 0, output = 0;
  for (int block = 0; block < 128; ++block) {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      const int n = block * AUDIO_BLOCK_SAMPLES + i;
      samples[i] = 1000 * std::sin(6.283185307 * hz * n / AUDIO_SAMPLE_RATE_EXACT);
      if (block >= 64) {
        input += samples[i] * samples[i];
      }
    }
    stage.process(samples.data(), {});
    if (block >= 64) {
      for (float sample : samples) {
        output += sample * sample;
      }
    }
  }
  return std::sqrt(output / input);
}

void testFrequencyResponse()
{
  const BandPass phone(300, 3400);
  require(gainAt(phone, 100) < 0.15f && gainAt(phone, 1000) > 0.95f &&
          gainAt(phone, 10000) < 0.1f, "band-pass did not isolate speech frequencies");
  require(std::abs(gainAt(phone, 300) - 0.707f) < 0.01f &&
          std::abs(gainAt(phone, 3400) - 0.707f) < 0.01f, "wrong band edges");

  const ResonantFilter cavity(800, 4);
  require(std::abs(gainAt(cavity, 100) - 1) < 0.03f &&
          std::abs(gainAt(cavity, 800) - 4) < 0.02f && gainAt(cavity, 4000) < 0.05f,
          "resonance failed to keep bass and emphasize the selected frequency");
  require(gainAt(ResonantFilter{800, 1}, 800) < 1.01f, "lower Q kept the same peak");
}

void testClipAndTremolo()
{
  SoftClip clip(4);
  Block samples{0, 100, 10000, 20000, -20000, 32767};
  clip.process(samples.data(), {});
  require(samples[0] == 0 && samples[1] > 390 && samples[3] == -samples[4],
          "soft clipping changed silence, low drive gain or polarity");
  require(samples[2] < samples[3] && samples[3] < 2 * samples[2] &&
          samples[3] < samples[5] && samples[5] < 32768, "peaks were not rounded");

  Tremolo tremolo(10, 0.6f);
  int dips = 0;
  bool below = false;
  for (int block = 0; block < 344; ++block) {
    for (float sample : constant(tremolo, 1000)) {
      require(sample >= 399.9f && sample <= 1000.1f, "wrong tremolo depth");
      if (!below && sample < 401) {
        ++dips;
      }
      below = sample < 401;
    }
  }
  require(dips == 10, "tremolo lost phase or pulsed at the wrong rate");
}

void testCompressor()
{
  Compressor compressor(-20, 2);
  require(constant(compressor, 1000).back() == 1000, "compressed a quiet input");
  const auto attack = constant(compressor, -32768);
  // 0 dBFS is 20 dB above the threshold. A 2:1 ratio puts it at -10 dBFS.
  require(attack.front() < -32000 && std::abs(attack.back() + 10362) < 1,
          "wrong compression ratio or attack");
  const auto release = constant(compressor, 1000);
  require(release.front() < release.back() && release.back() < 400,
          "compressor did not release gradually");
  for (int block = 0; block < 256; ++block) {
    constant(compressor, 1000);
  }
  require(constant(compressor, 1000).back() > 999, "compression never released");
}

void testNoiseAndSquelch()
{
  NoiseInjection noise(0.1f);
  const auto hiss = constant(noise, 10000);
  bool louder = false, quieter = false;
  for (float sample : hiss) {
    require(sample >= 9000 && sample <= 11000, "static exceeded the requested amount");
    louder |= sample > 10800;
    quieter |= sample < 9200;
  }
  require(louder && quieter, "static did not vary around the input");
  require(constant(noise, 0) == Block{}, "static continued through silence");

  Squelch squelch(-20, 10);
  require(constant(squelch, 3000) == Block{}, "background sound opened the channel");
  const auto open = constant(squelch, -4000);
  require(open.front() > -100 && open.back() == -4000, "channel did not fade in");
  for (int block = 0; block < 6; ++block) {
    const auto quiet = constant(squelch, 100);
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      const int n = block * AUDIO_BLOCK_SAMPLES + i;
      if (n < 441) {
        require(quiet[i] == 100, "channel closed before 10 ms elapsed");
      } else if (n < 661) {
        require(quiet[i] > 0 && quiet[i] < 100, "channel did not fade out");
      } else {
        require(quiet[i] == 0, "squelch failed to mute background sound");
      }
    }
  }
}

} // namespace

int main()
{
  try {
    testDigital();
    testFrequencyResponse();
    testClipAndTremolo();
    testCompressor();
    testNoiseAndSquelch();
    checkLifecycle(BitCrusher{2});
    checkLifecycle(SampleRateReducer{6});
    checkLifecycle(BandPass{40, 16000});
    checkLifecycle(ResonantFilter{40, 8});
    checkLifecycle(ResonantFilter{16000, 8});
    checkLifecycle(SoftClip{32});
    checkLifecycle(Tremolo{5, 1});
    checkLifecycle(Compressor{-18, 4});
    checkLifecycle(NoiseInjection{1});
    checkLifecycle(Squelch{-42, 100});
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
