#ifndef stereo_chorus_h_
#define stereo_chorus_h_

#include <Arduino.h>
#include <AudioStream.h>

#include "FractionalDelayLine.h"

namespace voicechanger {

/**
 * Widen a mono voice by mixing it with two moving echoes. For example,
 * StereoChorus chorus{18, 8, 0.8f, 0.6f} sweeps the delays from 10 to
 * 26 ms and back 0.8 times per second. As one delay grows, the other
 * shrinks. Each ear hears 60% delayed sound and 40% original sound.
 *
 * Keep one chorus per stream. Put AUDIO_BLOCK_SAMPLES mono samples in
 * left, then call chorus.processBlock(left, right) with a separate right
 * buffer of the same size. Both buffers now hold the stereo output.
 * Call reset() between recordings to clear the echoes and restart the sweep.
 *
 * @see https://en.wikipedia.org/wiki/Chorus_effect
 */
class StereoChorus
{
public:
  static constexpr unsigned latencySamples = 0;
  static constexpr bool stereo = true;

  static constexpr size_t DELAY_LINE_SAMPLES = 2048;
  static constexpr float MIN_DELAY_SAMPLES = 1.0f;
  static constexpr float MAX_DELAY_SAMPLES =
    static_cast<float>(DELAY_LINE_SAMPLES - 3U);
  static constexpr float MAX_RATE_HZ = 5.0f;
  static constexpr float MAX_DEPTH_SAMPLES =
    (MAX_DELAY_SAMPLES - MIN_DELAY_SAMPLES) * 0.5f;

  // Even the deepest valid sweep must keep moving forward through input time.
  static_assert(6.28318530718f * MAX_RATE_HZ * MAX_DEPTH_SAMPLES /
                  AUDIO_SAMPLE_RATE_EXACT < 1.0f,
                "maximum modulation must not reverse the delay read head");

  static constexpr float DEFAULT_DELAY_MS = 18.0f;
  static constexpr float DEFAULT_DEPTH_MS = 8.0f;
  static constexpr float DEFAULT_RATE_HZ = 0.8f;
  static constexpr float DEFAULT_WET_MIX = 0.6f;

  StereoChorus() = default;

  // Invalid initial settings leave the default preset in place.
  StereoChorus(float delayMs, float depthMs, float rateHz, float wet);

  // Validate every value before changing the configuration. Invalid values
  // leave the last valid configuration untouched. The member writes are not
  // interrupt-atomic. Pause Audio updates before calling this on a live stream.
  // New settings take effect immediately and large runtime jumps may click.
  bool configure(float delayMs, float depthMs, float rateHz, float wetMix);

  // Clear delay and LFO history while preserving the current configuration.
  // Pause Audio updates before calling this on target hardware.
  void reset();

  // Pass nullptr for right to keep left dry while advancing the delay and LFO.
  void processBlock(int16_t *left, int16_t *right);

private:
  static constexpr float SAMPLES_PER_MILLISECOND =
    AUDIO_SAMPLE_RATE_EXACT / 1000.0f;
  static constexpr float DEGREES_PER_BLOCK =
    360.0f * static_cast<float>(AUDIO_BLOCK_SAMPLES) /
    AUDIO_SAMPLE_RATE_EXACT;
  static constexpr float CONFIGURATION_EPSILON_SAMPLES = 0.001f;

  static float clampDelay(float delaySamples);
  float nextLfoPhase() const;

  FractionalDelayLine<DELAY_LINE_SAMPLES> delayLine;

  float centerDelaySamples = DEFAULT_DELAY_MS * SAMPLES_PER_MILLISECOND;
  float depthSamples = DEFAULT_DEPTH_MS * SAMPLES_PER_MILLISECOND;
  float phaseAdvanceDegrees = DEFAULT_RATE_HZ * DEGREES_PER_BLOCK;
  float wetMix = DEFAULT_WET_MIX;
  float lfoPhaseDegrees = 0.0f;
};

} // namespace voicechanger

#endif
