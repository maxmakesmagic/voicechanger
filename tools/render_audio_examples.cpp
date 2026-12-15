#include "WavFile.h"

#include "PitchShiftFFT.h"
#include "StereoChorus.h"
#include "Vocoder.h"
#include "VoiceStream.h"
#include "VoicePipeline.h"
#include "VoicePresets.h"
#include "DemoPresets.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace {

constexpr std::uint32_t kRequiredSampleRate = 44100;

static_assert(AUDIO_BLOCK_SAMPLES == 128,
              "the example renderer requires Teensy's 128-sample blocks");
static_assert(AUDIO_SAMPLE_RATE_EXACT ==
                static_cast<float>(kRequiredSampleRate),
              "the example renderer's WAV rate must match the DSP rate");
static_assert((voicechanger::PitchShiftProcessor::FFT_SIZE - AUDIO_BLOCK_SAMPLES) %
                AUDIO_BLOCK_SAMPLES == 0,
              "pitch-shifter latency must contain whole audio blocks");

class UsageError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

class AudioStreamStateGuard {
public:
  AudioStreamStateGuard()
  {
    AudioStream::resetTestState();
  }

  ~AudioStreamStateGuard()
  {
    AudioStream::resetTestState();
  }

  AudioStreamStateGuard(const AudioStreamStateGuard &) = delete;
  AudioStreamStateGuard &operator=(const AudioStreamStateGuard &) = delete;
};

void printUsage(const char *program)
{
  std::cerr
    << "Usage:\n"
    << "  " << program << " voices\n"
    << "  " << program << " voice ID INPUT OUTPUT\n"
    << "  " << program << " demos\n"
    << "  " << program << " demo ID INPUT OUTPUT\n"
    << "  " << program << " pitch --ratio R INPUT OUTPUT\n"
    << "  " << program
    << " chorus --delay-ms D --depth-ms D --rate-hz R --wet W INPUT OUTPUT\n"
    << "  " << program
    << " vocoder --carrier-hz F --attack-ms A --release-ms R "
       "--noise-mix N --gate-dbfs G INPUT OUTPUT\n";
}

float parseNumber(const std::string &text, const std::string &option)
{
  errno = 0;
  char *end = nullptr;
  const float value = std::strtof(text.c_str(), &end);
  if (end == text.c_str() || *end != '\0' || errno == ERANGE ||
      !std::isfinite(value)) {
    throw UsageError(option + " requires a finite number, got '" + text + "'");
  }
  return value;
}

std::size_t roundUpToBlock(std::size_t sampleCount)
{
  constexpr std::size_t blockSize = AUDIO_BLOCK_SAMPLES;
  if (sampleCount >
      std::numeric_limits<std::size_t>::max() - (blockSize - 1U)) {
    throw std::runtime_error("input contains too many samples");
  }
  return ((sampleCount + blockSize - 1U) / blockSize) * blockSize;
}

void requireMono44100(const voicechanger::wav::AudioData &input)
{
  if (input.channels != 1U) {
    throw std::runtime_error("input WAV must be mono PCM16; it has " +
                             std::to_string(input.channels) + " channels");
  }
  if (input.sampleRate != kRequiredSampleRate) {
    throw std::runtime_error("input WAV must use a 44100 Hz sample rate; it uses " +
                             std::to_string(input.sampleRate) + " Hz");
  }
}

// The four original examples stop at the end of the input recording.
// Other voices can sustain notes or reply after a pause.
template <class Engine>
voicechanger::wav::AudioData render(Engine &engine, const voicechanger::wav::AudioData &input)
{
  constexpr unsigned channels = voicechanger::isStereo<Engine> ? 2 : 1;
  constexpr bool pitch = std::is_same_v<Engine, voicechanger::PitchShiftProcessor>;
  constexpr bool keepTail = !pitch && !std::is_same_v<Engine, voicechanger::ClassicVocoder>
                                   && !std::is_same_v<Engine, voicechanger::StereoChorus>;
  constexpr std::size_t trim = pitch ? Engine::latencySamples : 0;
  static_assert(trim % AUDIO_BLOCK_SAMPLES == 0);
  constexpr std::size_t quiet = kRequiredSampleRate / 10;
  constexpr std::size_t tail = keepTail ? 2 * kRequiredSampleRate : 0;
  constexpr std::size_t maxTail = 60 * kRequiredSampleRate;
  if (input.samples.size() > std::numeric_limits<std::size_t>::max() / channels
                              - maxTail - trim - AUDIO_BLOCK_SAMPLES) {
    throw std::runtime_error("input is too long to render");
  }

  AudioStreamStateGuard streamState;
  voicechanger::VoiceStream<Engine> effect(engine);
  std::size_t count = input.samples.size() + tail;
  voicechanger::wav::AudioData result{kRequiredSampleRate, channels, {}};
  result.samples.reserve(roundUpToBlock(count) * channels);
  for (std::size_t offset = 0; offset < count + trim; offset += AUDIO_BLOCK_SAMPLES) {
    audio_block_t block{};
    if (offset < input.samples.size()) {
      const auto available = input.samples.size() - offset;
      std::copy_n(input.samples.data() + offset,
                  std::min<std::size_t>(available, AUDIO_BLOCK_SAMPLES), block.data);
    }
    AudioStream::queueTestInput(&block);
    effect.update();
    const auto blocks = offset / AUDIO_BLOCK_SAMPLES + 1;
    const auto *left = AudioStream::transmittedSnapshot(0);
    const auto *right = AudioStream::transmittedSnapshot(1);
    if (!left || AudioStream::channelTransmissionCount(0) != blocks ||
        (channels == 2 && (!right || AudioStream::channelTransmissionCount(1) != blocks)) ||
        AudioStream::transmissionCount() != channels * blocks ||
        AudioStream::releaseCount() != channels * blocks ||
        AudioStream::ownershipErrorCount() || AudioStream::hasOutstandingBlocks()) {
      throw std::runtime_error("voice violated AudioStream block ownership");
    }
    if (offset < trim) {
      continue;
    }
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      result.samples.push_back(left->data[i]);
      if constexpr (channels == 2) {
        result.samples.push_back(right->data[i]);
      }
    }
    if (keepTail && !voicechanger::sustains<Engine> && result.samples.size() >= count * channels &&
        std::any_of(result.samples.end() - quiet * channels, result.samples.end(),
                    [](int16_t sample) { return sample != 0; })) {
      if (count - input.samples.size() >= maxTail) {
        throw std::runtime_error("voice did not fall silent after one minute");
      }
      count += quiet;
    }
  }
  result.samples.resize(count * channels);
  if constexpr (voicechanger::sustains<Engine>) {
    // A frozen sound never decays. Fade the end of the two-second preview.
    constexpr unsigned fade = 2 * AUDIO_BLOCK_SAMPLES;
    for (unsigned i = 0; i < fade; ++i) {
      for (unsigned ch = 0; ch < channels; ++ch) {
        auto &sample = result.samples[(count - 1 - i) * channels + ch];
        sample = static_cast<int16_t>(sample * static_cast<int>(i) / static_cast<int>(fade - 1));
      }
    }
  }
  return result;
}

void renderVoiceCommand(int argc, char **argv)
{
  const std::string kind = argv[1];
  if (argc != 5) {
    throw UsageError(kind + " expects ID followed by INPUT and OUTPUT");
  }

  const auto input = voicechanger::wav::readPcm16(argv[3]);
  requireMono44100(input);
  if (input.samples.empty()) {
    throw UsageError(kind + " needs a nonempty recording");
  }
  const auto preview = [&](auto engine) {
    const auto output = render(engine, input);
    voicechanger::wav::writePcm16(argv[4], output);
    std::cout << "Rendered " << argv[2] << " to " << argv[4] << '\n';
  };
  if (!(kind == "demo" ? renderDemo(argv[2], preview) : renderVoice(argv[2], preview))) {
    throw UsageError("unknown " + kind + " '" + argv[2] + "'");
  }
}

void renderPitchCommand(int argc, char **argv)
{
  if (argc != 6 || std::string(argv[2]) != "--ratio") {
    throw UsageError("pitch expects --ratio R followed by INPUT and OUTPUT");
  }
  const float ratio = parseNumber(argv[3], "--ratio");
  const voicechanger::wav::AudioData input =
    voicechanger::wav::readPcm16(argv[4]);
  requireMono44100(input);
  if (!(ratio > 0.0f)) {
    throw UsageError("--ratio must be greater than zero");
  }
  voicechanger::PitchShiftProcessor engine(ratio);
  const auto output = render(engine, input);
  voicechanger::wav::writePcm16(argv[5], output);
  std::cout << "Rendered " << output.frameCount()
            << " mono pitch-shifted frames to " << argv[5] << '\n';
}

void renderChorusCommand(int argc, char **argv)
{
  if (argc != 12 || std::string(argv[2]) != "--delay-ms" ||
      std::string(argv[4]) != "--depth-ms" ||
      std::string(argv[6]) != "--rate-hz" ||
      std::string(argv[8]) != "--wet") {
    throw UsageError(
      "chorus expects --delay-ms D --depth-ms D --rate-hz R --wet W "
      "followed by INPUT and OUTPUT");
  }

  const float delayMs = parseNumber(argv[3], "--delay-ms");
  const float depthMs = parseNumber(argv[5], "--depth-ms");
  const float rateHz = parseNumber(argv[7], "--rate-hz");
  const float wetMix = parseNumber(argv[9], "--wet");
  const voicechanger::wav::AudioData input =
    voicechanger::wav::readPcm16(argv[10]);
  requireMono44100(input);
  voicechanger::StereoChorus engine;
  if (!engine.configure(delayMs, depthMs, rateHz, wetMix)) {
    throw UsageError(
      "invalid chorus settings: delay must be positive, depth non-negative, "
      "rate between 0 and 5 Hz, wet between 0 and 1, and the complete delay "
      "sweep must fit the effect's delay line");
  }
  const auto output = render(engine, input);
  voicechanger::wav::writePcm16(argv[11], output);
  std::cout << "Rendered " << output.frameCount()
            << " stereo chorus frames to " << argv[11] << '\n';
}

void renderVocoderCommand(int argc, char **argv)
{
  if (argc != 14 || std::string(argv[2]) != "--carrier-hz" ||
      std::string(argv[4]) != "--attack-ms" ||
      std::string(argv[6]) != "--release-ms" ||
      std::string(argv[8]) != "--noise-mix" ||
      std::string(argv[10]) != "--gate-dbfs") {
    throw UsageError(
      "vocoder expects --carrier-hz F --attack-ms A --release-ms R "
      "--noise-mix N --gate-dbfs G followed by INPUT and OUTPUT");
  }

  const float carrierHz = parseNumber(argv[3], "--carrier-hz");
  const float attackMs = parseNumber(argv[5], "--attack-ms");
  const float releaseMs = parseNumber(argv[7], "--release-ms");
  const float noiseMix = parseNumber(argv[9], "--noise-mix");
  const float gateThresholdDbfs = parseNumber(argv[11], "--gate-dbfs");
  const voicechanger::wav::AudioData input =
    voicechanger::wav::readPcm16(argv[12]);
  requireMono44100(input);
  voicechanger::ClassicVocoder engine;
  if (!engine.configure(carrierHz, attackMs, releaseMs, noiseMix, gateThresholdDbfs)) {
    throw UsageError(
      "invalid vocoder settings: carrier must be between 40 and 1000 Hz, "
      "attack between 0 and 1000 ms, release between 0 and 5000 ms, and "
      "noise mix between 0 and 1; gate threshold must be between -96 and "
      "0 dBFS");
  }
  const auto output = render(engine, input);
  voicechanger::wav::writePcm16(argv[13], output);
  std::cout << "Rendered " << output.frameCount()
            << " mono vocoder frames to " << argv[13] << '\n';
}

} // namespace

int main(int argc, char **argv)
{
  try {
    if (argc < 2) {
      throw UsageError("missing effect name");
    }

    const std::string effect = argv[1];
    if (effect == "voices" && argc == 2) {
      std::cout << stockPresets << '\n';
    } else if (effect == "demos" && argc == 2) {
      std::cout << demoPresets << '\n';
    } else if (effect == "voice" || effect == "demo") {
      renderVoiceCommand(argc, argv);
    } else if (effect == "pitch") {
      renderPitchCommand(argc, argv);
    } else if (effect == "chorus") {
      renderChorusCommand(argc, argv);
    } else if (effect == "vocoder") {
      renderVocoderCommand(argc, argv);
    } else {
      throw UsageError("unknown effect '" + effect + "'");
    }
    return 0;
  } catch (const UsageError &error) {
    std::cerr << "error: " << error.what() << '\n';
    printUsage(argv[0]);
  } catch (const std::exception &error) {
    std::cerr << "error: " << error.what() << '\n';
  }
  return 1;
}
