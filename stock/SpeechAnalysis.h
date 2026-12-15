#pragma once

#include <AudioStream.h>

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <type_traits>

namespace voicechanger {

struct SpeechFrame {
  float level;           // Block RMS relative to full scale.
  float brightness;      // Relative energy of sample-to-sample changes, 0 to 1.
  float pitchHz;         // Zero when disabled or no reliable period was found.
  bool speaking;         // Level gate, including the quiet hangover.
  bool started;          // One block on each rising edge of the gate.
  bool stopped;          // One block on each falling edge.
  bool onset;            // Speech start or a new stress within the phrase.
  unsigned quietSamples; // Time below the closing threshold, in samples.
};

namespace speech {

struct NoPitch {};

class Pitch {
  // Average groups of eight samples to search for a period at 5512.5 Hz.
  // Compare the last 96 samples with earlier windows up to 80 samples back.
  static constexpr int stride = 8;
  static constexpr int step = AUDIO_BLOCK_SAMPLES / stride;
  static constexpr int window = 96;
  static constexpr int maxLag = 80;
  static constexpr int length = window + maxLag;
  static_assert(length % step == 0 && AUDIO_BLOCK_SAMPLES == 128 &&
                AUDIO_SAMPLE_RATE_EXACT == 44100.0f,
                "Pitch tracking requires 128 samples at 44.1 kHz");

public:
  float update(const int16_t *input, bool active)
  {
    if (!active) {
      blocks_ = 0;
      pitch_ = 0.0f;
      return pitch_;
    }
    memmove(history_, history_ + step, (length - step) * sizeof(float));
    for (int i = 0; i < step; ++i) {
      int sum = 0;
      for (int j = 0; j < stride; ++j) {
        sum += input[i * stride + j];
      }
      history_[length - step + i] = static_cast<float>(sum) / stride;
    }

    // Wait for a full history after silence. Refresh every four blocks.
    if (++blocks_ == length / step) {
      blocks_ -= 4;
      pitch_ = estimate();
    }
    return pitch_;
  }

private:
  float estimate() const
  {
    float mean = 0.0f;
    for (float x : history_) {
      mean += x;
    }
    mean /= length;

    // Normalize by both windows' energy so a fading signal loses confidence.
    float scores[maxLag + 1];
    float best = 0.0f;
    for (int lag = 1; lag <= maxLag; ++lag) {
      float product = 0.0f;
      float energy = 0.0f;
      for (int i = maxLag; i < length; ++i) {
        const float a = history_[i] - mean;
        const float b = history_[i - lag] - mean;
        product += a * b;
        energy += a * a + b * b;
      }
      scores[lag] = energy > 0.0f ? 2.0f * product / energy : 0.0f;
      if (lag > 1 && scores[lag] > best) {
        best = scores[lag];
      }
    }

    // Prefer the first strong peak over multiples of the same period.
    for (int lag = 2; lag < maxLag; ++lag) {
      const float left = scores[lag - 1];
      const float mid = scores[lag];
      const float right = scores[lag + 1];
      if (mid >= 0.8f && mid >= 0.9f * best && mid > left && mid >= right) {
        const float offset = 0.5f * (right - left) / (2.0f * mid - left - right);
        // Lags 14 through 79 cover roughly 70 to 400 Hz. Reject faster
        // repetition here to avoid reporting a lower octave.
        return lag >= 14 ? (AUDIO_SAMPLE_RATE_EXACT / stride) / (lag + offset)
                         : 0.0f;
      }
    }
    return 0.0f;
  }

  float history_[length]{};
  int blocks_ = 0;
  float pitch_ = 0.0f;
};

} // namespace speech

template <bool TrackPitch>
class SpeechAnalysis {
public:
  void reset() { *this = {}; }

  SpeechFrame analyze(const int16_t *input)
  {
    float power = 0.0f;
    float change = 0.0f;
    float previous = input[0];
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      const float value = input[i];
      const float delta = value - previous;
      power += value * value;
      change += delta * delta;
      previous = value;
    }
    const float level = sqrtf(power / AUDIO_BLOCK_SAMPLES) / 32768.0f;
    const float brightness = power > 0.0f ? 0.5f * sqrtf(change / power) : 0.0f;

    // Require two consecutive loud blocks to open and ~150 ms below the
    // lower threshold to close. Saturate the silence timer on long pauses.
    const bool strong = level >= 0.012f;
    const bool quiet = level < 0.007f;
    if (!quiet) {
      quietSamples_ = 0;
    } else if (quietSamples_ <= UINT_MAX - AUDIO_BLOCK_SAMPLES) {
      quietSamples_ += AUDIO_BLOCK_SAMPLES;
    } else {
      quietSamples_ = UINT_MAX;
    }
    const bool started = !speaking_ && strong && previousStrong_;
    constexpr unsigned hangover =
      static_cast<unsigned>(0.15f * AUDIO_SAMPLE_RATE_EXACT);
    const bool stopped = speaking_ && quietSamples_ >= hangover;
    speaking_ = started || (speaking_ && !stopped);
    previousStrong_ = strong;

    // Follow the local level over ~20 ms, then suppress repeat triggers
    // from the same syllable for about 80 ms.
    if (lockout_) {
      --lockout_;
    }
    const bool onset = started || (speaking_ && !lockout_ && strong &&
                                    level > 1.8f * average_ + 0.01f);
    if (onset) {
      lockout_ = 28;
    }
    average_ = speaking_ ? average_ + 0.14f * (level - average_) : 0.0f;

    float hz = 0.0f;
    if constexpr (TrackPitch) {
      // A hiss or high tone could alias into the pitch range after decimation.
      const bool candidate = (strong || speaking_) && !quiet && brightness < 0.30f;
      hz = pitch_.update(input, candidate);
    }
    return {level, brightness, hz, speaking_, started, stopped, onset, quietSamples_};
  }

private:
  std::conditional_t<TrackPitch, speech::Pitch, speech::NoPitch> pitch_;
  float average_ = 0.0f;
  unsigned quietSamples_ = 0;
  unsigned lockout_ = 0;
  bool speaking_ = false;
  bool previousStrong_ = false;
};

} // namespace voicechanger
