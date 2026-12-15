#include "Metallic.h"
#include "VoiceStream.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {

using namespace voicechanger;
using Block = std::array<int16_t, AUDIO_BLOCK_SAMPLES>;

constexpr Metallic::Preset foundry{52.0f, {79, 41}, {0.56f, -0.31f}};
static_assert(foundry.valid());
static_assert(Metallic::Preset{1, {1, 128}, {0, 0}}.valid());
static_assert(!Metallic::Preset{0, {1, 128}, {0, 0}}.valid());
static_assert(!Metallic::Preset{52, {0, 1}, {0, 0}}.valid());
static_assert(!Metallic::Preset{52, {1, 129}, {0, 0}}.valid());
static_assert(!Metallic::Preset{52, {1, 2}, {0.5f, -0.5f}}.valid());

void require(bool condition, const char *message)
{
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void testMetallic()
{
  auto bad = foundry;
  bad.feedback[1] = std::numeric_limits<float>::quiet_NaN();
  require(!bad.valid(), "accepted NaN feedback");

  Metallic engine{foundry};
  Block samples{};
  engine.processBlock(samples.data());
  require(samples == Block{}, "carrier leaked through silence");

  engine.reset();
  samples[0] = INT16_MAX;
  engine.processBlock(samples.data());
  const Block impulse = samples;
  require(std::abs(impulse[0] - 13381) <= 1 &&
            std::abs(impulse[41] + 7569) <= 1 &&
            std::abs(impulse[79] - 10588) <= 1,
          "Foundry impulse or feedback taps changed");

  for (int i = 0; i < 4096; ++i) {
    samples.fill(i % 2 == 0 ? INT16_MAX : INT16_MIN);
    engine.processBlock(samples.data());
    for (int sample : samples) {
      require(std::abs(sample) <= 32000, "soft limiter exceeded its bound");
    }
  }
  for (int i = 0; i < 256; ++i) {
    samples.fill(0);
    engine.processBlock(samples.data());
  }
  require(samples == Block{}, "Foundry failed to decay to silence");

  engine.reset();
  samples[0] = INT16_MAX;
  engine.processBlock(samples.data());
  require(samples == impulse, "reset retained phase or delay state");
}

// A constant output makes the exact ramp shape observable at every sample.
struct TestEngine {
  static constexpr unsigned latencySamples = 896;
  int blocks = 0;
  int resets = 0;

  void processBlock(int16_t *samples)
  {
    ++blocks;
    std::fill_n(samples, AUDIO_BLOCK_SAMPLES, -8192);
  }

  void reset() { ++resets; }
};

// Opposite outputs expose swapped channels and fades from the wrong sample.
struct StereoTestEngine : TestEngine {
  static constexpr bool stereo = true;
  int fallbacks = 0;

  void processBlock(int16_t *left, int16_t *right)
  {
    if (!right) {
      ++blocks;
      ++fallbacks;
      return;
    }
    TestEngine::processBlock(left);
    std::fill_n(right, AUDIO_BLOCK_SAMPLES, 8192);
  }
};

static_assert(!isStereo<TestEngine>);
static_assert(isStereo<StereoTestEngine>);

template <class Engine>
void testTransitions(OffMode mode)
{
  Engine engine;
  VoiceControl<Engine> control{engine, mode};
  const int off = mode == OffMode::Mute ? 0 : 4096;
  const int leftStep = (off + 8192) / 256;
  const int rightStep = (off - 8192) / 256;
  Block left{}, right{};
  auto process = [&] {
    left.fill(4096);
    control.processBlock(left.data(), isStereo<Engine> ? right.data() : nullptr);
  };
  process();
  control.setEnabled(false);

  int expectedLeft = -8192;
  int expectedRight = 8192;
  for (int block = 0; block < 2; ++block) {
    process();
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      expectedLeft += leftStep;
      expectedRight += rightStep;
      require(left[i] == expectedLeft, "wrong fade to off");
      if constexpr (isStereo<Engine>) {
        require(right[i] == expectedRight, "wrong right fade to off");
      }
    }
  }
  require(engine.resets == 0, "callback performed a foreground reset");
  control.service();
  control.service();
  require(engine.resets == 1, "switching off must reset exactly once");

  left.fill(INT16_MAX);
  left[0] = INT16_MIN;
  const Block input = left;
  right.fill(1234);
  control.processBlock(left.data(), isStereo<Engine> ? right.data() : nullptr);
  require(left == (mode == OffMode::Mute ? Block{} : input),
          "off mode altered dry samples or leaked audio while muted");
  if constexpr (isStereo<Engine>) {
    require(right == left, "off mode did not copy bypass or mute to the right");
  }
  require(engine.blocks == 1, "engine recorded speech while off");

  control.setEnabled(true);
  for (int block = 0; block < 9; ++block) {
    process();
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      if (block >= 7) {
        expectedLeft -= leftStep;
        expectedRight -= rightStep;
      }
      require(left[i] == expectedLeft, "wrong priming delay or fade to wet");
      if constexpr (isStereo<Engine>) {
        require(right[i] == expectedRight, "wrong right priming delay or fade to wet");
      }
    }
  }
  require(engine.blocks == 10, "engine did not run during priming");
}

void testRapidReactivation()
{
  Metallic engine{foundry};
  VoiceControl<Metallic> control{engine};
  Block samples{};
  samples.back() = INT16_MAX;
  control.processBlock(samples.data());
  control.setEnabled(false);
  control.setEnabled(true);

  // While the foreground is busy, finish the fade and stay in bypass.
  for (int i = 0; i < 3; ++i) {
    samples.fill(INT16_MIN);
    control.processBlock(samples.data());
  }
  require(samples.back() == INT16_MIN, "resumed before the foreground reset");
  control.service();

  for (int i = 0; i < 8; ++i) {
    samples.fill(0);
    control.processBlock(samples.data());
    require(samples == Block{}, "old tail or bypassed speech escaped on resume");
  }
  samples[0] = INT16_MAX;
  control.processBlock(samples.data());
  require(samples[0] != INT16_MAX, "voice remained bypassed");
}

void testSwitch()
{
  VoiceSwitch button{true};
  require(button.update(false, 1) && button.update(true, 3) &&
            button.update(false, 7) && button.update(false, 26),
          "contact bounce switched the voice off");
  require(!button.update(false, 27), "stable switch did not turn off");
  require(!button.update(true, UINT32_MAX - 9) && !button.update(true, 9) &&
            button.update(true, 10),
          "switch timing broke across timer rollover");
}

void testAudioStream()
{
  AudioStream::resetTestState();
  Metallic engine{foundry};
  VoiceStream<Metallic> stream{engine};
  stream.update();
  require(AudioStream::transmissionCount() == 0 && AudioStream::releaseCount() == 0,
          "stream produced output without input");

  // Processing stays in-place even if no other audio blocks are available.
  AudioStream::setTestAllocationFailure(true);
  for (int i = 0; i < 8; ++i) {
    stream.control.setEnabled(i == 0 || i >= 5);
    audio_block_t block{};
    block.data[0] = INT16_MAX;
    AudioStream::queueTestInput(&block);
    stream.update();
    require(AudioStream::lastTransmitted() == &block &&
              !AudioStream::hasOutstandingBlocks() &&
              AudioStream::ownershipErrorCount() == 0,
            "stock voice lost ownership of the input block");
    if (i == 0 || i == 7) {
      require(block.data[0] != INT16_MAX, "enabled voice did not run");
    } else if (i == 3 || i == 4) {
      require(block.data[0] == INT16_MAX, "bypass modified the dry input");
    }
  }
  require(AudioStream::transmissionCount() == 8 && AudioStream::releaseCount() == 8,
          "stream must transmit and release each block exactly once");
  AudioStream::resetTestState();
}

void testStereoStream()
{
  AudioStream::resetTestState();
  StereoTestEngine engine;
  VoiceStream<StereoTestEngine> stream{engine, OffMode::Mute};
  stream.update();
  require(AudioStream::transmissionCount() == 0 && AudioStream::releaseCount() == 0 &&
            !AudioStream::hasOutstandingBlocks(),
          "stereo stream allocated or transmitted without input");

  audio_block_t input{};
  auto process = [&](bool fail) {
    std::fill_n(input.data, AUDIO_BLOCK_SAMPLES, 4096);
    const auto releases = AudioStream::releaseCount();
    const auto count = AudioStream::channelTransmissionCount(0);
    AudioStream::setTestAllocationFailure(fail);
    AudioStream::queueTestInput(&input);
    stream.update();
    require(AudioStream::channelTransmissionCount(0) == count + 1 &&
              AudioStream::channelTransmissionCount(1) == count + 1 &&
              AudioStream::lastTransmitted(0) == &input &&
              (AudioStream::lastTransmitted(1) == &input) == fail,
            "stereo stream sent the wrong blocks");
    require(AudioStream::releaseCount() == releases + (fail ? 1 : 2) &&
              !AudioStream::hasOutstandingBlocks() &&
              AudioStream::ownershipErrorCount() == 0,
            "stereo stream lost ownership of an audio block");
  };
  auto check = [](int left, int right) {
    const auto *l = AudioStream::transmittedSnapshot(0);
    const auto *r = AudioStream::transmittedSnapshot(1);
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      require(l->data[i] == left && r->data[i] == right, "wrong stereo output");
    }
  };

  process(false);
  check(-8192, 8192);
  process(true);
  check(4096, 4096);
  require(engine.blocks == 2 && engine.fallbacks == 1,
          "allocation failure stopped the engine clock");

  stream.control.setEnabled(false);
  process(false);
  require(input.data[0] == 4080 && AudioStream::transmittedSnapshot(1)->data[0] == 4080,
          "fade did not start from the last dry block on both channels");
  process(false);
  stream.control.service();
  process(true);
  check(0, 0);
  require(engine.blocks == 2 && engine.resets == 1, "mute fed audio to the engine");

  stream.control.setEnabled(true);
  process(true);
  check(4096, 4096);
  for (int block = 0; block < 8; ++block) {
    process(false);
  }
  require(input.data[AUDIO_BLOCK_SAMPLES - 1] == -8192 &&
            AudioStream::transmittedSnapshot(1)->data[AUDIO_BLOCK_SAMPLES - 1] == 8192 &&
            engine.blocks == 11 && engine.fallbacks == 2,
          "a missed right block delayed stereo recovery");
  AudioStream::resetTestState();
}

} // namespace

int main()
{
  try {
    testMetallic();
    testTransitions<TestEngine>(OffMode::Bypass);
    testTransitions<TestEngine>(OffMode::Mute);
    testTransitions<StereoTestEngine>(OffMode::Bypass);
    testTransitions<StereoTestEngine>(OffMode::Mute);
    testRapidReactivation();
    testSwitch();
    testAudioStream();
    testStereoStream();
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
