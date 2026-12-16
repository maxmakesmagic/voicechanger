#include "MicrophoneGate.h"
#include "VoiceStream.h"
#include "VoicePresets.h"
#include "DemoPresets.h"
#include "WavFile.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using Samples = std::vector<std::int16_t>;
constexpr std::size_t kTrials = 5;
constexpr std::size_t kBlock = AUDIO_BLOCK_SAMPLES;
constexpr double kDeadlineUs = 1e6 * kBlock / AUDIO_SAMPLE_RATE_EXACT;

Samples loadInput(const std::string &path)
{
  auto input = voicechanger::wav::readPcm16(path);
  if (input.channels != 1 || input.sampleRate != AUDIO_SAMPLE_RATE_EXACT ||
      input.samples.empty()) {
    throw std::runtime_error("expected nonempty mono 44.1 kHz PCM16 input");
  }

  // Exercise replies and sustained notes. Keep both halves of the 256-sample
  // spectral hop equally represented in the results.
  const std::size_t length = input.samples.size() + 2 * input.sampleRate;
  constexpr std::size_t pair = 2 * kBlock;
  input.samples.resize((length + pair - 1) / pair * pair);
  return std::move(input.samples);
}

/**
 * Time the same recording several times. Keep all measurements so that
 * a single late block counts as a miss. The median for each position
 * also shows which parts of the recording cost more on repeated runs.
 */
class Timings {
public:
  explicit Timings(std::size_t blocks) : times_(blocks) {}

  void record(std::size_t block, std::size_t trial, Clock::duration elapsed)
  {
    const double us = std::chrono::duration<double, std::micro>(elapsed).count();
    times_[block][trial] = us;
    totals_[block % 2] += us;
    if (us > kDeadlineUs) {
      ++misses_;
    }
  }

  void report(const std::string &id)
  {
    const std::size_t count = times_.size() * kTrials;
    double worstMedian = 0;
    std::vector<double> all;
    all.reserve(count);
    for (auto &block : times_) {
      std::sort(block.begin(), block.end());
      worstMedian = std::max(worstMedian, block[kTrials / 2]);
      all.insert(all.end(), block.begin(), block.end());
    }
    std::sort(all.begin(), all.end());
    const double p99 = all[count - 1 - count / 100];
    if (p99 <= 0) {
      throw std::runtime_error("insufficient benchmark clock resolution");
    }
    std::cout << "| " << id << " | " << (totals_[0] + totals_[1]) / count
              << " | " << totals_[0] / (count / 2)
              << " | " << totals_[1] / (count / 2)
              << " | " << p99 << " | " << worstMedian << " | " << all.back()
              << " | " << misses_ << " |\n";
  }

private:
  std::vector<std::array<double, kTrials>> times_;
  double totals_[2]{};
  std::size_t misses_ = 0;
};

template <class Engine>
void benchmark(const std::string &id, Engine &engine, const Samples &input)
{
  const std::size_t blocks = input.size() / kBlock;
  Timings timings(blocks);
  constexpr std::size_t channels = voicechanger::isStereo<Engine> ? 2 : 1;
  Samples reference(input.size() * channels);
  voicechanger::VoiceStream<Engine> effect(engine);
  for (std::size_t pass = 0; pass <= kTrials; ++pass) {
    AudioStream::resetTestState();
    effect.control.reset();
    audio_block_t block;
    for (std::size_t i = 0; i < blocks; ++i) {
      std::copy_n(input.data() + i * kBlock, kBlock, block.data);
      AudioStream::queueTestInput(&block);
      const auto start = Clock::now();
      std::atomic_signal_fence(std::memory_order_seq_cst);
      effect.update();
      std::atomic_signal_fence(std::memory_order_seq_cst);
      const auto elapsed = Clock::now() - start;

      // Consume every output sample outside the timed region. The warm-up
      // supplies the expected output for all measured passes.
      for (std::size_t ch = 0; ch < channels; ++ch) {
        const auto *output = AudioStream::transmittedSnapshot(ch);
        if (!output || AudioStream::channelTransmissionCount(ch) != i + 1) {
          throw std::runtime_error(id + " dropped an output block");
        }
        auto *expected = reference.data() + (i * channels + ch) * kBlock;
        if (pass == 0) {
          std::copy_n(output->data, kBlock, expected);
        } else if (!std::equal(std::begin(output->data), std::end(output->data), expected)) {
          throw std::runtime_error(id + " produced inconsistent output");
        }
      }
      if (pass != 0) {
        timings.record(i, pass - 1, elapsed);
      }
    }
    if (AudioStream::transmissionCount() != channels * blocks ||
        AudioStream::releaseCount() != channels * blocks ||
        AudioStream::ownershipErrorCount() || AudioStream::hasOutstandingBlocks()) {
      throw std::runtime_error(id + " did not process every block correctly");
    }
  }

  timings.report(id);
}

} // namespace

int main(int argc, char **argv)
{
  if (argc < 2) {
    std::cerr << "usage: stock_voice_benchmark INPUT.wav [--demos] [ID ...]\n";
    return 1;
  }
  try {
    const auto input = loadInput(argv[1]);
    const bool demos = argc > 2 && std::string(argv[2]) == "--demos";
    std::vector<std::string> ids(argv + (demos ? 3 : 2), argv + argc);
    if (ids.empty() && demos) {
      ids.assign(std::begin(demoVoiceIds), std::end(demoVoiceIds));
    } else if (ids.empty()) {
      ids.assign(std::begin(stockVoiceIds), std::end(stockVoiceIds));
    }
    std::cout << std::fixed << std::setprecision(3)
              << "### Desktop timings for " << (demos ? "effect demos" : "generated voices") << "\n\n"
              << kTrials << " passes of " << input.size() / kBlock
              << " blocks per voice, including two seconds of added silence. "
              << "Each block of " << kBlock << " samples has " << kDeadlineUs
              << " microseconds to finish. Times are in microseconds. "
              << "Misses count all blocks over the deadline.\n\n"
              << "| Voice | Mean | Odd mean | Even mean | p99 | Worst median | Max | Misses |\n"
              << "|---|---:|---:|---:|---:|---:|---:|---:|\n";
    for (const auto &id : ids) {
      const auto runDemo = [&](auto engine) { benchmark(id, engine, input); };
      const auto runVoice = [&](auto engine) {
        voicechanger::MicrophoneVoice voice{engine};
        benchmark(id, voice, input);
      };
      if (!(demos ? renderDemo(id, runDemo) : renderVoice(id, runVoice))) {
        throw std::invalid_argument("unknown ID: " + id);
      }
    }
  } catch (const std::exception &error) {
    std::cerr << "benchmark error: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
