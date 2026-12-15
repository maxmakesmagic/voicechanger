#ifndef VOICECHANGER_VOICE_CONTROL_H_
#define VOICECHANGER_VOICE_CONTROL_H_

#include <AudioStream.h>

#include <array>
#include <atomic>
#include <stdint.h>
#include <string.h>
#include <type_traits>

namespace voicechanger {

enum class OffMode { Bypass, Mute };

// Engines that only implement processBlock(samples) are mono by default.
template <class Engine, class = void>
inline constexpr bool isStereo = false;

template <class Engine>
inline constexpr bool isStereo<Engine, std::void_t<decltype(Engine::stereo)>> =
  Engine::stereo;

/**
 * Fade between a voice and the original microphone (Bypass) or silence
 * (Mute). Switching off clears stored sounds, so a delayed reply cannot
 * play when the voice comes back on.
 *
 * Put the microphone input in the left block. For stereo engines, pass
 * a second block for the right output. Both channels share the same fade
 * timing. If the second block is unavailable, pass nullptr so the engine
 * can advance its history while leaving the microphone samples intact.
 *
 * Keep the engine alive while the control uses it. Call processBlock()
 * in the audio callback. Call setEnabled() on each pass through the main
 * loop, or call service() between changes so the reset can finish.
 */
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
    lastOutput_.fill(0);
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

  void processBlock(int16_t *left, int16_t *right = nullptr)
  {
    const auto state = state_.load();
    if (state == State::Stopping) {
      // Fade from the last output. Never feed bypassed audio into the
      // engine, even during the ramp, or emit a newly triggered reply.
      for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
        const auto dry = off(left[i]);
        ++fadeOut_;
        left[i] = blend(lastOutput_[0], dry, fadeOut_);
        if (isStereo<Engine> && right) {
          right[i] = blend(lastOutput_[1], dry, fadeOut_);
        }
      }
      if (fadeOut_ < fadeSamples) {
        return;
      }
      fadeOut_ = 0;
      resume_ = Engine::latencySamples + fadeSamples;
      state_.store(State::NeedsReset);
    } else if (state != State::Active) {
      if (offMode_ == OffMode::Mute) {
        memset(left, 0, AUDIO_BLOCK_SAMPLES * sizeof(*left));
      }
      if (isStereo<Engine> && right) {
        memcpy(right, left, AUDIO_BLOCK_SAMPLES * sizeof(*left));
      }
    } else if (resume_ != 0) {
      fadeIn(left, right);
    } else {
      render(left, right);
    }
    lastOutput_[0] = left[AUDIO_BLOCK_SAMPLES - 1];
    if constexpr (isStereo<Engine>) {
      lastOutput_[1] = (right ? right : left)[AUDIO_BLOCK_SAMPLES - 1];
    }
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

  void render(int16_t *left, int16_t *right)
  {
    if constexpr (isStereo<Engine>) {
      engine_.processBlock(left, right);
    } else {
      engine_.processBlock(left);
    }
  }

  void fadeIn(int16_t *left, int16_t *right)
  {
    if (isStereo<Engine> && !right) {
      // A lost block still counts towards the engine's priming delay.
      render(left, nullptr);
      resume_ = resume_ > AUDIO_BLOCK_SAMPLES ? resume_ - AUDIO_BLOCK_SAMPLES : 0;
      return;
    }

    int16_t wet[AUDIO_BLOCK_SAMPLES];
    memcpy(wet, left, sizeof(wet));
    render(wet, right);
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      if (resume_ > 0) {
        --resume_;
      }
      const auto dry = off(left[i]);
      left[i] = resume_ >= fadeSamples ? dry : blend(wet[i], dry, resume_);
      if constexpr (isStereo<Engine>) {
        right[i] = resume_ >= fadeSamples ? dry : blend(right[i], dry, resume_);
      }
    }
  }

  Engine &engine_;
  const OffMode offMode_;
  std::atomic<State> state_{State::Active};
  bool requested_ = true;
  std::array<int16_t, isStereo<Engine> ? 2 : 1> lastOutput_{};
  int fadeOut_ = 0;
  unsigned int resume_ = 0;
};

} // namespace voicechanger

#endif
