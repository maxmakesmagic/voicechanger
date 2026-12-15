#ifndef voicechanger_spectral_voices_h_
#define voicechanger_spectral_voices_h_

#include "VocoderProcessor.h"

#include <array>
#include <type_traits>
#include <utility>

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

/**
 * Use white noise as the carrier, the sound that speech shapes into words.
 * This gives a breathy whisper with no fixed pitch.
 */
struct Noise {
  /** Pass {} because there are no notes to tune. */
  struct Settings {};
  static float generate(const Settings &, float noise) { return noise; }
};

/**
 * Make four buzzing notes speak together. Set their pitches in hertz (Hz).
 * Each note drifts slightly in pitch, and a little noise helps carry the
 * hiss of sounds like "s".
 */
struct Chord {
  using Settings = std::array<float, 4>;
  float phase[4]{};
  float driftPhase = 0.0f;

  float generate(const Settings &hz, float noise)
  {
    const float drift = triangle(driftPhase, 0.62f);
    return 0.28f * saw(phase[0], hz[0] + drift * 0.8f)
         + 0.25f * saw(phase[1], hz[1] - drift * 1.3f)
         + 0.21f * saw(phase[2], hz[2] - drift * 1.0f)
         + 0.22f * saw(phase[3], hz[3] + drift * 1.9f)
         + 0.04f * noise;
  }
};

/**
 * Use three rapidly wavering notes for a restless buzz. Set their center
 * frequencies in Hz. The first two sweep in opposite directions while
 * the third moves more slowly.
 */
struct Cluster {
  using Settings = std::array<float, 3>;
  float phase[3]{};
  float flutterPhase = 0.0f;
  float driftPhase = 0.0f;

  float generate(const Settings &hz, float noise)
  {
    const float flutter = triangle(flutterPhase, 11.4f);
    const float drift = triangle(driftPhase, 4.2f);
    return 0.34f * saw(phase[0], hz[0] + 42.0f * flutter)
         + 0.32f * saw(phase[1], hz[1] - 33.0f * flutter)
         + 0.27f * saw(phase[2], hz[2] + 51.0f * drift)
         + 0.07f * noise;
  }
};

/**
 * Give a single note a buzz with a little hiss. The two settings are the
 * pitch in Hz and the fraction of noise, from zero to one.
 */
struct Sawtooth {
  struct Settings { float frequencyHz, noiseMix; };
  float phase = 0.0f;

  float generate(const Settings &settings, float noise)
  {
    const float tone = saw(phase, settings.frequencyHz);
    return tone + settings.noiseMix * (noise - tone);
  }
};

/**
 * Turn white noise into a softer rush of air. Set the frequency in Hz
 * above which the filter reduces the hiss.
 */
struct FilteredNoise {
  struct Settings {
    Settings(float cutoffHz = 800.0f)
      : weight(1.0f - expf(-6.283185307f * cutoffHz / AUDIO_SAMPLE_RATE_EXACT)) {}
    float weight;
  };

  float level = 0.0f;

  float generate(const Settings &settings, float noise)
  {
    level += settings.weight * (noise - level);
    return level;
  }
};

/**
 * Repeat a short recording as the sound that speech shapes. Supply N
 * mono samples at 44.1 kHz, scaled to the range from -1 to 1. Add a
 * small fraction of noise to fill in frequencies missing from the loop.
 */
template <unsigned N>
struct SampleLoop {
  static_assert(N > 0, "A carrier needs at least one sample");
  struct Settings {
    float noiseMix;
    float samples[N];
  };
  unsigned index = 0;

  float generate(const Settings &settings, float noise)
  {
    const float sample = settings.samples[index];
    if (++index == N) {
      index = 0;
    }
    return sample + settings.noiseMix * (noise - sample);
  }
};

/**
 * Keep the speech pattern intact. Each frequency range (band) in the
 * microphone signal controls the same range in the carrier.
 */
struct DirectBands {
  static void shape(float *, float) {}
};

/**
 * Keep low notes in a chord audible together as the speaker changes pitch.
 * Blend each of the eight lowest band levels with their shared level so
 * that a strong note also brings out its neighbors.
 */
struct SmoothBass {
  static void shape(float *levels, float)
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

/**
 * Brighten vowels by shifting the speech pattern up two bands.
 * The carrier still plays the same notes.
 */
struct ShiftBands {
  static void shape(float *levels, float)
  {
    // Work downwards so each source band survives its two-band shift.
    for (int i = bands - 1; i >= 0; --i) {
      levels[i] = 0.20f * levels[i] + (i >= 2 ? 0.70f * levels[i - 2] : 0.0f);
    }
  }
};

/**
 * Let vowels linger under the next consonant and fade into pauses.
 * Strong low and middle frequencies refresh the stored band levels.
 * A short hiss comes through immediately without replacing the vowel.
 */
struct HoldBands {
  float hold[bands]{};

  void shape(float *levels, float rms)
  {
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
    SmoothBass::shape(levels, rms);
  }
};

/**
 * Make the carrier answer once after about 145 ms of quiet. It follows
 * the last 0.74 seconds of band levels, including the pause. Pair with
 * DuckMix to hear the live speaker while the reply is silent.
 */
struct ReplyBands {
  static constexpr int frames = 128;
  static constexpr int pauseHops = 25;
  static constexpr int lockoutHops = 32;
  uint8_t history[frames][bands]{};
  int frame = 0;
  int quiet = pauseHops;
  int remaining = 0;
  int cooldown = 0;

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
};

/**
 * Hold the last clear vowel until a new vowel replaces it or reset()
 * clears the sound. A hiss cannot erase a sustained note. Pair this
 * with a chord and DuckMix to hear the note between words.
 */
struct FreezeBands {
  float held[bands]{};

  void shape(float *levels, float rms)
  {
    float vowel = 0.0f;
    float hiss = 0.0f;
    for (int i = 0; i < bands; ++i) {
      (i < 12 ? vowel : hiss) += levels[i];
    }
    if (rms > 0.024f && vowel > 2.0f * hiss) {
      memcpy(held, levels, sizeof(held));
    } else {
      memcpy(levels, held, sizeof(held));
    }
  }
};

/**
 * Spread each part of the voice into neighboring frequencies and let
 * it fade for a moment. This blurs the edges between syllables.
 */
struct SmearBands {
  float previous[bands]{};

  void shape(float *levels, float)
  {
    float left = levels[0];
    for (int i = 0; i < bands; ++i) {
      const float center = levels[i];
      const float right = i + 1 < bands ? levels[i + 1] : center;
      const float blurred = 0.25f * (left + 2.0f * center + right);
      previous[i] += 0.12f * (blurred - previous[i]);
      levels[i] = previous[i];
      left = center;
    }
  }
};

/**
 * Reverse the order of the 20 speech bands. Bass in the microphone
 * brings out treble in the carrier, and a hiss brings out its bass.
 */
struct InvertBands {
  static void shape(float *levels, float)
  {
    for (int i = 0; i < bands / 2; ++i) {
      std::swap(levels[i], levels[bands - 1 - i]);
    }
  }
};

/**
 * Let the lowest band through first. Each higher band follows four
 * analysis steps (about 23 ms) later. The highest arrives about 441 ms
 * after the lowest. A short word spreads into a rising sweep.
 */
struct DelayBands {
  static constexpr unsigned frames = 4 * (bands - 1) + 1;
  float history[frames][bands]{};
  unsigned head = 0;

  void shape(float *levels, float)
  {
    for (unsigned i = 0; i < bands; ++i) {
      history[head][i] = levels[i];
      levels[i] = history[(head + frames - 4 * i) % frames][i];
    }
    head = (head + 1) % frames;
  }
};

/**
 * Bring back the edges of words by keeping the high frequencies of the
 * microphone signal. Feed extract() the delayed sample so sounds like
 * "s" and "t" line up with the synthesized voice.
 */
struct Consonants {
  float low = 0.0f;

  float extract(float delayed)
  {
    low += 0.30f * (delayed - low);
    return delayed - low;
  }
};

/**
 * Blend the synthesized voice (wet) with the original speech (dry),
 * delayed to match the synthesis. Raise consonants to clarify words
 * without bringing back as much of the speaker's natural pitch.
 */
struct AlignedMix {
  static constexpr bool live = false;
  /** Linear gains for each part. Zero mutes a part and one keeps its level. */
  struct Settings { float wet, consonants, dry; };
  Consonants consonants;

  float blend(const Settings &mix, float, float delayed, float wet)
  {
    return softLimit(mix.wet * wet + mix.consonants * consonants.extract(delayed)
                     + mix.dry * delayed);
  }
};

/**
 * Thin out a heavy voice by reducing low frequencies in the synthesized
 * sound. Add the high frequencies of the delayed speech for clarity.
 */
struct HighPassMix {
  static constexpr bool live = false;
  /** Linear gains for the filtered voice and high speech frequencies. */
  struct Settings { float wet, consonants; };
  Consonants consonants;
  float body = 0.0f;

  float blend(const Settings &mix, float, float delayed, float wet)
  {
    body += 0.090f * (wet - body);
    return softLimit(mix.wet * (wet - body)
                     + mix.consonants * consonants.extract(delayed));
  }
};

/**
 * Make the synthesized voice swell and recede while the delayed speech
 * and consonant gains stay steady. A pulseDepth of 0.2 with wet set to
 * 0.8 sweeps the wet gain from 0.6 to 1.0.
 */
struct PulseMix {
  static constexpr bool live = false;
  /** Three linear gains, the pulse depth and the rate in cycles per second. */
  struct Settings { float wet, consonants, dry, pulseDepth, pulseHz; };
  Consonants consonants;
  float pulsePhase = 0.0f;

  float blend(const Settings &mix, float, float delayed, float wet)
  {
    const float pulse = triangle(pulsePhase, mix.pulseHz);
    return softLimit(wet * (mix.wet + mix.pulseDepth * pulse)
                     + mix.consonants * consonants.extract(delayed)
                     + mix.dry * delayed);
  }
};

/**
 * Keep live speech clear over a lingering sound or reply. Louder speech
 * turns down the synthesized voice, which returns as the speaker pauses.
 * Increase ducking for a stronger reduction or set it to zero to disable it.
 */
struct DuckMix {
  static constexpr bool live = true;
  /** Linear gains for synthesis and live speech, then ducking strength. */
  struct Settings { float wet, dry, ducking; };
  float level = 0.0f;

  float blend(const Settings &mix, float input, float, float wet)
  {
    const float peak = fabsf(input) * (1.0f / 32768.0f);
    level += (peak > level ? 0.014f : 0.00033f) * (peak - level);
    const float gain = 1.0f + mix.ducking * level;
    return softLimit(mix.dry * input + mix.wet * wet / gain);
  }
};

/**
 * Use the live microphone to turn down the effect without playing the
 * microphone itself. Other layers must line up with the synthesized sound.
 */
struct WetDuckMix : DuckMix {
  static constexpr bool live = false;
};

/**
 * Combine three choices for VocoderProcessor. Carrier generates the sound.
 * Bands controls how speech shapes it. Mix blends the result with the
 * microphone. Calling reset() clears the history and keeps the settings.
 */
template <typename Carrier, typename Bands, typename Mix>
struct Voice {
  typename Carrier::Settings carrierSettings{};
  typename Mix::Settings mixSettings{};
  Carrier source;
  Bands envelope;
  Mix output;

  void reset()
  {
    source = {};
    envelope = {};
    output = {};
  }

  float carrier(float noise) { return source.generate(carrierSettings, noise); }
  void shape(float *levels, float rms) { envelope.shape(levels, rms); }

  float blend(float live, float delayed, float wet)
  {
    return output.blend(mixSettings, live, delayed, wet);
  }
};

/**
 * Turn mono speech into a chosen spectral voice at 44.1 kHz. Keep one
 * processor per stream. Each call to processBlock() replaces 128 input
 * samples with the output. The delayed microphone path adds 896 samples
 * (about 20 ms). DuckMix passes live speech through without this delay.
 *
 * This whisper uses an 8 ms attack, an 80 ms release and a -45 dBFS gate.
 * Noise takes no settings. The mix adds a little consonant detail and
 * leaves out the full microphone signal.
 *
 * @code
 * using namespace voicechanger::spectral;
 * static Processor<Noise, DirectBands, AlignedMix> whisper{
 *   8.0f, 80.0f, -45.0f, {}, {1.0f, 0.2f, 0.0f}};
 * void process(int16_t *samples) { whisper.processBlock(samples); }
 * @endcode
 */
template <typename Carrier, typename Bands, typename Mix>
class Processor : public VocoderProcessor<Voice<Carrier, Bands, Mix>> {
  using Base = VocoderProcessor<Voice<Carrier, Bands, Mix>>;
  static_assert(Base::NUM_BANDS == bands && Base::HOP_SIZE == 256 &&
                AUDIO_BLOCK_SAMPLES == 128 && AUDIO_SAMPLE_RATE_EXACT == 44100.0f,
                "the spectral voices require the 44.1 kHz speech bank");
public:
  static constexpr bool sustains = std::is_same_v<Bands, FreezeBands>;
  static constexpr unsigned int latencySamples =
    Mix::live ? 0 : Base::FFT_SIZE - AUDIO_BLOCK_SAMPLES;

  Processor(float attackMs, float releaseMs, float gateDbfs,
            typename Carrier::Settings carrier, typename Mix::Settings mix)
    : Base(attackMs, releaseMs, gateDbfs)
  {
    this->voice.carrierSettings = carrier;
    this->voice.mixSettings = mix;
  }
};

} // namespace spectral
} // namespace voicechanger

#endif
