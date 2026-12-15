#ifndef VOICECHANGER_VOICE_CONTROL_H_
#define VOICECHANGER_VOICE_CONTROL_H_

#include <AudioStream.h>

#include <atomic>
#include <stdint.h>
#include <string.h>

namespace voicechanger {

enum class OffMode { Bypass, Mute };

/** Switch one voice on and off at block boundaries, without retaining speech
 * from bypass or letting a pending reply play after reactivation. */
template <class Engine>
class VoiceControl
{
  enum class State { Active, Stopping, NeedsReset, Idle };
  static_assert(std::atomic<State>::is_always_lock_free,
                "Audio control needs lock-free state changes");

  // Two 128-sample blocks give a 5.8 ms transition at 44.1 kHz.
  static constexpr int fadeSamples = 2 * AUDIO_BLOCK_SAMPLES;

public:
  explicit VoiceControl(Engine &engine, OffMode offMode = OffMode::Bypass)
    : engine_(engine), offMode_(offMode)
  {
  }

  // Call only with the audio stream stopped. Startup plays the voice directly.
  void reset()
  {
    engine_.reset();
    lastOutput_ = 0;
    fadeOut_ = resume_ = 0;
    requested_ = true;
    state_.store(State::Active);
  }

  // Foreground only. A quick off/on still has to complete the reset.
  void setEnabled(bool enabled)
  {
    requested_ = enabled;
    if (!enabled && state_.load() == State::Active) {
      state_.store(State::Stopping);
    }
    service();
  }

  // Poll from the foreground loop. Only the audio callback can yield the
  // engine to us. Keep even a large spectral reset outside the callback.
  void service()
  {
    const auto state = state_.load();
    if (state == State::NeedsReset) {
      engine_.reset();
      state_.store(requested_ ? State::Active : State::Idle);
    } else if (state == State::Idle && requested_) {
      state_.store(State::Active);
    }
  }

  void processBlock(int16_t *samples)
  {
    const auto state = state_.load();
    if (state == State::Stopping) {
      // Fade from the last output. Never feed bypassed audio into the
      // engine, even during the ramp, or emit a newly triggered reply.
      for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
        samples[i] = blend(lastOutput_, off(samples[i]), ++fadeOut_);
      }
      if (fadeOut_ == fadeSamples) {
        lastOutput_ = samples[AUDIO_BLOCK_SAMPLES - 1];
        fadeOut_ = 0;
        resume_ = Engine::latencySamples + fadeSamples;
        state_.store(State::NeedsReset);
      }
      return;
    }

    if (state != State::Active) {
      if (offMode_ == OffMode::Mute) {
        memset(samples, 0, AUDIO_BLOCK_SAMPLES * sizeof(*samples));
      }
    } else if (resume_ != 0) {
      fadeIn(samples);
    } else {
      engine_.processBlock(samples);
    }
    lastOutput_ = samples[AUDIO_BLOCK_SAMPLES - 1];
  }

private:
  int16_t off(int16_t sample) const
  {
    return offMode_ == OffMode::Mute ? 0 : sample;
  }

  static int16_t blend(int16_t from, int16_t to, int position)
  {
    return static_cast<int16_t>(
      (from * (fadeSamples - position) + to * position) / fadeSamples);
  }

  void fadeIn(int16_t *samples)
  {
    int16_t wet[AUDIO_BLOCK_SAMPLES];
    memcpy(wet, samples, sizeof(wet));
    engine_.processBlock(wet);
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      if (resume_ > 0) {
        --resume_;
      }
      samples[i] = resume_ >= fadeSamples
                     ? off(samples[i])
                     : blend(wet[i], off(samples[i]), resume_);
    }
  }

  Engine &engine_;
  const OffMode offMode_;
  std::atomic<State> state_{State::Active};
  bool requested_ = true;
  int16_t lastOutput_ = 0;
  int fadeOut_ = 0;
  unsigned int resume_ = 0;
};

} // namespace voicechanger

#endif
