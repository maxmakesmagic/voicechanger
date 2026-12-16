#pragma once

#include "VoiceControl.h"

#include <math.h>

namespace voicechanger {

/**
 * Turn the microphone down by 18 dB between phrases. Measure the level
 * above 90 Hz so low rumble cannot hold the gate open as easily. Apply
 * the gain to the original samples so the voice keeps its bass.
 */
class MicrophoneGate {
public:
  void reset() { *this = {}; }

  void processBlock(int16_t *samples)
  {
    const float power = detectorPower(samples);
    if (power >= openPower || (hold_ && power >= closePower)) {
      hold_ = holdBlocks;
    }

    const float step = hold_ ? attack : -release;
    if (hold_) {
      --hold_;
    }
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      gain_ = fmaxf(quietGain, fminf(1.0f, gain_ + step));
      samples[i] = static_cast<int16_t>(roundf(samples[i] * gain_));
    }
  }

private:
  // Compare sums of squares to avoid a square root in the audio callback.
  // The thresholds are RMS levels relative to full scale at 30 dB mic gain.
  static constexpr float fullPower = AUDIO_BLOCK_SAMPLES * 32768.0f * 32768.0f;
  static constexpr float openPower = fullPower * 1.5848932e-5f;  // -48 dBFS
  static constexpr float closePower = fullPower * 6.3095734e-6f; // -52 dBFS
  static constexpr float quietGain = 0.12589254f;                // -18 dB
  static constexpr float attack = (1 - quietGain) / (0.003f * AUDIO_SAMPLE_RATE_EXACT);
  static constexpr float release = (1 - quietGain) / (0.080f * AUDIO_SAMPLE_RATE_EXACT);
  static constexpr unsigned holdBlocks = 1 + static_cast<unsigned>(
    0.120f * AUDIO_SAMPLE_RATE_EXACT / AUDIO_BLOCK_SAMPLES);

  float detectorPower(const int16_t *samples)
  {
    // Second-order Butterworth high-pass, transposed direct form II.
    // Coefficients for 90 Hz at 44.1 kHz, with b1 = -2*b0 and b2 = b0.
    static_assert(AUDIO_SAMPLE_RATE_EXACT == 44100.0f);
    float power = 0;
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      const float scaled = 0.9909738734f * samples[i];
      const float high = scaled + s1_;
      s1_ = (s2_ - 2 * scaled) + 1.9818662742f * high;
      s2_ = scaled - 0.9820292194f * high;
      power += high * high;
    }
    return power;
  }

  float s1_ = 0, s2_ = 0;
  float gain_ = quietGain;
  unsigned hold_ = 0;
};

/**
 * Gate only the active voice input. VoiceControl still has the original
 * microphone for bypass and fades. Echoes and replies can finish normally.
 */
template <class Engine>
class MicrophoneVoice {
public:
  static constexpr bool stereo = isStereo<Engine>;
  static constexpr unsigned latencySamples = Engine::latencySamples;

  explicit MicrophoneVoice(Engine &engine) : engine_(engine) {}

  void reset()
  {
    gate_.reset();
    engine_.reset();
  }

  void processBlock(int16_t *left, int16_t *right = nullptr)
  {
    if constexpr (stereo) {
      if (!right) {
        // Advance both histories without changing the dry fallback block.
        int16_t copy[AUDIO_BLOCK_SAMPLES];
        memcpy(copy, left, sizeof(copy));
        gate_.processBlock(copy);
        engine_.processBlock(copy, nullptr);
        return;
      }
    }
    gate_.processBlock(left);
    if constexpr (stereo) {
      engine_.processBlock(left, right);
    } else {
      engine_.processBlock(left);
    }
  }

private:
  Engine &engine_;
  MicrophoneGate gate_;
};

} // namespace voicechanger
