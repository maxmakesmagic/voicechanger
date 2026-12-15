#ifndef VOICECHANGER_METALLIC_H_
#define VOICECHANGER_METALLIC_H_

#include <AudioStream.h>
#include <VoiceChangerAudioSample.h>

#include <math.h>
#include <stdint.h>
#include <string.h>

namespace voicechanger {

/**
 * Give vowels a metallic buzz and keep the higher sounds of speech clear.
 * Metallic voice{{52.0f, {79, 41}, {0.56f, -0.31f}}} varies the lower
 * part of the voice 52 times per second and adds two short echoes.
 * Call processBlock() on each block of 128 signed 16-bit samples and
 * reset() between recordings to clear the echoes.
 */
class Metallic
{
  static constexpr unsigned int delaySamples = 128;

public:
  static constexpr unsigned int latencySamples = 0;

  /**
   * Set the buzz rate in hertz and two echo delays in samples. At 44.1 kHz,
   * 44 samples take about 1 ms. Each feedback value sends a fraction of
   * the corresponding echo around again. Negative values invert the echo.
   * Use valid() to make sure the settings let the echoes fade away.
   */
  struct Preset {
    float ringHz;
    unsigned int tapSamples[2];
    float feedback[2];

    constexpr bool valid() const
    {
      // Keep the worst-case loop gain below unity, regardless of tap signs.
      const float a = feedback[0] < 0 ? -feedback[0] : feedback[0];
      const float b = feedback[1] < 0 ? -feedback[1] : feedback[1];
      return ringHz >= 1.0f && ringHz <= 20000.0f &&
             tapSamples[0] >= 1 && tapSamples[0] <= delaySamples &&
             tapSamples[1] >= 1 && tapSamples[1] <= delaySamples &&
             a < 1.0f && b < 1.0f && a + b < 1.0f;
    }
  };

  // The manifest generator validates the same bounds before emitting a preset.
  explicit constexpr Metallic(Preset preset) : preset_(preset) {}

  void reset()
  {
    phase_ = low_ = 0.0f;
    head_ = 0;
    memset(delay_, 0, sizeof(delay_));
  }

  void processBlock(int16_t *samples)
  {
    const float increment = preset_.ringHz / AUDIO_SAMPLE_RATE_EXACT;
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      const float input = samples[i];
      phase_ += increment;
      if (phase_ >= 1.0f) {
        phase_ -= 1.0f;
      }
      const float ring = 4.0f * fabsf(phase_ - 0.5f) - 1.0f;

      // Keep consonants above the low-pass split clear.
      low_ = flushQuiet(low_ + 0.214f * (input - low_));
      const float metal =
        low_ * (0.32f + 1.42f * ring) + 0.85f * (input - low_);
      const float a = delay_[(head_ - preset_.tapSamples[0]) % delaySamples];
      const float b = delay_[(head_ - preset_.tapSamples[1]) % delaySamples];
      delay_[head_] =
        flushQuiet(metal + preset_.feedback[0] * a + preset_.feedback[1] * b);
      head_ = (head_ + 1) % delaySamples;

      const float mix = 0.56f * (metal + 0.83f * a - 0.52f * b) + 0.12f * input;
      samples[i] = saturatingFloatToInt16(
        mix / (1.0f + fabsf(mix) * (1.0f / 32000.0f)));
    }
  }

private:
  // Feedback can otherwise leave subnormal values circulating in silence.
  static float flushQuiet(float value)
  {
    return fabsf(value) < 1.0e-20f ? 0.0f : value;
  }

  const Preset preset_;
  float phase_ = 0.0f;
  float low_ = 0.0f;
  unsigned int head_ = 0;
  float delay_[delaySamples]{};
};

} // namespace voicechanger

#endif
