#include "VoiceStream.h"
#include "VoicePresets.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using Samples = std::vector<int16_t>;

constexpr double twoPi = 6.283185307179586;
constexpr int window = 65536; // 512 audio blocks, 256 hops
constexpr int warmup = 8192;
constexpr int fftSize = 1024;
constexpr double low = 5 * AUDIO_SAMPLE_RATE_EXACT / fftSize;
constexpr double high = 90 * AUDIO_SAMPLE_RATE_EXACT / fftSize;

void check(const char *label, double value, double minimum, double maximum)
{
  if (!(value >= minimum && value <= maximum)) {
    throw std::runtime_error(std::string(label) + " measured " +
                             std::to_string(value) + ", expected " +
                             std::to_string(minimum) + " to " +
                             std::to_string(maximum));
  }
}

Samples render(AudioStream &stream, Samples input)
{
  for (std::size_t i = 0; i < input.size(); i += AUDIO_BLOCK_SAMPLES) {
    audio_block_t block{};
    std::copy_n(input.data() + i, AUDIO_BLOCK_SAMPLES, block.data);
    const auto count = AudioStream::transmissionCount();
    AudioStream::queueTestInput(&block);
    stream.update();
    if (AudioStream::transmissionCount() != count + 1 ||
        AudioStream::releaseCount() != count + 1 ||
        AudioStream::lastTransmitted() != &block ||
        AudioStream::ownershipErrorCount() || AudioStream::hasOutstandingBlocks()) {
      throw std::runtime_error("lost or duplicated an audio block");
    }
    std::copy_n(block.data, AUDIO_BLOCK_SAMPLES, input.data() + i);
  }
  return input;
}

double rms(const Samples &samples, int start, int count)
{
  double energy = 0;
  for (int i = start; i < start + count; ++i) {
    energy += samples[i] * samples[i];
  }
  return std::sqrt(energy / count);
}

// Measure a note over half a second after the attack. A longer window
// suppresses the drifting Choir notes as they move away from concert pitch.
double amplitude(const Samples &samples, double hz)
{
  constexpr int count = 22050;
  double real = 0, imaginary = 0;
  for (int i = warmup; i < warmup + count; ++i) {
    const double angle = twoPi * i * hz / AUDIO_SAMPLE_RATE_EXACT;
    real += samples[i] * std::cos(angle);
    imaginary += samples[i] * std::sin(angle);
  }
  return 2 * std::hypot(real, imaginary) / count;
}

// Average the power across a whole band to allow for noise and moving carriers.
double bandRms(const Samples &samples, int begin, int end)
{
  arm_rfft_fast_instance_f32 fft;
  arm_rfft_fast_init_f32(&fft, fftSize);
  double energy = 0;
  for (int i = warmup; i < window; i += fftSize) {
    float block[fftSize], spectrum[fftSize];
    std::copy_n(samples.data() + i, fftSize, block);
    arm_rfft_fast_f32(&fft, block, spectrum, 0);
    for (int k = 2 * begin; k < 2 * end; ++k) {
      energy += spectrum[k] * spectrum[k];
    }
  }
  return std::sqrt(2 * energy / fftSize / (window - warmup));
}

double sine(double hz, int i)
{
  return std::sin(twoPi * hz * i / AUDIO_SAMPLE_RATE_EXACT);
}

// Both components complete whole cycles, so repeated windows have no seam.
Samples twoTones()
{
  Samples input(window);
  for (int i = 0; i < window; ++i) {
    input[i] = std::lround(12000 * sine(low, i) + 4000 * sine(high, i));
  }
  return input;
}

double noise(uint32_t &state)
{
  state = state * 1664525U + 1013904223U;
  return (state >> 16) / 32768.0 - 1;
}

void checkTimbre(const std::string &id, Samples &output)
{
  if (id == "foundry") {
    check("lower ring sideband", amplitude(output, low - 52), 1450, 1750);
    check("upper ring sideband", amplitude(output, low + 52), 1100, 1400);
    check("upper speech detail", amplitude(output, high), 7600, 8700);
  } else if (id == "choir") {
    for (double note : {146.83, 220.0, 293.66, 349.23}) {
      check("D minor chord component", amplitude(output, note), 1000, 5000);
    }
  } else if (id == "wraith") {
    // The upper input tone has a third the amplitude of the lower one.
    // The whisper emphasizes that band but spreads its energy across bins.
    check("whisper bass", bandRms(output, 2, 10), 2700, 3200);
    check("whisper treble", bandRms(output, 76, 95), 3300, 3800);
    check("aligned consonant feed", amplitude(output, high), 220, 500);
  } else if (id == "swarm") {
    // The band containing bin 90 moves up two bands to [118, 146).
    check("shifted treble", bandRms(output, 118, 146), 1300, 1600);
    for (auto &sample : output) {
      sample = std::abs(sample);
    }
    check("37 Hz flutter", amplitude(output, 37), 1750, 2300);
  }
}

void checkHaunting(AudioStream &stream, const Samples &input)
{
  // A quiet room leaves the pause audible. A second burst 930 ms after
  // speech ends falls in the post-reply lockout and must not arm a reply.
  Samples room(window * 2);
  uint32_t state = 512;
  for (int i = 0; i < window; ++i) {
    room[i] = std::lround(450 * noise(state));
  }
  std::copy_n(input.begin(), 2048, room.begin() + 41000);
  const auto out = render(stream, room);
  check("pause before reply", rms(out, 0, 4096), 180, 260);
  check("reply over room noise", rms(out, 12288, 16384), 4700, 6200);
  check("room after reply", rms(out, 49152, 16384), 180, 260);
  check("unwanted second reply", rms(out, window, window), 0, 0);
}

void checkOracle(AudioStream &stream)
{
  const auto tail = render(stream, Samples(window));
  check("held vowel", rms(tail, 12288, 8192), 3800, 4800);
  check("chord decay", rms(tail, 57344, 8192), 1200, 1800);

  // Follow a musical triad with a series of brief broadband claps.
  // The chord can excite the hold. The claps must let it decay.
  Samples music(window), claps(window);
  uint32_t state = 512;
  for (int i = 0; i < window; ++i) {
    const double chord = sine(261.63, i) + sine(329.63, i) + sine(392, i);
    music[i] = std::lround(4000 * chord);
    claps[i] = std::lround(25000 * noise(state) * std::exp(-(i % 5000) / 150.0));
  }
  render(stream, music);
  render(stream, claps);
  const auto decay = render(stream, Samples(window));
  check("held music after applause", rms(decay, 8192, 8192), 500, 750);
  check("chord after another second", rms(decay, 57344, 8192), 140, 220);
}

void testVoice(const std::string &id, AudioStream &stream,
               double targetRms, int repetitions)
{
  const auto input = twoTones();
  // Levels are in signed PCM16 units from the original six presets.
  // Compare each window separately so an intermittent dropout cannot hide
  // in a long average. Allow for carrier motion and compiler rounding.
  for (int i = 0; i < repetitions; ++i) {
    auto out = render(stream, input);
    for (int start = warmup; start < window; start += AUDIO_BLOCK_SAMPLES) {
      if (rms(out, start, AUDIO_BLOCK_SAMPLES) == 0) {
        throw std::runtime_error("dropped a block during continuous input");
      }
    }
    check("sustained RMS", rms(out, warmup, window - warmup),
          0.95 * targetRms, 1.05 * targetRms);
    if (i == 0) {
      checkTimbre(id, out);
    }
  }

  if (id == "haunting") {
    checkHaunting(stream, input);
  } else if (id == "oracle") {
    checkOracle(stream);
  } else {
    const auto tail = render(stream, Samples(window));
    check("residual after one second", rms(tail, 44100, window - 44100), 0, 0);
  }
}

} // namespace

int main(int argc, char **argv)
{
  if (argc > 2 || (argc == 2 && std::string(argv[1]) != "--soak")) {
    std::cerr << "usage: stock_audio_tests [--soak]\n";
    return 2;
  }
  constexpr int tenMinutes = 600 * static_cast<int>(AUDIO_SAMPLE_RATE_EXACT);
  const int repetitions = argc == 2 ? (tenMinutes + window - 1) / window : 4;
  struct Reference {
    const char *id;
    double rms;
  };
  constexpr Reference references[] = {
    {"foundry", 6200}, {"choir", 5750}, {"swarm", 4900},
    {"wraith", 4670}, {"haunting", 5970}, {"oracle", 5900}
  };
  for (const auto &ref : references) {
    try {
      const bool found = renderVoice(ref.id, [&](auto engine) {
        AudioStream::resetTestState();
        voicechanger::VoiceStream<decltype(engine)> stream(engine);
        testVoice(ref.id, stream, ref.rms, repetitions);
      });
      if (!found) {
        throw std::runtime_error("missing preset");
      }
      std::cout << "PASS " << ref.id << '\n';
    } catch (const std::exception &e) {
      std::cerr << "FAIL " << ref.id << ": " << e.what() << '\n';
      return 1;
    }
  }
}
