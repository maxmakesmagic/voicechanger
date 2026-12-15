#pragma once

#include "VoiceEffects.h"

#include <VoiceChangerAudioSample.h>

#include <array>
#include <initializer_list>

namespace voicechanger {
namespace effects {

/**
 * Keep the most recent samples in a circle. After push(), history[0]
 * is the current sample and history[1] is the one immediately before it.
 * Include space for the current sample when choosing the capacity.
 */
template <class Sample, unsigned Capacity>
class SampleHistory {
public:
  void reset()
  {
    samples_.fill(0);
    head_ = 0;
  }

  void push(Sample sample)
  {
    if (++head_ == Capacity) {
      head_ = 0;
    }
    samples_[head_] = sample;
  }

  float operator[](unsigned ago) const
  {
    return samples_[head_ >= ago ? head_ - ago : head_ + Capacity - ago];
  }

private:
  std::array<Sample, Capacity> samples_{};
  unsigned head_ = 0;
};

constexpr unsigned delaySamples(float ms)
{
  return static_cast<unsigned>(ms * (AUDIO_SAMPLE_RATE_EXACT / 1000.0f) + 0.5f);
}

} // namespace effects

/**
 * Mix in a copy of the voice that moves closer and further away in time.
 * The copies cancel at different frequencies as they move, making a
 * hollow sweeping sound. Flanger{0.4f, 3, 0.5f} sweeps 0.4 times per
 * second, from a delay of 0.2 ms to 3.2 ms and back. A wet mix of 0.5
 * gives equal amounts of both voices. At 1 only the moving copy remains.
 */
class Flanger : public effects::Stage<false> {
public:
  Flanger(float rateHz, float depthMs, float wet)
    : rate_(effects::bounded(rateHz, 0.05f, 5)),
      halfDepth_(effects::bounded(depthMs, 0.1f, 10) * (AUDIO_SAMPLE_RATE_EXACT / 2000)),
      wet_(effects::bounded(wet, 0, 1)) {}

  void reset()
  {
    history_.reset();
    sweep_ = {};
  }

  void process(float *samples, const SpeechFrame &)
  {
    constexpr float minimum = 0.0002f * AUDIO_SAMPLE_RATE_EXACT;
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      history_.push(samples[i]);
      const float delay = minimum + halfDepth_ * (1 + sweep_.next(rate_));
      // Blend neighboring samples so the moving delay never jumps a step.
      const unsigned whole = static_cast<unsigned>(delay);
      const float a = history_[whole], b = history_[whole + 1];
      const float copy = a + (delay - whole) * (b - a);
      samples[i] = (1 - wet_) * samples[i] + wet_ * copy;
    }
  }

private:
  float rate_, halfDepth_, wet_;
  effects::Oscillator sweep_;
  effects::SampleHistory<float, effects::delaySamples(10.2f) + 2> history_;
};

/**
 * Repeat each word twice, like two people speaking just behind you.
 * MultiTapDelay<240>{{80, 240}, {0.5f, 0.25f}, 1} adds copies 80 and 240 ms
 * late at half and quarter amplitude. The last value controls the
 * original voice. Use 0 to hear only the copies. For the shared buffer,
 * round the longer delay up to a whole millisecond (1 to 500).
 */
template <unsigned MaxTapMs>
class MultiTapDelay : public effects::Stage<false> {
  static_assert(MaxTapMs >= 1 && MaxTapMs <= 500, "delay must span 1 to 500 ms");

public:
  MultiTapDelay(std::array<float, 2> tapMs, std::array<float, 2> gains, float dry)
    : dry_(effects::bounded(dry, 0, 1))
  {
    for (unsigned i = 0; i < 2; ++i) {
      delays_[i] = effects::delaySamples(effects::bounded(tapMs[i], 1, MaxTapMs));
      gains_[i] = effects::bounded(gains[i], 0, 1);
    }
  }

  void reset() { history_.reset(); }

  void process(float *samples, const SpeechFrame &)
  {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      history_.push(saturatingFloatToInt16(samples[i]));
      samples[i] = dry_ * samples[i] + gains_[0] * history_[delays_[0]]
                                    + gains_[1] * history_[delays_[1]];
    }
  }

private:
  unsigned delays_[2];
  float gains_[2], dry_;
  effects::SampleHistory<int16_t, effects::delaySamples(MaxTapMs) + 1> history_;
};

/**
 * Reassemble speech from overlapping fragments, called grains. With
 * Granular{40, 100, 0.8f} each grain plays 40 ms of speech from up to
 * 100 ms ago. This skips or repeats parts of words. The last value sets
 * the proportion of grains in the mix. Lower it for clearer words.
 */
class Granular : public effects::Stage<false> {
public:
  Granular(float grainMs, float scatterMs, float wet)
    : half_(effects::delaySamples(0.5f * effects::bounded(grainMs, 5, 100))),
      scatter_(effects::delaySamples(effects::bounded(scatterMs, 1, 200))),
      step_(1.0f / half_), wet_(effects::bounded(wet, 0, 1)) {}

  void reset()
  {
    history_.reset();
    seed_ = initial;
    position_ = previous_ = current_ = 0;
  }

  void process(float *samples, const SpeechFrame &)
  {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      history_.push(saturatingFloatToInt16(samples[i]));
      if (position_ == 0) {
        // Each grain keeps a fixed delay as it plays at the original speed.
        previous_ = current_;
        seed_ = 1664525U * seed_ + 1013904223U;
        current_ = (seed_ >> 8) % (scatter_ + 1);
      }
      // Crossfade over half a grain with a flat slope at both ends.
      const float t = position_ * step_;
      const float fade = t * t * (3 - 2 * t);
      const float grains = (1 - fade) * history_[previous_] + fade * history_[current_];
      samples[i] = (1 - wet_) * samples[i] + wet_ * grains;
      if (++position_ == half_) {
        position_ = 0;
      }
    }
  }

private:
  static constexpr uint32_t initial = 0x9ec7a5b3U;
  uint32_t seed_ = initial;
  unsigned half_, scatter_, position_ = 0, previous_ = 0, current_ = 0;
  float step_, wet_;
  effects::SampleHistory<int16_t, effects::delaySamples(200) + 1> history_;
};

/**
 * Give speech the color of an object by supplying its response to a
 * click. Each number multiplies one sample, starting with the newest.
 * For example, Convolution{0.25f, 0.5f, 0.25f} averages three samples
 * to soften high notes. Use up to 128 numbers in the range -1 to 1.
 */
class Convolution : public effects::Stage<false> {
public:
  Convolution(std::initializer_list<float> impulse)
  {
    for (float weight : impulse) {
      if (length_ == capacity) {
        break;
      }
      weights_[length_++] = effects::bounded(weight, -1, 1);
    }
  }

  void reset() { history_.reset(); }

  void process(float *samples, const SpeechFrame &)
  {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      history_.push(samples[i]);
      float sum = 0;
      for (unsigned k = 0; k < length_; ++k) {
        sum += weights_[k] * history_[k];
      }
      samples[i] = sum;
    }
  }

private:
  static constexpr unsigned capacity = 128;
  unsigned length_ = 0;
  float weights_[capacity]{};
  effects::SampleHistory<float, capacity> history_;
};

/**
 * Add the same frequency to every tone. FrequencyShift{37} moves 200 Hz
 * to 237 Hz and 400 Hz to 437 Hz. This breaks the simple ratios between
 * tones in a vowel, making the voice sound eerie. Use a negative value
 * to move down, or zero to leave the sound alone.
 */
class FrequencyShift : public effects::Stage<false> {
public:
  explicit FrequencyShift(float shiftHz)
    : shift_(effects::bounded(shiftHz, -2000, 2000)) {}

  void reset()
  {
    state_.fill(0);
    sine_ = {};
  }

  void process(float *samples, const SpeechFrame &)
  {
    if (shift_ == 0) {
      return;
    }
    effects::Oscillator cosine{sine_.phase + 0.25f};
    if (cosine.phase >= 1) {
      cosine.phase -= 1;
    }
    const float rate = fabsf(shift_);
    const float sign = shift_ > 0 ? 1.0f : -1.0f;
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      // Two all-pass filter chains keep the amplitude but put the first
      // copy a quarter cycle behind the second across the speech band.
      float lag = samples[i], lead = samples[i];
      for (unsigned k = 0; k < coefficients.size(); k += 2) {
        lag = allPass(lag, k);
        lead = allPass(lead, k + 1);
      }
      // cos(a + b) = cos(a)cos(b) - sin(a)sin(b). The two products
      // cancel the unwanted mirror tone a ring modulator would leave.
      samples[i] = lead * cosine.next(rate) - sign * lag * sine_.next(rate);
    }
  }

private:
  // Interleave the filters' corner frequencies one octave apart in
  // tan(pi * Hz / sampleRate), centered on 0.16. Extend the outermost
  // corners to approximate the omitted octaves at each end. This gives
  // less than 0.3 degrees of phase error from 60 Hz to 20 kHz at 44.1 kHz.
  static constexpr auto coefficients = [] {
    std::array<float, 16> result{};
    float corner = 0.16f / (128 * 1.41421356f);
    for (unsigned k = 0; k < result.size(); ++k) {
      const float p = k == 0 ? corner / 1.5f : k == 15 ? corner * 1.5f : corner;
      result[k] = (p - 1) / (p + 1);
      corner *= 2;
    }
    return result;
  }();

  float allPass(float input, unsigned k)
  {
    const float output = state_[k] + coefficients[k] * input;
    const float next = input - coefficients[k] * output;
    state_[k] = fabsf(next) < 1.0e-12f ? 0 : next;
    return output;
  }

  float shift_;
  effects::Oscillator sine_;
  std::array<float, coefficients.size()> state_{};
};

} // namespace voicechanger
