#ifndef voicechanger_spectral_voices_h_
#define voicechanger_spectral_voices_h_

#include "VocoderProcessor.h"

namespace voicechanger {
namespace spectral {

inline constexpr int bands = 20;

inline float softLimit(float sample)
{
  return sample / (1.0f + fabsf(sample) * (1.0f / 32000.0f));
}

inline float triangle(float &phase, float hz)
{
  phase += hz / AUDIO_SAMPLE_RATE_EXACT;
  if (phase >= 1.0f) {
    phase -= 1.0f;
  }
  return 4.0f * fabsf(phase - 0.5f) - 1.0f;
}

// Smooth the discontinuity on either side of a sawtooth's wrap.
inline float saw(float &phase, float hz)
{
  const float step = hz / AUDIO_SAMPLE_RATE_EXACT;
  float value = 2.0f * phase - 1.0f;
  if (phase < step) {
    const float t = phase / step - 1.0f;
    value += t * t;
  } else if (phase > 1.0f - step) {
    const float t = (phase - 1.0f) / step + 1.0f;
    value -= t * t;
  }
  phase += step;
  if (phase >= 1.0f) {
    phase -= 1.0f;
  }
  return value;
}

// The oldest microphone sample aligns with the synthesized block. Retain
// the high-frequency portion to keep consonants intelligible.
struct Consonants {
  float low = 0.0f;

  float extract(float delayed)
  {
    low += 0.30f * (delayed - low);
    return delayed - low;
  }
};

// Fade the background chord or reply when the wearer speaks.
struct Ducking {
  float level = 0.0f;

  float follow(float live)
  {
    const float peak = fabsf(live) * (1.0f / 32768.0f);
    level += (peak > level ? 0.014f : 0.00033f) * (peak - level);
    return level;
  }
};

struct Chord {
  float phase[4]{};
  float driftPhase = 0.0f;

  // Combine the four notes before the carrier transform.
  float carrier(float noise)
  {
    const float drift = triangle(driftPhase, 0.62f);
    return 0.28f * saw(phase[0], 146.83f + drift * 0.8f)
         + 0.25f * saw(phase[1], 220.00f - drift * 1.3f)
         + 0.21f * saw(phase[2], 293.66f - drift * 1.0f)
         + 0.22f * saw(phase[3], 349.23f + drift * 1.9f)
         + 0.04f * noise;
  }

  // Pool energy in the narrow bass bands so all four notes can ring.
  static void smoothBass(float *levels)
  {
    float sum = 0.0f;
    for (int i = 0; i < 8; ++i) {
      sum += levels[i] * levels[i];
    }
    const float bed = sqrtf(sum / 8.0f);
    for (int i = 0; i < 8; ++i) {
      levels[i] = 0.23f * levels[i] + 0.77f * bed;
    }
  }
};

struct Choir : Chord {
  Consonants consonants;

  void reset() { *this = {}; }
  static void shape(float *levels, float) { smoothBass(levels); }

  float blend(float, float delayed, float wet)
  {
    return softLimit(0.96f * wet + 0.47f * consonants.extract(delayed)
                     + 0.11f * delayed);
  }
};

struct Wraith {
  Consonants consonants;
  float body = 0.0f;

  void reset() { *this = {}; }
  static float carrier(float noise) { return noise; }
  static void shape(float *, float) {}

  float blend(float, float delayed, float wet)
  {
    body += 0.090f * (wet - body);
    return softLimit(1.75f * (wet - body) + 0.16f * consonants.extract(delayed));
  }
};

struct Swarm {
  Consonants consonants;
  float phase[3]{};
  float flutterPhase = 0.0f;
  float driftPhase = 0.0f;
  float pulsePhase = 0.0f;

  void reset() { *this = {}; }

  float carrier(float noise)
  {
    const float flutter = triangle(flutterPhase, 11.4f);
    const float drift = triangle(driftPhase, 4.2f);
    return 0.34f * saw(phase[0], 196.0f + 42.0f * flutter)
         + 0.32f * saw(phase[1], 257.0f - 33.0f * flutter)
         + 0.27f * saw(phase[2], 347.0f + 51.0f * drift)
         + 0.07f * noise;
  }

  static void shape(float *levels, float)
  {
    // Work downwards so each source band survives its two-band shift.
    for (int i = bands - 1; i >= 0; --i) {
      levels[i] = 0.20f * levels[i] + (i >= 2 ? 0.70f * levels[i - 2] : 0.0f);
    }
  }

  float blend(float, float delayed, float wet)
  {
    const float pulse = triangle(pulsePhase, 37.0f);
    return softLimit(wet * (0.93f + 0.71f * pulse)
                     + 0.33f * consonants.extract(delayed) + 0.08f * delayed);
  }
};

struct Oracle : Chord {
  float hold[bands]{};
  Ducking speech;

  void reset() { *this = {}; }

  void shape(float *levels, float rms)
  {
    // Only a vowel-like spectrum can replace the held chord. A sibilant
    // contributes to the immediate sound while the previous chord decays.
    float vowel = 0.0f;
    float hiss = 0.0f;
    for (int i = 0; i < 12; ++i) {
      vowel += levels[i];
    }
    for (int i = 14; i < bands; ++i) {
      hiss += levels[i];
    }
    const bool voiced = rms > 0.024f && vowel > 2.0f * hiss;
    for (int i = 0; i < bands; ++i) {
      if (voiced) {
        hold[i] += 0.18f * (levels[i] - hold[i]);
      } else {
        hold[i] *= 0.993f;
      }
      levels[i] = 0.38f * levels[i] + (i < 14 ? 0.78f : 0.13f) * hold[i];
    }
    smoothBass(levels);
  }

  float blend(float live, float, float wet)
  {
    const float gain = 1.0f + 17.0f * speech.follow(live);
    return softLimit(0.84f * live + 1.52f * wet / gain);
  }
};

struct Haunting {
  static constexpr int frames = 128;
  static constexpr int pauseHops = 25;
  static constexpr int lockoutHops = 32;
  uint8_t history[frames][bands];
  int frame;
  int quiet;
  int remaining;
  int cooldown;
  Ducking speech;

  void reset()
  {
    memset(history, 0, sizeof(history));
    frame = 0;
    quiet = pauseHops;
    remaining = cooldown = 0;
    speech = {};
  }

  static float carrier(float noise) { return noise; }

  void shape(float *levels, float rms)
  {
    // Retain a square-root encoded envelope for each band, one byte per
    // band per hop. Read the oldest surviving frame before overwriting it
    // on the next hop. No microphone samples go into the reply buffer.
    for (int i = 0; i < bands; ++i) {
      const float code = sqrtf(levels[i] * (1.0f / 60.0f));
      history[frame][i] = static_cast<uint8_t>(code > 255.0f ? 255.0f : code);
    }
    frame = (frame + 1) % frames;

    // A pause of about 145 ms triggers one reply. Do not re-arm during
    // playback or the subsequent lockout.
    if (cooldown > 0) {
      --cooldown;
    }
    if (rms > 0.009f && remaining == 0 && cooldown == 0) {
      quiet = 0;
    } else if (quiet < pauseHops && ++quiet == pauseHops) {
      remaining = frames - 1;
    }
    for (int i = 0; i < bands; ++i) {
      const float code = history[frame][i];
      levels[i] = remaining > 0 ? code * code * 60.0f : 0.0f;
    }
    if (remaining > 0 && --remaining == 0) {
      cooldown = lockoutHops;
    }
  }

  float blend(float live, float, float wet)
  {
    const float gain = 1.0f + 42.0f * speech.follow(live);
    return softLimit(0.87f * live + 1.34f * wet / gain);
  }
};

template <typename Voice, int ReleaseMs = 22, bool Live = false>
class Processor : public VocoderProcessor<Voice> {
  using Base = VocoderProcessor<Voice>;
  static_assert(Base::NUM_BANDS == bands && Base::HOP_SIZE == 256 &&
                AUDIO_BLOCK_SAMPLES == 128 && AUDIO_SAMPLE_RATE_EXACT == 44100.0f,
                "the spectral voices require the 44.1 kHz speech bank");
public:
  static constexpr unsigned int latencySamples =
    Live ? 0 : Base::FFT_SIZE - AUDIO_BLOCK_SAMPLES;

  Processor(float attackMs = 2.0f,
            float releaseMs = ReleaseMs,
            float gateDbfs = -51.0f)
    : Base(attackMs, releaseMs, gateDbfs) {}
};

} // namespace spectral

using Choir = spectral::Processor<spectral::Choir, 48>;
using Wraith = spectral::Processor<spectral::Wraith>;
using Swarm = spectral::Processor<spectral::Swarm>;
using Oracle = spectral::Processor<spectral::Oracle, 22, true>;
using Haunting = spectral::Processor<spectral::Haunting, 22, true>;

} // namespace voicechanger

#endif
