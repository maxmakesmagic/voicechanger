#pragma once

#include "PitchShiftFFT.h"
#include "VoiceEffects.h"

#include <VoiceChangerAudioSample.h>
#include <arm_common_tables.h>
#include <arm_const_structs.h>
#include <math.h>
#include <string.h>

namespace voicechanger {

/**
 * Move the resonances that shape vowels while keeping the speaker's note.
 * Start a layer with {"effect": "formant_shift", "ratio": 0.8} to sound
 * larger. FormantShift{1.25f} raises the resonances for a smaller, brighter
 * voice. The ratio ranges from 0.5 to 2, with 1 unchanged.
 */
class FormantShift : public effects::Stage<false> {
  static constexpr int frameSize = 1024;
  static constexpr int nyquist = frameSize / 2;
  static constexpr int hop = frameSize / 4;
  static constexpr int pass = 40;
  static constexpr int cutoff = 56;
  static_assert(hop % AUDIO_BLOCK_SAMPLES == 0, "A hop needs whole audio blocks");

public:
  static constexpr unsigned latencySamples = frameSize - AUDIO_BLOCK_SAMPLES;

  explicit FormantShift(float ratio)
    : inverseRatio_(1.0f / effects::bounded(ratio, 0.5f, 2.0f))
  {
    // Select only the fixed 1024-point transform tables on the board.
    fft_.Sint = arm_cfft_sR_f32_len512;
    fft_.fftLenRFFT = frameSize;
    fft_.pTwiddleRFFT = const_cast<float32_t *>(twiddleCoef_rfft_1024);
    constexpr float pi = 3.14159265358979323846f;
    for (int i = 0; i < frameSize; ++i) {
      window_[i] = 0.5f - 0.5f * cosf(2 * pi * i / frameSize);
    }
    for (int i = 0; i < cutoff - pass; ++i) {
      taper_[i] = 0.5f + 0.5f * cosf(pi * i / (cutoff - pass));
    }
  }

  void reset()
  {
    memset(input_, 0, sizeof(input_));
    memset(overlap_, 0, sizeof(overlap_));
    offset_ = 0;
  }

  void process(float *samples, const SpeechFrame &)
  {
    memmove(input_, input_ + AUDIO_BLOCK_SAMPLES, latencySamples * sizeof(float));
    memcpy(input_ + latencySamples, samples, AUDIO_BLOCK_SAMPLES * sizeof(float));
    if (inverseRatio_ == 1) {
      memcpy(samples, input_, AUDIO_BLOCK_SAMPLES * sizeof(float));
      return;
    }

    // The first block is silent. Each new frame then supplies two blocks.
    offset_ += AUDIO_BLOCK_SAMPLES;
    if (offset_ == hop) {
      offset_ = 0;
      processFrame();
    }
    memcpy(samples, overlap_ + offset_, AUDIO_BLOCK_SAMPLES * sizeof(float));
  }

private:
  // CMSIS packs the two real endpoints before the complex bins.
  static int realIndex(int bin) { return bin == nyquist ? 1 : 2 * bin; }

  float magnitudeSquared(int bin) const
  {
    const float re = spectrum_[realIndex(bin)];
    const float im = bin == 0 || bin == nyquist ? 0 : spectrum_[2 * bin + 1];
    return re * re + im * im;
  }

  float envelopeAt(float bin) const
  {
    if (bin >= nyquist) {
      return envelope_[1];
    }
    const int left = static_cast<int>(bin);
    const float a = envelope_[realIndex(left)];
    const float b = envelope_[realIndex(left + 1)];
    return a + (bin - left) * (b - a);
  }

  float shiftEnvelope()
  {
    // The inverse transform of the log magnitudes gives the real cepstrum.
    // Keep a floor relative to the loudest bin so quiet gaps stay finite.
    float peak = 0;
    for (int bin = 0; bin <= nyquist; ++bin) {
      const float power = magnitudeSquared(bin);
      peak = fmaxf(peak, power);
      envelope_[realIndex(bin)] = power;
    }
    if (peak == 0) {
      return 1;
    }
    const float floorPower = fmaxf(1.0f, peak) * 1.0e-12f;
    for (int bin = 0; bin <= nyquist; ++bin) {
      float &power = envelope_[realIndex(bin)];
      power = 0.5f * logf(fmaxf(power, floorPower));
      if (bin > 0 && bin < nyquist) {
        envelope_[2 * bin + 1] = 0;
      }
    }
    arm_rfft_fast_f32(&fft_, envelope_, scratch_, 1);

    // Short delays describe broad resonances. Taper away longer delays
    // on both sides of zero to leave the pitch pulses out of this estimate.
    for (int i = pass; i < cutoff; ++i) {
      scratch_[i] *= taper_[i - pass];
      scratch_[frameSize - i] *= taper_[i - pass];
    }
    memset(scratch_ + cutoff, 0, (frameSize - 2 * cutoff + 1) * sizeof(float));
    arm_rfft_fast_f32(&fft_, scratch_, envelope_, 0);

    // Change only the gain of each original bin. Preserve phase and the
    // spacing of the harmonics. Limit each correction to a factor of eight.
    constexpr float maxLogGain = 2.07944154f; // ln(8)
    float before = 0, after = 0;
    for (int bin = 0; bin <= nyquist; ++bin) {
      const int index = realIndex(bin);
      const float difference = envelopeAt(bin * inverseRatio_) - envelope_[index];
      const float gain = expf(effects::bounded(difference, -maxLogGain, maxLogGain));
      const bool complex = bin > 0 && bin < nyquist;
      const float power = magnitudeSquared(bin) * (complex ? 2 : 1);
      before += power;
      after += power * gain * gain;
      spectrum_[index] *= gain;
      if (complex) {
        spectrum_[index + 1] *= gain;
      }
    }
    // Restore the frame energy so a shifted resonance cannot dominate the mix.
    return after > 0 ? effects::bounded(sqrtf(before / after), 0.25f, 4.0f) : 1;
  }

  void processFrame()
  {
    for (int i = 0; i < frameSize; ++i) {
      scratch_[i] = input_[i] * window_[i];
    }
    arm_rfft_fast_f32(&fft_, scratch_, spectrum_, 0);
    // Four overlapping squared Hann windows sum to 1.5.
    const float gain = shiftEnvelope() / 1.5f;
    arm_rfft_fast_f32(&fft_, spectrum_, scratch_, 1);
    memmove(overlap_, overlap_ + hop, (frameSize - hop) * sizeof(float));
    memset(overlap_ + frameSize - hop, 0, hop * sizeof(float));
    for (int i = 0; i < frameSize; ++i) {
      overlap_[i] += scratch_[i] * window_[i] * gain;
    }
  }

  float inverseRatio_;
  int offset_ = 0;
  arm_rfft_fast_instance_f32 fft_{};
  float window_[frameSize], taper_[cutoff - pass];
  float input_[frameSize]{}, overlap_[frameSize]{};
  float scratch_[frameSize]{}, spectrum_[frameSize]{}, envelope_[frameSize]{};
};

namespace effects {

// Both pitch effects receive the original PCM samples as floats.
inline void shiftBlock(PitchShiftProcessor &processor, const float *samples, int16_t *pcm)
{
  for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
    pcm[i] = saturatingFloatToInt16(samples[i]);
  }
  processor.processBlock(pcm);
}

} // namespace effects

/**
 * Start a layer with {"effect": "pitch_quantizer", "strength": 1} to
 * snap speech to the nearest semitone. PitchQuantizer{0.5f} corrects
 * half the distance in semitones for a gentler effect. Use 0 for no
 * correction. A sound with no detected note plays at its original pitch.
 */
class PitchQuantizer : public effects::Stage<true, true> {
public:
  static constexpr unsigned latencySamples = PitchShiftProcessor::latencySamples;

  explicit PitchQuantizer(float strength)
    : strength_(effects::bounded(strength, 0, 1)) {}

  void reset() { processor_.reset(); }

  void process(float *samples, const SpeechFrame &speech)
  {
    float ratio = 1;
    if (speech.speaking && speech.pitchHz > 0 && speech.pitchHz < 1000) {
      const float note = 12.0f * log2f(speech.pitchHz / 440.0f);
      ratio = exp2f(strength_ * (roundf(note) - note) / 12.0f);
    }
    processor_.setPitchRatio(ratio);
    int16_t shifted[AUDIO_BLOCK_SAMPLES];
    effects::shiftBlock(processor_, samples, shifted);
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      samples[i] = shifted[i];
    }
  }

private:
  float strength_;
  PitchShiftProcessor processor_{1};
};

/**
 * Start a layer with {"effect": "harmony", "semitones": 7, "mix": 0.4}
 * for the original voice and a quieter copy a perfect fifth higher.
 * Harmony{-12, 0.5f} gives equal gains one octave apart. Choose −12 to
 * 12 semitones and a mix from 0 (original only) to 1 (copy only).
 */
class Harmony : public effects::Stage<false> {
public:
  static constexpr unsigned latencySamples = PitchShiftProcessor::latencySamples;

  Harmony(float semitones, float mix)
    : processor_(exp2f(effects::bounded(semitones, -12, 12) / 12.0f)),
      mix_(effects::bounded(mix, 0, 1)) {}

  void reset()
  {
    processor_.reset();
    memset(delay_, 0, sizeof(delay_));
    head_ = 0;
  }

  void process(float *samples, const SpeechFrame &)
  {
    int16_t shifted[AUDIO_BLOCK_SAMPLES];
    if (mix_ > 0) {
      effects::shiftBlock(processor_, samples, shifted);
    }
    // The two voices must sing each syllable at the same time.
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      const float dry = delay_[head_];
      delay_[head_] = samples[i];
      samples[i] = mix_ > 0 ? dry + mix_ * (shifted[i] - dry) : dry;
      if (++head_ == latencySamples) {
        head_ = 0;
      }
    }
  }

private:
  PitchShiftProcessor processor_;
  float mix_, delay_[latencySamples]{};
  unsigned head_ = 0;
};

} // namespace voicechanger
