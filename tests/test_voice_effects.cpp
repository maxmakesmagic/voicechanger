#include "VoiceEffects.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

using namespace voicechanger;
using Block = std::array<float, AUDIO_BLOCK_SAMPLES>;
using Samples = std::vector<float>;

static_assert(!Dry::needsSpeech && !RingMod::needsSpeech && !Resonance::needsSpeech);
static_assert(Servo::needsSpeech && Shutdown::needsSpeech && Spark::needsSpeech);
static_assert(!Servo::needsPitch && !Spark::needsPitch && !Shutdown::needsPitch);
static_assert(Harmonic::needsSpeech && Harmonic::needsPitch);

void require(bool ok, const char *message)
{
  if (!ok) {
    throw std::runtime_error(message);
  }
}

template <class Stage>
Samples render(Stage &stage, SpeechFrame frame, int blocks)
{
  // A generator must replace every sample, including any silent suffix.
  Samples output(blocks * AUDIO_BLOCK_SAMPLES, 1234.0f);
  for (int i = 0; i < blocks; ++i) {
    stage.process(output.data() + i * AUDIO_BLOCK_SAMPLES, frame);
    frame.started = frame.onset = frame.stopped = false;
  }
  for (float sample : output) {
    require(std::abs(sample) < 32768.0f, "output exceeded the PCM range");
  }
  return output;
}

bool silent(const Samples &samples, int start = 0)
{
  return std::all_of(samples.begin() + start, samples.end(),
                     [](float x) { return x == 0; });
}

float frequency(const Samples &samples, int start, int count)
{
  int crossings = 0;
  for (int i = start + 1; i < start + count; ++i) {
    if (samples[i - 1] <= 0 && samples[i] > 0) {
      ++crossings;
    }
  }
  return crossings * AUDIO_SAMPLE_RATE_EXACT / count;
}

void testFilters()
{
  Block input{};
  input[0] = 8000;
  Dry{}.process(input.data(), {});
  require(input[0] == 8000, "dry path modified the signal");

  Resonance comb(193, -0.5f);
  comb.process(input.data(), {});
  require(input[0] == 4000, "comb direct gain changed");
  for (int offset = 128; offset < 512; offset += 128) {
    input.fill(0);
    comb.process(input.data(), {});
    for (int i = 0; i < 128; ++i) {
      const float expected = offset + i == 193 ? -2000 : offset + i == 386 ? 1000 : 0;
      require(input[i] == expected, "comb tap changed delay or polarity");
    }
  }
  comb.reset();
  input.fill(0);
  comb.process(input.data(), {});
  require(input == Block{}, "comb retained its tail after reset");

  Resonance longest(256, 0.95f);
  for (int block = 0; block < 512; ++block) {
    input.fill(-32768.0f);
    longest.process(input.data(), {});
    for (float y : input) {
      require(y >= -32768 && y < 0, "resonance grew beyond full scale");
    }
  }

  RingMod ring(237);
  const auto first = render(ring, {}, 128);
  require(std::abs(frequency(first, 0, first.size()) - 237) < 3,
          "ring carrier lost phase across blocks");
  ring.reset();
  require(render(ring, {}, 128) == first, "ring carrier reset changed phase");
}

void testServo()
{
  Servo servo(100, 900);
  require(silent(render(servo, {}, 2)), "servo tone played before speech");
  SpeechFrame frame{};
  frame.speaking = true;
  frame.level = 0.015f;
  const auto soft = render(servo, frame, 128);
  frame.level = 0.20f;
  const auto loud = render(servo, frame, 128);
  const auto fade = render(servo, {}, 256);
  require(std::abs(frequency(soft, 8192, 8192) - 207) < 8 &&
          std::abs(frequency(loud, 8192, 8192) - 700) < 8,
          "servo pitch did not follow speech volume");
  require(!silent(fade) && silent(fade, 30000), "servo tone did not fade to silence");
  render(servo, frame, 1);
  servo.reset();
  require(silent(render(servo, {}, 2)), "servo tone played after reset");

  Servo fixed(440, 440);
  for (float level : {0.015f, 0.20f}) {
    frame.level = level;
    const auto note = render(fixed, frame, 128);
    require(std::abs(frequency(note, 8192, 8192) - 440) < 8,
            "equal servo limits must keep the pitch steady");
  }
}

void testHarmonic()
{
  Harmonic harmonic(1.5f);
  SpeechFrame frame{};
  frame.level = 0.12f;
  frame.speaking = true;
  require(silent(render(harmonic, frame, 4)), "unvoiced input generated a note");
  frame.pitchHz = 160;
  const auto note = render(harmonic, frame, 100);
  require(std::abs(frequency(note, 0, note.size()) - 240) < 4, "wrong harmonic ratio");
  frame.pitchHz = 0;
  const auto release = render(harmonic, frame, 64);
  require(!silent(release) && silent(release, 5000), "note did not fade to silence");
  harmonic.reset();
  frame.pitchHz = 160;
  require(render(harmonic, frame, 100) == note, "harmonic reset changed the note");
}

template <class Stage>
void testTriggers()
{
  // Stresses can arrive 80 ms apart. A second trigger must not cut off a
  // longer burst, and the next trigger after it finishes must still work.
  Stage sustained(200, Trigger::Onset);
  SpeechFrame stress{};
  stress.onset = true;
  render(sustained, stress, 32);
  auto reference = sustained;
  require(render(sustained, stress, 40) == render(reference, {}, 40),
          "retrigger interrupted an active burst");
  require(!silent(render(sustained, stress, 1)), "lost the next burst");

  for (auto trigger : {Trigger::Start, Trigger::End, Trigger::Onset}) {
    Stage stage(20, trigger);
    for (auto event : {Trigger::Start, Trigger::End, Trigger::Onset}) {
      SpeechFrame frame{};
      frame.started = event == Trigger::Start;
      frame.stopped = event == Trigger::End;
      frame.onset = event == Trigger::Onset;
      frame.speaking = !frame.stopped;
      stage.reset();
      const auto output = render(stage, frame, 10);
      require(!silent(output) == (trigger == event), "wrong event triggered the burst");
      require(silent(output, 882), "trigger repeated after the event");
    }
  }
}

void testEvents()
{
  Spark spark(20);
  Shutdown shutdown(120);
  SpeechFrame onset{}, stop{};
  onset.speaking = onset.onset = true;
  stop.stopped = true;
  require(silent(render(spark, stop, 8)), "spark triggered on a stop");
  require(silent(render(shutdown, onset, 8)), "shutdown triggered on an onset");

  const auto snap = render(spark, onset, 16);
  require(snap[0] == 0 && snap[450] != 0 && silent(snap, 882),
          "spark envelope missed the 20 ms cutoff");
  render(spark, onset, 1);
  spark.reset();
  require(silent(render(spark, {}, 2)), "reset left a pending spark");
  require(render(spark, onset, 16) == snap, "spark reset changed the noise");

  const auto spin = render(shutdown, stop, 64);
  require(frequency(spin, 0, 1300) > 850 && frequency(spin, 3900, 1300) < 180,
          "shutdown did not glide down");
  require(spin[5100] != 0 && silent(spin, 5292), "shutdown missed its 120 ms cutoff");
  render(shutdown, stop, 1);
  shutdown.reset();
  require(silent(render(shutdown, {}, 2)), "reset left a pending shutdown");
}

} // namespace

int main()
{
  try {
    testFilters();
    testServo();
    testHarmonic();
    testTriggers<Spark>();
    testTriggers<Shutdown>();
    testEvents();
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
