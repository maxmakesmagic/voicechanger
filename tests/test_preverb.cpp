#include "PartitionedFilter.h"
#include "Preverb.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

using voicechanger::Preverb;
constexpr int block = AUDIO_BLOCK_SAMPLES;

void require(bool condition, const char *message)
{
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void testPartitionedFilter()
{
  using namespace voicechanger::preverb;
  using Filter = PartitionedFilter<2, 2, block, 2>;
  // The first tap has opposite signs on the two channels. A tap 256 samples into
  // the second partition rotates by a quarter turn per frequency bin.
  // It crosses the 512-sample boundary and exercises overlap-add.
  int16_t kernels[2][2][fftSize]{};
  constexpr int16_t real[] = {1, 0, -1, 0};
  constexpr int16_t imag[] = {0, -1, 0, 1};
  for (unsigned c = 0; c < 2; ++c) {
    const int16_t sign = c == 0 ? 1 : -1;
    kernels[0][c][0] = kernels[0][c][1] = sign;
    kernels[1][c][0] = kernels[1][c][1] = 1;
    for (unsigned k = 1; k < fftSize / 2; ++k) {
      kernels[0][c][2 * k] = sign;
      kernels[1][c][2 * k] = real[k % 4];
      kernels[1][c][2 * k + 1] = imag[k % 4];
    }
  }
  constexpr float scales[2][2] = {{1, 0.25f}, {0.5f, 1}};
  FilterStorage<2, 2> storage;
  Filter filter(storage, kernels, scales);
  auto input = [](int n) -> float { return n < 0 ? 0 : n % 23 - 11; };
  for (int base = 0; base < 4096; base += block) {
    float in[block], out[2][block];
    for (int i = 0; i < block; ++i) {
      in[i] = input(base + i);
    }
    filter.process(in, out);
    for (int i = 0; i < block; ++i) {
      const int n = base + i - static_cast<int>(Filter::delay);
      const float tap = input(n - 512 - 256);
      require(std::abs(out[0][i] - (input(n) + 0.5f * tap)) < 0.001f &&
              std::abs(out[1][i] - (tap - 0.25f * input(n))) < 0.001f,
              "stereo filter differs from direct convolution");
    }
  }
}

void testPreverb()
{
  static Preverb engine{0.45f, 0.23f, 0.9f};
  static_assert(Preverb::stereo && Preverb::latencySamples == 3328);
  constexpr int arrival = Preverb::mainSamples;
  static_assert(arrival == Preverb::latencySamples + 26460); // 600 ms of preverb
  constexpr int missing = 111 * block;
  constexpr int count = 1024 * block;
  std::vector<int16_t> input(count);
  input[0] = input[missing] = 20000;
  auto render = [&](int end, int drop) {
    std::vector<int16_t> left = input, right(count);
    for (int i = 0; i < end; i += block) {
      engine.processBlock(left.data() + i, i == drop ? nullptr : right.data() + i);
    }
    return std::make_pair(std::move(left), std::move(right));
  };

  // Lose the right block on the second impulse, then interrupt the tail.
  // The fallback must preserve dry input and advance both channels.
  constexpr int end = 400 * block;
  auto [fallback, droppedRight] = render(end, missing);
  engine.reset();
  auto [left, right] = render(count, -1);
  for (int i = 0; i < end; ++i) {
    if (i >= missing && i < missing + block) {
      require(fallback[i] == input[i], "changed the dry fallback");
    } else {
      require(fallback[i] == left[i] && droppedRight[i] == right[i],
              "reset or a lost right block changed later output");
    }
  }
  for (const auto *channel : {&left, &right}) {
    auto peak = [&](int start, int end) {
      int value = 0;
      for (int i = start; i < end; ++i) {
        value = std::max(value, std::abs((*channel)[i]));
      }
      return value;
    };
    require(peak(0, Preverb::latencySamples) == 0, "unexpected startup sound");
    require(peak(6000, missing) > 50, "missing preverb");
    require((*channel)[arrival] > 7000 && (*channel)[arrival + missing] > 7000,
            "main voice arrived at the wrong time");
    require(peak(80000, 90000) > 5, "missing room tail");
    require(peak(120000, count) == 0, "room failed to decay to silence");
  }
  require(!std::equal(left.begin(), left.begin() + missing, right.begin()),
          "preverb collapsed to mono");
}

} // namespace

int main()
{
  try {
    testPartitionedFilter();
    testPreverb();
  } catch (const std::exception &error) {
    std::cerr << "FAIL preverb: " << error.what() << '\n';
    return 1;
  }
}
