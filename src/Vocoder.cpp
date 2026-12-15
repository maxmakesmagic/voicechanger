#include "Vocoder.h"

voicechanger::ClassicVocoder::ClassicVocoder()
  : VocoderProcessor(DEFAULT_ATTACK_MS, DEFAULT_RELEASE_MS, DEFAULT_GATE_THRESHOLD_DBFS)
{
  voice.phaseIncrement = DEFAULT_CARRIER_HZ / AUDIO_SAMPLE_RATE_EXACT;
  voice.noiseMix = DEFAULT_NOISE_MIX;
}

voicechanger::ClassicVocoder::ClassicVocoder(float carrierHz, float attackMs,
                                            float releaseMs, float noiseMix,
                                            float gateDbfs)
  : ClassicVocoder()
{
  // If any control is invalid, keep all five defaults together.
  configure(carrierHz, attackMs, releaseMs, noiseMix, gateDbfs);
}

bool voicechanger::ClassicVocoder::configure(float carrierHz,
                                            float attackMs,
                                            float releaseMs,
                                            float noiseMix,
                                            float gateThresholdDbfs)
{
  if (!isfinite(carrierHz) || carrierHz < MIN_CARRIER_HZ ||
      carrierHz > MAX_CARRIER_HZ || !isfinite(noiseMix) ||
      noiseMix < 0.0f || noiseMix > 1.0f ||
      !configureEnvelope(attackMs, releaseMs, gateThresholdDbfs)) {
    return false;
  }
  voice.phaseIncrement = carrierHz / AUDIO_SAMPLE_RATE_EXACT;
  voice.noiseMix = noiseMix;
  return true;
}

/** Generate one continuous, antialiased saw/noise carrier sample. */
float voicechanger::VocoderCarrier::carrier(float noise)
{
  float saw = 2.0f * phase - 1.0f;
  if (phase < phaseIncrement) {
    const float position = phase / phaseIncrement;
    saw -= position + position - position * position - 1.0f;
  } else if (phase > 1.0f - phaseIncrement) {
    const float position = (phase - 1.0f) / phaseIncrement;
    saw -= position * position + position + position + 1.0f;
  }
  phase += phaseIncrement;
  if (phase >= 1.0f) {
    phase -= 1.0f;
  }

  return saw + noiseMix * (noise - saw);
}
