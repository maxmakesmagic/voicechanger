#include "MicrophoneGate.h"
#include "PassThrough.h"
#include "VoiceControl.h"

#include <array>
#include <cmath>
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

// Alternate the sign to give the detector a known RMS level without DC.
Block signal(int level)
{
  Block block;
  for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
    block[i] = i % 2 ? level : -level;
  }
  return block;
}

void testThresholdsAndTiming()
{
  MicrophoneGate gate;
  auto process = [&](int level, int blocks = 1) {
    Block block{};
    for (int i = 0; i < blocks; ++i) {
      block = signal(level);
      gate.processBlock(block.data());
    }
    return block;
  };

  // The gate opens at about 130 PCM steps and closes below 82.
  require(process(120) == signal(15), "quiet input did not start 18 dB down");
  const auto attack = process(140);
  require(attack.front() < -16 && attack.front() > -21 &&
            attack.back() > 130 && attack.back() < 140 && process(140).back() == 140,
          "the gate did not fade in over 3 ms");
  require(process(90, 80) == signal(90), "the gate closed between its thresholds");
  require(process(64, 41) == signal(64), "the gate cut a short pause");
  // Each 14 blocks takes about 40 ms at 44.1 kHz.
  const auto halfway = process(64, 14);
  require(halfway.back() >= 34 && halfway.back() <= 39, "wrong release rate");
  require(process(64, 15) == signal(8), "the gate did not settle after 80 ms");
}

void testHum()
{
  MicrophoneGate gate;
  for (int b = 0; b < 128; ++b) {
    auto input = signal(b < 96 ? 0 : 500);
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      const int n = b * AUDIO_BLOCK_SAMPLES + i;
      const double phase = 6.283185307 * 50 * n / AUDIO_SAMPLE_RATE_EXACT;
      input[i] += std::lround(340 * std::sin(phase));
    }
    auto output = input;
    gate.processBlock(output.data());
    if (b >= 80 && b < 96) {
      for (int sample : output) {
        require(std::abs(sample) <= 43, "50 Hz hum held the gate open");
      }
    } else if (b >= 98) {
      require(output == input, "the detector filtered the audible signal");
    }
  }
}

void testBypass()
{
  PassThrough voice;
  MicrophoneVoice engine{voice};
  VoiceControl control{engine};
  auto process = [&](int level) {
    auto block = signal(level);
    control.processBlock(block.data());
    return block;
  };
  require(process(64) == signal(8), "the active voice missed the gate");
  process(500);
  control.setEnabled(false);
  process(64);
  process(64);
  control.service();
  require(process(64) == signal(64), "the gate attenuated bypass");
  control.setEnabled(true);
  process(64);
  process(64);
  require(process(64) == signal(8), "the gate stayed open across a switch reset");
}

struct StereoVoice {
  static constexpr bool stereo = true;
  static constexpr unsigned latencySamples = 128;
  int received = 0;

  void reset() { received = 0; }

  void processBlock(int16_t *left, int16_t *right)
  {
    received = left[0];
    if (right) {
      right[0] = 1000;
    }
  }
};

void testStereo()
{
  StereoVoice voice;
  MicrophoneVoice engine{voice};
  static_assert(isStereo<decltype(engine)> && decltype(engine)::latencySamples == 128);
  Block left = signal(64), right{};
  engine.processBlock(left.data(), right.data());
  require(voice.received == -8 && right[0] == 1000, "gate must precede the stereo effect");
  left = signal(120);
  engine.processBlock(left.data(), nullptr);
  require(left == signal(120) && voice.received == -15,
          "allocation failure changed the dry output or skipped the gated input");
  engine.reset();
  require(voice.received == 0, "the gate did not reset the stereo effect");
}

} // namespace

int main()
{
  try {
    testThresholdsAndTiming();
    testHum();
    testBypass();
    testStereo();
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
