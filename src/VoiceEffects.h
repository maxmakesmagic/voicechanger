#pragma once

#include "SpeechAnalysis.h"

#include <AudioStream.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

namespace voicechanger {

/**
 * Choose when a short sound plays. Start fires once as speech begins.
 * End waits for about 150 ms of quiet. Onset fires at Start and again
 * on sudden increases in volume, such as a stressed syllable.
 */
enum class Trigger { Start, End, Onset };

namespace effects {

/**
 * Tell the pipeline which measurements an effect needs. Set Speech to
 * true for volume or speech events and Pitch to true for the speaker's
 * pitch. The pipeline shares that work across all layers.
 *
 * Derive from Stage and implement process() to update one block of
 * samples in place and reset() to clear any state between recordings.
 * Override latencySamples if the effect delays the whole block.
 */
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

/**
 * Generate a smooth tone one sample at a time. Call next(hz) for each
 * output sample, where hz is the number of cycles per second. Keep the
 * same oscillator across blocks so the tone continues without a click.
 * Multiply the result (about -1 to 1) by the desired peak sample value.
 */
struct Oscillator {
  float phase = 0;

  float next(float hz)
  {
    // Approximate a sine wave with a parabola to save work per sample.
    const float x = 1.0f - 2.0f * phase;
    const float y = 4.0f * x * (1.0f - fabsf(x));
    phase += hz / AUDIO_SAMPLE_RATE_EXACT;
    if (phase >= 1.0f) {
      phase -= 1.0f;
    }
    return y + 0.225f * (y * fabsf(y) - y);
  }
};

/**
 * Play a short sound for a fixed number of milliseconds. For each block,
 * call startIfTriggered() and then render(), even when no new event
 * fired. The current sound plays to the end and ignores new triggers.
 *
 * The generator receives a volume multiplier and the fraction of time
 * left. Multiply each sample by the first value to fade both ends and
 * avoid clicks. The second can drive a falling pitch. render() fills
 * unused samples with silence.
 */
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

/**
 * Leave the samples unchanged. Use Layer{0.5f, Dry{}} to mix the original
 * speech at half amplitude alongside a layer that generates a new sound.
 */
struct Dry : effects::Stage<false> {
  void process(float *, const SpeechFrame &) {}
  void reset() {}
};

/**
 * Give the voice a metallic sound by multiplying it by a repeating wave.
 * The setting controls how fast the wave repeats, in cycles per second
 * (Hz). RingMod{3} makes the volume pulse. RingMod{100} makes speech
 * sound robotic. Silence stays silent.
 */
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

/**
 * Mix a very short echo back into the voice. The repeats are so close
 * together that they sound like ringing. The delay is in samples
 * (1 to 256). Shorter delays make the ringing higher in pitch.
 *
 * Resonance{100, 0.5f} repeats the sound about every 2.3 ms at 44.1 kHz,
 * halving its amplitude each time. Feedback closer to 1 or -1 sustains
 * the ringing longer. Negative feedback flips the sign of each repeat,
 * changing which notes ring. Zero leaves the voice unchanged.
 */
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

/**
 * Synthesize a motor-like whine from speech volume. This stage replaces
 * the samples in its layer. Use a separate Dry layer to keep the words.
 *
 * Servo{100, 900} raises the main tone from near 100 Hz toward 900 Hz
 * as the speaker gets louder. A quieter tone at 1.6 times the main
 * frequency adds a buzz. Both tones fade out during pauses. Equal limits
 * give a fixed pitch that still follows speech volume.
 */
class Servo : public effects::Stage<true> {
public:
  Servo(float minHz, float maxHz)
    : low_(effects::bounded(minHz, 40, 4000)),
      span_(effects::bounded(maxHz, low_, 4000) - low_) {}

  void reset()
  {
    mainTone_ = upperTone_ = {};
    level_ = 0;
  }

  void process(float *samples, const SpeechFrame &speech)
  {
    const float drive = speech.speaking ? fmaxf(0.0f, speech.level - 0.005f) : 0;
    if (drive == 0 && level_ == 0) {
      memset(samples, 0, AUDIO_BLOCK_SAMPLES * sizeof(float));
      return;
    }
    const float target = drive / (drive + 0.065f);
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      // Smooth the rise over about 23 ms and the fall over about 57 ms.
      level_ += (target - level_) * (target > level_ ? 0.001f : 0.0004f);
      if (level_ < 0.00001f && target == 0) {
        level_ = 0;
      }
      const float hz = low_ + span_ * level_;
      samples[i] = level_ * (5100.0f * mainTone_.next(hz)
                            + 2200.0f * upperTone_.next(hz * 1.6f));
    }
  }

private:
  float low_, span_, level_ = 0;
  effects::Oscillator mainTone_, upperTone_;
};

/**
 * Replace this layer with the sound of a motor winding down. By default
 * Shutdown{120} plays a 120 ms falling tone after each phrase. Increase
 * the duration for a slower drop or pass a different Trigger as the
 * second argument. The layer is silent between tones.
 */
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

/**
 * Replace this layer with a short electrical crackle. Spark{20} plays a
 * 20 ms snap at the start of speech and on stressed syllables. A longer
 * duration stretches the snap into a hiss. Use Trigger::Start as the second
 * argument to play it only once per phrase.
 */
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

/**
 * Replace this layer with a smooth tone that follows the speaker's pitch
 * and volume. The ratio multiplies the detected frequency. For a voice
 * at 160 Hz, Harmonic{1.5f} plays 240 Hz. A ratio of 2 raises the tone
 * one octave and 0.5 lowers it one octave.
 *
 * The tone fades when the pitch is unclear, as on an "s" sound. Mix
 * in a separate Dry layer to keep the words audible.
 */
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
