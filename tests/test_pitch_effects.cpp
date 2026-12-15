#include "PitchEffects.h"
#include "VoicePipeline.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

using namespace voicechanger;
using Samples = std::vector<float>;
constexpr double twoPi = 6.283185307179586;
constexpr int rate = AUDIO_SAMPLE_RATE_EXACT;
constexpr int latency = 896;

static_assert(FormantShift::latencySamples == latency && !FormantShift::needsSpeech);
static_assert(Harmony::latencySamples == latency && !Harmony::needsSpeech);
static_assert(PitchQuantizer::latencySamples == latency && PitchQuantizer::needsPitch);

void require(bool ok, const char *message)
{
  if (!ok) {
    throw std::runtime_error(message);
  }
}

Samples tone(double hz, int blocks = 384)
{
  Samples samples(blocks * AUDIO_BLOCK_SAMPLES);
  for (size_t i = 0; i < samples.size(); ++i) {
    samples[i] = std::round(6000 * std::sin(twoPi * hz * i / rate));
  }
  return samples;
}

template <class Stage>
Samples render(Stage &stage, Samples samples, SpeechFrame speech = {})
{
  for (size_t i = 0; i < samples.size(); i += AUDIO_BLOCK_SAMPLES) {
    stage.process(samples.data() + i, speech);
  }
  for (float sample : samples) {
    require(std::isfinite(sample), "non-finite output");
  }
  return samples;
}

// Project the settled signal onto a sinusoid at the frequency of interest.
double amplitude(const Samples &samples, double hz, int count = rate)
{
  double real = 0, imag = 0;
  for (int i = 0; i < count; ++i) {
    const float x = samples[samples.size() - count + i];
    const double angle = twoPi * hz * i / rate;
    real += x * std::cos(angle);
    imag += x * std::sin(angle);
  }
  return 2 * std::hypot(real, imag) / count;
}

void testPitchLayer()
{
  const auto input = tone(225, 64);
  for (float ratio : {0.8f, 1.0f, 1.25f}) {
    PitchShiftProcessor reference{ratio};
    VoicePipeline solo{Layer{1.0f, EngineStage{PitchShiftProcessor{ratio}}}};
    VoicePipeline chain{Layer{1.0f, EngineStage{PitchShiftProcessor{ratio}}, RingMod{74}}};
    RingMod ring{74};
    for (size_t i = 0; i < input.size(); i += AUDIO_BLOCK_SAMPLES) {
      std::array<int16_t, AUDIO_BLOCK_SAMPLES> expected{};
      std::copy_n(input.data() + i, expected.size(), expected.begin());
      auto shifted = expected;
      auto filtered = expected;
      reference.processBlock(expected.data());
      solo.processBlock(shifted.data());
      require(shifted == expected, "pitch layer changed the processor output");

      float samples[AUDIO_BLOCK_SAMPLES];
      std::copy(expected.begin(), expected.end(), samples);
      ring.process(samples, {});
      chain.processBlock(filtered.data());
      for (size_t j = 0; j < filtered.size(); ++j) {
        require(filtered[j] == static_cast<int16_t>(samples[j]),
                "filter did not receive the pitch shifter output");
      }
    }
  }
}

void testFormants()
{
  // A periodic vowel with a broad resonance around its 16th harmonic.
  constexpr int period = 256;
  constexpr double fundamental = double(rate) / period;
  std::array<float, period> vowel{};
  for (int h = 1; h <= 55; ++h) {
    const double distance = (h - 16) / 3.75;
    const double gain = 100 * std::exp(2.35 * std::exp(-0.5 * distance * distance));
    for (int i = 0; i < period; ++i) {
      vowel[i] += gain * std::cos(twoPi * h * i / period + 0.173 * h * h);
    }
  }
  Samples input(64 * period);
  for (size_t i = 0; i < input.size(); ++i) {
    input[i] = vowel[i % period];
  }
  for (float ratio : {0.8f, 1.25f}) {
    FormantShift stage(ratio);
    const auto output = render(stage, input);
    const auto at = [&](double h) { return amplitude(output, h * fundamental, 8192); };
    require(at(1) > 10 && at(1) > 5 * at(ratio), "formant shift moved the note");
    int peak = 0;
    double best = 0;
    for (int h = 8; h <= 24; ++h) {
      const double sum = at(h - 1) + at(h) + at(h + 1);
      if (sum > best) {
        best = sum;
        peak = h;
      }
    }
    require(std::abs(peak - 16 * ratio) <= 2, "vowel resonance moved by the wrong ratio");
  }
}

void testQuantizer()
{
  // Exercise both sides of A3 through the pipeline's real pitch detector.
  for (int hz : {215, 225}) {
    VoicePipeline pipeline{Layer{1, PitchQuantizer{1}}};
    auto output = tone(hz);
    int16_t block[AUDIO_BLOCK_SAMPLES];
    for (size_t i = 0; i < output.size(); i += AUDIO_BLOCK_SAMPLES) {
      std::copy_n(output.data() + i, AUDIO_BLOCK_SAMPLES, block);
      pipeline.processBlock(block);
      std::copy_n(block, AUDIO_BLOCK_SAMPLES, output.data() + i);
    }
    require(amplitude(output, 220) > 3000 && amplitude(output, hz) < 500,
            "pitch did not snap to the nearest note");
  }

  PitchQuantizer partial(0.5f);
  SpeechFrame speech{};
  speech.speaking = true;
  speech.pitchHz = 225;
  const auto halfway = render(partial, tone(225), speech);
  require(amplitude(halfway, std::sqrt(220 * 225)) > 3000,
          "partial correction did not move halfway in semitones");
  speech.pitchHz = 0;
  const auto unvoiced = render(partial, tone(225), speech);
  require(amplitude(unvoiced, 225) > 3000, "lost pitch still corrected the note");
}

void testHarmony()
{
  const auto input = tone(220);
  Harmony fifth(7, 0.4f);
  const auto mixed = render(fifth, input);
  require(std::abs(amplitude(mixed, 220) - 3600) < 100, "wrong original voice gain");
  require(amplitude(mixed, 329.63) > 500, "missing upper fifth");
  Harmony bass(-12, 1);
  const auto lower = render(bass, input);
  require(amplitude(lower, 110) > 1000 && amplitude(lower, 220) < 100,
          "second voice did not move down an octave");
}

void testAlignment()
{
  Samples input(24 * AUDIO_BLOCK_SAMPLES);
  input[37] = -12000;
  FormantShift shifted(1.25f);
  FormantShift neutral(1);
  Harmony dry(7, 0);
  const auto output = render(shifted, input);
  require(std::abs(output[latency + 37] + 12000) < 1, "formant latency changed");
  Samples expected(input.size());
  expected[latency + 37] = -12000;
  require(render(neutral, input) == expected, "neutral formant shift lost alignment");
  require(render(dry, input) == expected, "harmony dry signal lost alignment");
}

template <class Stage>
void testReset(Stage stage)
{
  SpeechFrame speech{};
  speech.speaking = true;
  speech.pitchHz = 225;
  const auto input = tone(225, 33); // Stop halfway through a hop.
  const auto first = render(stage, input, speech);
  stage.reset();
  const Samples silence(input.size());
  require(render(stage, silence) == silence, "reset leaked buffered audio");
  stage.reset();
  require(render(stage, input, speech) == first, "reset changed phase or settings");
}

} // namespace

int main()
{
  try {
    testPitchLayer();
    testFormants();
    testQuantizer();
    testHarmony();
    testAlignment();
    testReset(FormantShift{0.5f});
    testReset(FormantShift{2});
    testReset(PitchQuantizer{1});
    testReset(Harmony{7, 0.4f});
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
