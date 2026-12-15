#pragma once

#include "VoiceEffects.h"

#include <math.h>
#include <stdint.h>

namespace voicechanger {

/**
 * Round the voice to fewer volume levels for a crunchy digital sound.
 * BitCrusher{8} keeps 8 bits per sample, giving 256 levels. Fewer bits
 * make the steps bigger and can turn very quiet sounds into silence.
 */
class BitCrusher : public effects::Stage<false> {
public:
  explicit BitCrusher(unsigned bits)
    : step_(1u << (bits < 2 ? 14 : bits > 16 ? 0 : 16 - bits)) {}

  void reset() {}

  void process(float *samples, const SpeechFrame &)
  {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      const float rounded = step_ * roundf(samples[i] / step_);
      samples[i] = effects::bounded(rounded, -32768.0f, 32768.0f - step_);
    }
  }

private:
  float step_;
};

/**
 * Repeat one sample at a time to imitate an old digital radio.
 * SampleRateReducer{6} takes one sample from every six and holds it
 * for all six. Higher factors make the voice rougher at the same speed.
 */
class SampleRateReducer : public effects::Stage<false> {
public:
  explicit SampleRateReducer(unsigned factor)
    : factor_(factor < 1 ? 1 : factor > 64 ? 64 : factor) {}

  void reset()
  {
    left_ = 0;
    held_ = 0;
  }

  void process(float *samples, const SpeechFrame &)
  {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      if (left_ == 0) {
        held_ = samples[i];
        left_ = factor_;
      }
      samples[i] = held_;
      --left_;
    }
  }

private:
  unsigned factor_, left_ = 0;
  float held_ = 0;
};

namespace effects {

/**
 * Split the signal into low and high sounds around a cutoff in hertz.
 * Select which side to keep with Pass. A Q near 0.7 gives a smooth
 * roll-off. Higher Q makes the filter ring near the cutoff.
 */
class FilterSection {
public:
  enum class Pass { Low, High };

  FilterSection(float hz, float q)
    : g_(tanf((3.14159265f / AUDIO_SAMPLE_RATE_EXACT) * bounded(hz, 40, 16000))),
      damping_(g_ + 1.0f / bounded(q, 0.5f, 8)),
      scale_(1.0f / (1.0f + g_ * damping_)) {}

  void reset() { band_ = low_ = 0; }

  float next(float input, Pass pass)
  {
    // A state-variable filter with two trapezoidal integrators.
    const float high = (input - damping_ * band_ - low_) * scale_;
    const float band = band_ + g_ * high;
    const float low = low_ + g_ * band;
    band_ = 2.0f * band - band_;
    low_ = 2.0f * low - low_;
    if (fabsf(band_) + fabsf(low_) < 1.0e-12f) {
      reset();
    }
    return pass == Pass::Low ? low : high;
  }

private:
  float g_, damping_, scale_, band_ = 0, low_ = 0;
};

} // namespace effects

/**
 * Keep a range of frequencies and soften sounds on either side.
 * BandPass{300, 3400} cuts bass below 300 Hz and hiss above 3400 Hz
 * for a telephone sound. Bring the two frequencies closer to narrow it.
 */
class BandPass : public effects::Stage<false> {
public:
  BandPass(float lowHz, float highHz)
    : cutBass_(lowHz, 0.70710678f), cutTreble_(highHz, 0.70710678f) {}

  void reset()
  {
    cutBass_.reset();
    cutTreble_.reset();
  }

  void process(float *samples, const SpeechFrame &)
  {
    using Pass = effects::FilterSection::Pass;
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      const float high = cutBass_.next(samples[i], Pass::High);
      samples[i] = cutTreble_.next(high, Pass::Low);
    }
  }

private:
  effects::FilterSection cutBass_, cutTreble_;
};

/**
 * Keep the bass and accent a particular frequency while softening higher
 * sounds. ResonantFilter{800, 4} boosts a steady 800 Hz note fourfold.
 * Raise the second setting (Q) for a stronger, narrower ringing sound.
 */
class ResonantFilter : public effects::Stage<false> {
public:
  ResonantFilter(float frequencyHz, float q) : filter_(frequencyHz, q) {}

  void reset() { filter_.reset(); }

  void process(float *samples, const SpeechFrame &)
  {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      samples[i] = filter_.next(samples[i], effects::FilterSection::Pass::Low);
    }
  }

private:
  effects::FilterSection filter_;
};

/**
 * Turn up the voice and round off the loud peaks for a distorted growl.
 * SoftClip{4} multiplies the input by four before rounding. Higher drive
 * brings more of the voice into distortion, including quieter sounds.
 */
class SoftClip : public effects::Stage<false> {
public:
  explicit SoftClip(float drive) : drive_(effects::bounded(drive, 1, 32)) {}

  void reset() {}

  void process(float *samples, const SpeechFrame &)
  {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      const float x = drive_ * samples[i];
      samples[i] = x / (1.0f + fabsf(x) / 32768.0f);
    }
  }

private:
  float drive_;
};

/**
 * Pulse the volume without changing the note. Tremolo{5, 0.6f} dips
 * five times per second, reducing the amplitude by 60 percent at the
 * deepest point. Depth 1 reaches silence and depth 0 keeps the input.
 */
class Tremolo : public effects::Stage<false> {
public:
  Tremolo(float rateHz, float depth)
    : rate_(effects::bounded(rateHz, 0.1f, 20)),
      depth_(effects::bounded(depth, 0, 1)) {}

  void reset() { pulse_ = {}; }

  void process(float *samples, const SpeechFrame &)
  {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      samples[i] *= 1.0f - 0.5f * depth_ * (1.0f + pulse_.next(rate_));
    }
  }

private:
  float rate_, depth_;
  effects::Oscillator pulse_;
};

namespace effects {

inline float blockPeak(const float *samples)
{
  float peak = 0;
  for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
    peak = fmaxf(peak, fabsf(samples[i]));
  }
  return peak;
}

inline float thresholdAmplitude(float dbfs)
{
  return 32768.0f * powf(10.0f, bounded(dbfs, -96, 0) / 20.0f);
}

} // namespace effects

/**
 * Turn down loud parts of the voice so the quieter parts stand out.
 * Compressor{-18, 4} starts 18 decibels below full scale. For every
 * 4 dB above that level, you hear a 1 dB rise once the gain settles.
 * Use a ratio of 1 to leave the volume alone.
 */
class Compressor : public effects::Stage<false> {
public:
  Compressor(float thresholdDbfs, float ratio)
    : threshold_(effects::thresholdAmplitude(thresholdDbfs)),
      reduction_(1.0f - 1.0f / effects::bounded(ratio, 1, 20)) {}

  void reset() { gain_ = 1; }

  void process(float *samples, const SpeechFrame &)
  {
    const float peak = effects::blockPeak(samples);
    const float target = peak > threshold_ ? powf(threshold_ / peak, reduction_) : 1;
    // Reach a lower gain in one block (~3 ms). Recover over about 100 ms.
    const float end = target < gain_ ? target : gain_ + 0.03f * (target - gain_);
    const float step = (end - gain_) / AUDIO_BLOCK_SAMPLES;
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      samples[i] *= gain_ + step * (i + 1);
    }
    gain_ = end;
  }

private:
  float threshold_, reduction_, gain_ = 1;
};

/**
 * Add radio static that follows the loudness of this layer.
 * NoiseInjection{0.1f} adds random noise up to a tenth of the peak
 * amplitude of each block. Silent blocks stay silent.
 */
class NoiseInjection : public effects::Stage<false> {
public:
  explicit NoiseInjection(float amount) : amount_(effects::bounded(amount, 0, 1)) {}

  void reset() { seed_ = initial; }

  void process(float *samples, const SpeechFrame &)
  {
    const float amplitude = amount_ * effects::blockPeak(samples);
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      seed_ ^= seed_ << 13;
      seed_ ^= seed_ >> 17;
      seed_ ^= seed_ << 5;
      const float noise = static_cast<float>(seed_ >> 8) / 8388608.0f - 1.0f;
      samples[i] += amplitude * noise;
    }
  }

private:
  static constexpr uint32_t initial = 0xa4d2fb87U;
  float amount_;
  uint32_t seed_ = initial;
};

/**
 * Open a radio channel when a sound is loud enough, then mute it again.
 * Squelch{-42, 100} opens at 42 decibels below full scale and waits for
 * 100 ms of quieter sound before closing. A longer hold keeps the gate
 * open between syllables. Short fades at both ends prevent clicks.
 */
class Squelch : public effects::Stage<false> {
public:
  Squelch(float thresholdDbfs, float holdMs)
    : threshold_(effects::thresholdAmplitude(thresholdDbfs)),
      hold_(static_cast<unsigned>(effects::bounded(holdMs, 0, 1000)
                                  * (AUDIO_SAMPLE_RATE_EXACT / 1000.0f) + 0.5f)) {}

  void reset()
  {
    left_ = 0;
    gain_ = 0;
  }

  void process(float *samples, const SpeechFrame &)
  {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      if (fabsf(samples[i]) >= threshold_) {
        left_ = hold_ + 1;
      }
      if (left_ > 0) {
        --left_;
        gain_ = fminf(1.0f, gain_ + 500.0f / AUDIO_SAMPLE_RATE_EXACT);
      } else {
        gain_ = fmaxf(0.0f, gain_ - 200.0f / AUDIO_SAMPLE_RATE_EXACT);
      }
      samples[i] *= gain_;
    }
  }

private:
  float threshold_;
  unsigned hold_, left_ = 0;
  float gain_ = 0;
};

} // namespace voicechanger
