#pragma once

#include <arm_math.h>
#include <arm_common_tables.h>
#include <arm_const_structs.h>

#include <cstdint>
#include <cstring>

namespace voicechanger::preverb {

// Uniform, real, 1024-point overlap-add. The controller advances by one
// microphone block per call, including for signals sampled at a lower rate.
constexpr unsigned fftSize = 1024;
constexpr unsigned hop = fftSize / 2;

template <unsigned Parts, unsigned Channels>
struct FilterStorage {
  alignas(32) float history[Parts][fftSize];
  alignas(32) int16_t weights[Parts][Channels][fftSize];
};

template <unsigned Parts, unsigned Channels, unsigned Step, unsigned StartPhase = 0>
class PartitionedFilter {
  static constexpr unsigned phases = hop / Step;
  static_assert(hop % Step == 0 && phases > Channels && Parts > 0);
  static_assert(StartPhase < phases);

public:
  static constexpr unsigned delay = hop + Channels * Step;

  PartitionedFilter(FilterStorage<Parts, Channels> &storage,
                    const int16_t (&kernels)[Parts][Channels][fftSize],
                    const float (&scales)[Parts][Channels])
    : store_(storage), scales_(scales)
  {
    fft_.Sint = arm_cfft_sR_f32_len512;
    fft_.fftLenRFFT = fftSize;
    fft_.pTwiddleRFFT = const_cast<float *>(twiddleCoef_rfft_1024);
    // The large coefficient tables live in flash. Read them just once,
    // before audio starts. RAM2 has no startup initialization on Teensy.
    memcpy(store_.weights, kernels, sizeof(store_.weights));
    reset();
  }

  void reset()
  {
    phase_ = StartPhase;
    head_ = playing_ = 0;
    memset(input_, 0, sizeof(input_));
    memset(store_.history, 0, sizeof(store_.history));
    memset(sum_, 0, sizeof(sum_));
    memset(overlap_, 0, sizeof(overlap_));
    memset(output_, 0, sizeof(output_));
  }

  void process(const float *input, float (&out)[Channels][Step])
  {
    const unsigned pos = (phase_ + phases - Channels) % phases * Step;
    for (unsigned c = 0; c < Channels; ++c) {
      memcpy(out[c], output_[playing_][c] + pos, Step * sizeof(float));
    }
    memcpy(input_ + phase_ * Step, input, Step * sizeof(float));

    if (phase_ < Channels) {
      // Finish the previous hop one channel at a time. Its last output
      // block is still playing, so do not overwrite the active buffer.
      const unsigned c = phase_;
      arm_rfft_fast_f32(&fft_, sum_[c], scratch_, 1);
      for (unsigned i = 0; i < hop; ++i) {
        output_[1 - playing_][c][i] = scratch_[i] + overlap_[c][i];
        overlap_[c][i] = scratch_[hop + i];
      }
      if (phase_ + 1 == Channels) {
        playing_ = 1 - playing_;
      }
    } else {
      // All but the first partition read only earlier input spectra.
      // Spread that work across callbacks while the new hop arrives.
      if (phase_ == Channels) {
        memset(sum_, 0, sizeof(sum_));
      }
      const unsigned section = phase_ - Channels;
      const unsigned begin = 1 + section * Parts / (phases - Channels);
      // Include the new spectrum in the last section's work budget.
      const unsigned end = phase_ + 1 == phases ? Parts :
        1 + (section + 1) * Parts / (phases - Channels);
      for (unsigned i = begin; i < end; ++i) {
        accumulate(i);
      }
      if (phase_ + 1 == phases) {
        memset(input_ + hop, 0, hop * sizeof(float));
        arm_rfft_fast_f32(&fft_, input_, store_.history[head_], 0);
        accumulate(0);
        head_ = (head_ + 1) % Parts;
      }
    }
    phase_ = (phase_ + 1) % phases;
  }

private:
  void accumulate(unsigned part)
  {
    const float *x = store_.history[(head_ + Parts - part) % Parts];
    for (unsigned c = 0; c < Channels; ++c) {
      const int16_t *k = store_.weights[part][c];
      const float gain = scales_[part][c];
      float *y = sum_[c];
      // CMSIS packs DC and Nyquist as independent real numbers.
      y[0] += x[0] * (gain * k[0]);
      y[1] += x[1] * (gain * k[1]);
      for (unsigned j = 2; j < fftSize; j += 2) {
        const float re = gain * k[j];
        const float im = gain * k[j + 1];
        y[j] += x[j] * re - x[j + 1] * im;
        y[j + 1] += x[j] * im + x[j + 1] * re;
      }
    }
  }

  FilterStorage<Parts, Channels> &store_;
  const float (&scales_)[Parts][Channels];
  arm_rfft_fast_instance_f32 fft_{};
  unsigned phase_, head_, playing_;
  float input_[fftSize], scratch_[fftSize];
  float sum_[Channels][fftSize], overlap_[Channels][hop];
  float output_[2][Channels][hop];
};

} // namespace voicechanger::preverb
