#include "StereoChorus.h"

#include <VoiceChangerAudioSample.h>
#include <arm_math.h>
#include <math.h>
#include <string.h>

namespace voicechanger {

namespace {

constexpr float kHalfCycleDegrees = 180.0f;
constexpr float kFullCycleDegrees = 360.0f;

} // namespace

StereoChorus::StereoChorus(float delayMs, float depthMs, float rateHz, float wet)
{
  configure(delayMs, depthMs, rateHz, wet);
}

/**
 * Validate and apply the delay, modulation, and mix controls as one unit.
 *
 * The entire swept delay must remain inside the interpolation-safe region of
 * the circular buffer. Building the candidate values before assigning members
 * prevents a partially applied configuration if any argument is invalid. The
 * caller must pause Audio updates if changing these members during streaming.
 */
bool StereoChorus::configure(float delayMs,
                             float depthMs,
                             float rateHz,
                             float newWetMix)
{
  if (!isfinite(delayMs) || !isfinite(depthMs) || !isfinite(rateHz) ||
      !isfinite(newWetMix) || delayMs <= 0.0f || depthMs < 0.0f ||
      rateHz < 0.0f || rateHz > MAX_RATE_HZ || newWetMix < 0.0f ||
      newWetMix > 1.0f) {
    return false;
  }

  const float newCenterDelay = delayMs * SAMPLES_PER_MILLISECOND;
  const float newDepth = depthMs * SAMPLES_PER_MILLISECOND;
  const float minimumDelay = newCenterDelay - newDepth;
  const float maximumDelay = newCenterDelay + newDepth;
  // Allow only enough tolerance for an exact sample boundary to survive the
  // public milliseconds-to-samples conversion. clampDelay() still enforces
  // the hard bounds at every read.
  if (!isfinite(newCenterDelay) || !isfinite(newDepth) ||
      !isfinite(minimumDelay) || !isfinite(maximumDelay) ||
      minimumDelay < MIN_DELAY_SAMPLES - CONFIGURATION_EPSILON_SAMPLES ||
      maximumDelay > MAX_DELAY_SAMPLES + CONFIGURATION_EPSILON_SAMPLES) {
    return false;
  }

  centerDelaySamples = newCenterDelay;
  depthSamples = newDepth;
  phaseAdvanceDegrees = rateHz * DEGREES_PER_BLOCK;
  wetMix = newWetMix;
  return true;
}

/**
 * Discard all delayed audio and restart the stereo LFO at its reference phase.
 *
 * Configuration is deliberately retained, allowing reset() to mark a clean
 * stream boundary without making the caller repeat its control settings.
 */
void StereoChorus::reset()
{
  delayLine.clear();
  lfoPhaseDegrees = 0.0f;
}

float StereoChorus::clampDelay(float delaySamples)
{
  if (delaySamples < MIN_DELAY_SAMPLES) {
    return MIN_DELAY_SAMPLES;
  }
  if (delaySamples > MAX_DELAY_SAMPLES) {
    return MAX_DELAY_SAMPLES;
  }
  return delaySamples;
}

float StereoChorus::nextLfoPhase() const
{
  float phase = lfoPhaseDegrees + phaseAdvanceDegrees;
  if (phase > kHalfCycleDegrees) {
    phase -= kFullCycleDegrees;
  }
  return phase;
}

/**
 * Process one mono input block into left and right chorus outputs.
 *
 * CMSIS evaluates the starting LFO phase and a one-sample rotation once per
 * block. The per-sample loop rotates that sine/cosine pair with four
 * multiplications, avoiding both per-sample trigonometry and a coarse linear
 * approximation. Opposite sine values place the wet voices half a modulation
 * cycle apart.
 *
 * Write each input sample before reading its delayed positions. Keep the
 * delay and LFO moving even when the caller only needs the dry signal.
 */
void StereoChorus::processBlock(int16_t *left, int16_t *right)
{
  const float endPhase = nextLfoPhase();
  if (!right || wetMix == 0.0f) {
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      delayLine.push(left[i]);
    }
    if (right) {
      memcpy(right, left, AUDIO_BLOCK_SAMPLES * sizeof(*left));
    }
    lfoPhaseDegrees = endPhase;
    return;
  }

  float lfoSine;
  float lfoCosine;
  float rotationSine;
  float rotationCosine;
  arm_sin_cos_f32(lfoPhaseDegrees, &lfoSine, &lfoCosine);
  arm_sin_cos_f32(
    phaseAdvanceDegrees / static_cast<float>(AUDIO_BLOCK_SAMPLES),
    &rotationSine,
    &rotationCosine);

  const float dryMix = 1.0f - wetMix;

  for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
    const int16_t input = left[i];
    delayLine.push(input);
    const float leftDelay =
      clampDelay(centerDelaySamples + depthSamples * lfoSine);
    const float rightDelay =
      clampDelay(centerDelaySamples - depthSamples * lfoSine);
    const float dry = static_cast<float>(input);
    left[i] = saturatingFloatToInt16(
      dryMix * dry + wetMix * delayLine.read(leftDelay));
    right[i] = saturatingFloatToInt16(
      dryMix * dry + wetMix * delayLine.read(rightDelay));

    const float nextSine =
      lfoSine * rotationCosine + lfoCosine * rotationSine;
    lfoCosine =
      lfoCosine * rotationCosine - lfoSine * rotationSine;
    lfoSine = nextSine;
  }

  lfoPhaseDegrees = endPhase;
}

} // namespace voicechanger
