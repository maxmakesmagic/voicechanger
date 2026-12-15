#ifndef voicechanger_vocoder_h_
#define voicechanger_vocoder_h_

#include "VocoderProcessor.h"

namespace voicechanger {

struct VocoderCarrier {
  float phase = 0.0f;
  float phaseIncrement = 0.0f;
  float noiseMix = 0.0f;

  void reset() { phase = 0.0f; }
  float carrier(float noise);
  static void shape(float *, float) {}
  static float blend(float, float, float wet) { return wet; }
};

} // namespace voicechanger

/**
 * Mono spectral vocoder with a self-contained harmonic/noise carrier.
 *
 * The microphone spectrum is divided into perceptually spaced bands. Each
 * band's smoothed amplitude controls the matching band of a continuously
 * generated carrier, transferring the rhythm and resonances of speech onto a
 * synthetic sound. A small deterministic noise component gives unvoiced
 * consonants useful carrier energy without requiring a second audio input.
 *
 * Background:
 *   https://en.wikipedia.org/wiki/Vocoder
 *   https://en.wikipedia.org/wiki/Short-time_Fourier_transform
 */
class AudioEffectVocoder
  : public AudioStream,
    public voicechanger::VocoderProcessor<voicechanger::VocoderCarrier>
{
public:
  static constexpr float MIN_CARRIER_HZ = 40.0f;
  static constexpr float MAX_CARRIER_HZ = 1000.0f;
  static constexpr float DEFAULT_CARRIER_HZ = 110.0f;
  static constexpr float DEFAULT_NOISE_MIX = 0.15f;

  AudioEffectVocoder();

  // Apply all controls together. Invalid or non-finite values leave the
  // previous configuration unchanged. Pause Audio updates before changing
  // these values or calling reset() on a live stream.
  bool configure(float carrierHz,
                 float attackMs,
                 float releaseMs,
                 float noiseMix,
                 float gateThresholdDbfs);

  void update(void) override;

private:
  audio_block_t *inputQueueArray[1];
};

#endif
