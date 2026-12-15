#pragma once

#include "SpeechAnalysis.h"

#include <AudioStream.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

namespace voicechanger {

enum class Trigger { Start, End, Onset };

namespace effects {

template <bool Speech, bool Pitch = false>
struct Stage {
  static constexpr bool needsSpeech = Speech;
  static constexpr bool needsPitch = Pitch;
  static constexpr unsigned latencySamples = 0;
};

constexpr float bounded(float value, float low, float high)
{
  return value >= low ? (value <= high ? value : high) : low;
}

// A parabolic sine approximation keeps the oscillator cheap on every sample.
struct Oscillator {
  float phase = 0;

  float next(float hz)
  {
    const float x = 1.0f - 2.0f * phase;
    const float y = 4.0f * x * (1.0f - fabsf(x));
    phase += hz / AUDIO_SAMPLE_RATE_EXACT;
    if (phase >= 1.0f) {
      phase -= 1.0f;
    }
    return y + 0.225f * (y * fabsf(y) - y);
  }
};

// A single event starts and ends at zero, even when the end falls mid-block.
class Burst {
public:
  Burst(float ms, Trigger trigger)
    : trigger_(trigger),
      length_(static_cast<unsigned>(ms * (AUDIO_SAMPLE_RATE_EXACT / 1000.0f) + 0.5f)),
      step_(1.0f / length_) {}

  void reset() { left_ = 0; }

  bool startIfTriggered(const SpeechFrame &speech)
  {
    // Finish the envelope before accepting another trigger to avoid clicks.
    if (left_ != 0) {
      return false;
    }
    if ((trigger_ == Trigger::Start && speech.started) ||
        (trigger_ == Trigger::End && speech.stopped) ||
        (trigger_ == Trigger::Onset && speech.onset)) {
      left_ = length_;
      return true;
    }
    return false;
  }

  template <typename Generate>
  void render(float *samples, Generate generate)
  {
    int i = 0;
    for (; i < AUDIO_BLOCK_SAMPLES && left_ > 0; ++i) {
      // A two-millisecond attack prevents a step at the trigger.
      constexpr float attackStep = 500.0f / AUDIO_SAMPLE_RATE_EXACT;
      const float attack = fminf(1.0f, (length_ - left_) * attackStep);
      const float release = --left_ * step_;
      samples[i] = generate(attack * release, release);
    }
    for (; i < AUDIO_BLOCK_SAMPLES; ++i) {
      samples[i] = 0;
    }
  }

private:
  Trigger trigger_;
  unsigned length_, left_ = 0;
  float step_;
};

} // namespace effects

struct Dry : effects::Stage<false> {
  void process(float *, const SpeechFrame &) {}
  void reset() {}
};

class RingMod : public effects::Stage<false> {
public:
  explicit RingMod(float frequencyHz)
    : frequency_(effects::bounded(frequencyHz, 1, 5000)) {}

  void reset() { carrier_ = {}; }

  void process(float *samples, const SpeechFrame &)
  {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      samples[i] *= carrier_.next(frequency_);
    }
  }

private:
  float frequency_;
  effects::Oscillator carrier_;
};

class Resonance : public effects::Stage<false> {
public:
  Resonance(unsigned delaySamples, float feedback)
    : delay_(delaySamples > capacity ? capacity : delaySamples == 0 ? 1 : delaySamples),
      feedback_(effects::bounded(feedback, -0.95f, 0.95f)) {}

  void reset()
  {
    memset(buffer_, 0, sizeof(buffer_));
    head_ = 0;
  }

  void process(float *samples, const SpeechFrame &)
  {
    // Normalize peak gain even when the input reinforces every delayed tap.
    const float direct = 1.0f - fabsf(feedback_);
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      const float y = direct * samples[i] + feedback_ * buffer_[head_];
      samples[i] = buffer_[head_] = fabsf(y) < 1.0e-18f ? 0 : y;
      if (++head_ == delay_) {
        head_ = 0;
      }
    }
  }

private:
  static constexpr unsigned capacity = 256;
  unsigned delay_, head_ = 0;
  float feedback_, buffer_[capacity]{};
};

// Motor speed tracks speech intensity. The gears coast briefly between words.
class Servo : public effects::Stage<true> {
public:
  Servo(float minHz, float maxHz)
    : low_(effects::bounded(minHz, 40, 4000)),
      span_(effects::bounded(maxHz, low_, 4000) - low_) {}

  void reset()
  {
    rotor_ = gear_ = {};
    speed_ = 0;
  }

  void process(float *samples, const SpeechFrame &speech)
  {
    const float drive = speech.speaking ? fmaxf(0.0f, speech.level - 0.005f) : 0;
    if (drive == 0 && speed_ == 0) {
      memset(samples, 0, AUDIO_BLOCK_SAMPLES * sizeof(float));
      return;
    }
    const float target = drive / (drive + 0.065f);
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      // About 23 ms acceleration and 57 ms deceleration.
      speed_ += (target - speed_) * (target > speed_ ? 0.001f : 0.0004f);
      if (speed_ < 0.00001f && target == 0) {
        speed_ = 0;
      }
      const float hz = low_ + span_ * speed_;
      samples[i] = speed_ * (5100.0f * rotor_.next(hz)
                           + 2200.0f * gear_.next(hz * 1.6f));
    }
  }

private:
  float low_, span_, speed_ = 0;
  effects::Oscillator rotor_, gear_;
};

// A short falling tone, by default at the end of a phrase.
class Shutdown : public effects::Stage<true> {
public:
  explicit Shutdown(float durationMs, Trigger trigger = Trigger::End)
    : burst_(effects::bounded(durationMs, 10, 1000), trigger) {}

  void reset()
  {
    burst_.reset();
    tone_ = {};
  }

  void process(float *samples, const SpeechFrame &speech)
  {
    if (burst_.startIfTriggered(speech)) {
      tone_ = {};
    }
    burst_.render(samples, [this](float gain, float speed) {
      return 6200.0f * gain * tone_.next(90.0f + 1140.0f * speed * speed);
    });
  }

private:
  effects::Burst burst_;
  effects::Oscillator tone_;
};

// A bright electrical snap, by default at a stressed syllable.
class Spark : public effects::Stage<true> {
public:
  explicit Spark(float durationMs, Trigger trigger = Trigger::Onset)
    : burst_(effects::bounded(durationMs, 5, 250), trigger) {}

  void reset()
  {
    burst_.reset();
    seed_ = initial;
    previous_ = 0;
  }

  void process(float *samples, const SpeechFrame &speech)
  {
    burst_.startIfTriggered(speech);
    burst_.render(samples, [this](float gain, float) {
      seed_ ^= seed_ << 13;
      seed_ ^= seed_ >> 17;
      seed_ ^= seed_ << 5;
      const float noise = static_cast<float>(seed_ >> 8) / 8388608.0f - 1.0f;
      const float crackle = noise - previous_;
      previous_ = noise;
      return 5400.0f * gain * gain * crackle;
    });
  }

private:
  static constexpr uint32_t initial = 0x96264b3dU;
  effects::Burst burst_;
  uint32_t seed_ = initial;
  float previous_ = 0;
};

class Harmonic : public effects::Stage<true, true> {
public:
  explicit Harmonic(float ratio)
    : ratio_(effects::bounded(ratio, 0.25f, 4.0f)) {}

  void reset()
  {
    tone_ = {};
    hz_ = amplitude_ = 0;
  }

  void process(float *samples, const SpeechFrame &speech)
  {
    // Keep the last pitch through the release to avoid a DC step.
    const bool voiced = speech.speaking && speech.pitchHz > 0 && speech.pitchHz < 1000;
    const float pitch = voiced ? ratio_ * speech.pitchHz : hz_;
    const float level = voiced ? fminf(8400.0f, 46000.0f * speech.level) : 0;
    if (amplitude_ == 0) {
      if (level == 0) {
        memset(samples, 0, AUDIO_BLOCK_SAMPLES * sizeof(float));
        return;
      }
      hz_ = pitch;
    }
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      hz_ += 0.004f * (pitch - hz_);
      amplitude_ += 0.004f * (level - amplitude_);
      if (amplitude_ < 0.001f && level == 0) {
        amplitude_ = 0;
      }
      samples[i] = amplitude_ * tone_.next(hz_);
    }
  }

private:
  float ratio_, hz_ = 0, amplitude_ = 0;
  effects::Oscillator tone_;
};

} // namespace voicechanger
