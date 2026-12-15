#include "StockVoice.h"
#include "VoicePresets.h"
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

template <class Engine>
void benchmark(const std::string &id, Engine &engine, const Samples &input)
{
  const std::size_t blocks = input.size() / kBlock;
  std::vector<std::array<double, kTrials>> timings(blocks);
  Samples reference(input.size());
  voicechanger::StockVoice<Engine> effect(engine);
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
      auto *expected = reference.data() + i * kBlock;
      if (pass == 0) {
        std::copy_n(block.data, kBlock, expected);
      } else {
        if (!std::equal(std::begin(block.data), std::end(block.data), expected)) {
          throw std::runtime_error(id + " produced inconsistent output");
        }
        timings[i][pass - 1] =
          std::chrono::duration<double, std::micro>(elapsed).count();
      }
    }
    if (AudioStream::transmissionCount() != blocks ||
        AudioStream::releaseCount() != blocks ||
        AudioStream::ownershipErrorCount() || AudioStream::hasOutstandingBlocks()) {
      throw std::runtime_error(id + " did not process every block correctly");
    }
  }

  // Take the median at each position so scheduler delays in one trial
  // do not hide repeatable work at particular points in the recording.
  double totals[2]{};
  std::vector<double> medians(blocks);
  for (std::size_t i = 0; i < blocks; ++i) {
    auto &times = timings[i];
    std::sort(times.begin(), times.end());
    medians[i] = times[kTrials / 2];
    totals[i % 2] += medians[i];
  }
  std::sort(medians.begin(), medians.end());
  const double p99 = medians[blocks - 1 - blocks / 100];
  if (p99 <= 0) {
    throw std::runtime_error("insufficient benchmark clock resolution");
  }
  std::cout << "| " << id << " | " << (totals[0] + totals[1]) / blocks
            << " | " << totals[0] / (blocks / 2)
            << " | " << totals[1] / (blocks / 2)
            << " | " << p99 << " |\n";
}

} // namespace

int main(int argc, char **argv)
{
  if (argc < 2) {
    std::cerr << "usage: stock_voice_benchmark INPUT.wav [VOICE ...]\n";
    return 1;
  }
  try {
    const auto input = loadInput(argv[1]);
    std::vector<std::string> ids(argv + 2, argv + argc);
    if (ids.empty()) {
      ids.assign(std::begin(stockVoiceIds), std::end(stockVoiceIds));
    }
    std::cout << "### Host timings for stock voices\n\n"
              << input.size() / kBlock << " blocks of " << kBlock
              << " samples including two seconds of added silence. "
              << "Each block uses its median time across " << kTrials
              << " trials. All times are in microseconds.\n\n"
              << "| Voice | Mean | Odd block mean | Even block mean | p99 |\n"
              << "|---|---:|---:|---:|---:|\n"
              << std::fixed << std::setprecision(3);
    for (const auto &id : ids) {
      if (!renderVoice(id, [&](auto engine) { benchmark(id, engine, input); })) {
        throw std::invalid_argument("unknown voice: " + id);
      }
    }
  } catch (const std::exception &error) {
    std::cerr << "benchmark error: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
