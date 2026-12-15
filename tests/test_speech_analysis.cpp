#include "SpeechAnalysis.h"

#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {

using namespace voicechanger;
using Block = std::array<int16_t, AUDIO_BLOCK_SAMPLES>;

static_assert(sizeof(SpeechAnalysis<false>) < sizeof(Block),
              "disabling pitch must remove its history buffer");

void require(bool condition, const char *message)
{
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void testLevelAndBrightness()
{
  SpeechAnalysis<false> analysis;
  Block block{};
  auto frame = analysis.analyze(block.data());
  require(frame.level == 0 && frame.brightness == 0 && frame.pitchHz == 0,
          "silence must return zero measurements");
  block.fill(INT16_MIN);
  frame = analysis.analyze(block.data());
  require(frame.level == 1 && frame.brightness == 0, "wrong full scale level");
  for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
    block[i] = i % 2 ? 16384 : -16384;
  }
  frame = analysis.analyze(block.data());
  require(frame.level == 0.5f && frame.brightness > 0.99f && frame.brightness <= 1,
          "rapid changes must raise brightness without changing the RMS scale");
}

void testSpeechEdges()
{
  SpeechAnalysis<false> analysis;
  Block block{};
  block[0] = INT16_MAX;
  const auto click = analysis.analyze(block.data());
  require(!click.speaking && !click.started && !click.onset, "click opened the gate");
  block.fill(300); // Between the opening and closing thresholds.
  for (int i = 0; i < 64; ++i) {
    const auto f = analysis.analyze(block.data());
    require(!f.speaking && !f.onset && !f.stopped, "quiet room opened the gate");
  }

  block.fill(2048);
  require(!analysis.analyze(block.data()).speaking, "speech started too soon");
  const auto start = analysis.analyze(block.data());
  require(start.speaking && start.started && start.onset && !start.stopped,
          "missing start event");
  block.fill(300);
  for (int i = 0; i < 64; ++i) {
    const auto f = analysis.analyze(block.data());
    require(f.speaking && !f.started && !f.stopped && !f.onset && f.quietSamples == 0,
            "gate chatter inside the hysteresis band");
  }

  block.fill(0);
  for (unsigned i = 1; i <= 53; ++i) {
    const auto f = analysis.analyze(block.data());
    require(f.quietSamples == i * AUDIO_BLOCK_SAMPLES, "incorrect quiet duration");
    require(f.speaking == (i < 52) && f.stopped == (i == 52) && !f.onset,
            "the stop event must fire once after 150 ms");
  }
}

void testOnsets()
{
  SpeechAnalysis<false> analysis;
  Block block{};
  for (int i = 0; i < 96; ++i) {
    block.fill(i == 32 || i == 40 || i == 64 ? 12000 : 1400);
    const auto f = analysis.analyze(block.data());
    require(f.onset == (i == 1 || i == 32 || i == 64),
            "missing syllable onset or double trigger during lockout");
    require(f.started == (i == 1), "a syllable restarted the phrase");
  }
}

void testPitch()
{
  SpeechAnalysis<true> tracking;
  SpeechAnalysis<false> plain;
  Block block{};
  for (float hz : {70.0f, 110.0f, 196.0f, 330.0f, 400.0f, 500.0f, 5400.0f}) {
    tracking.reset();
    plain.reset();
    for (int b = 0; b < 48; ++b) {
      for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
        const int n = b * AUDIO_BLOCK_SAMPLES + i;
        const double phase = 6.283185307179586 * hz * n / AUDIO_SAMPLE_RATE_EXACT;
        block[i] = static_cast<int16_t>(
          12000 * std::sin(phase) + 4000 * std::sin(2 * phase));
      }
      const auto f = tracking.analyze(block.data());
      const auto basic = plain.analyze(block.data());
      require(basic.pitchHz == 0 && basic.level == f.level &&
              basic.brightness == f.brightness && basic.onset == f.onset,
              "pitch tracking changed the other measurements");
      require(f.started == (b == 1), "reset retained the previous phrase");
      if (b < 10 || hz > 400) {
        require(f.pitchHz == 0, "pitch reported without a reliable in-range period");
      } else {
        require(std::abs(f.pitchHz - hz) < 1.0f, "wrong fundamental frequency");
      }
    }
    block.fill(0);
    const auto quiet = tracking.analyze(block.data());
    require(quiet.speaking && quiet.pitchHz == 0, "stale pitch during a pause");
  }
}

void testNoise()
{
  SpeechAnalysis<true> analysis;
  Block block{};
  block.fill(1024);
  for (int b = 0; b < 32; ++b) {
    require(analysis.analyze(block.data()).pitchHz == 0, "DC acquired a pitch");
  }
  analysis.reset();
  uint32_t seed = 12345;
  for (int b = 0; b < 256; ++b) {
    for (auto &sample : block) {
      seed = 1664525U * seed + 1013904223U;
      sample = static_cast<int16_t>(static_cast<int>(seed >> 24) - 128);
      if (b >= 128) {
        sample *= 100;
      }
    }
    const auto f = analysis.analyze(block.data());
    require(f.pitchHz == 0, "random noise acquired a pitch");
    if (b < 128) {
      require(!f.speaking && !f.onset && !f.stopped, "low noise triggered speech");
    }
  }
}

} // namespace

int main()
{
  try {
    testLevelAndBrightness();
    testSpeechEdges();
    testOnsets();
    testPitch();
    testNoise();
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
