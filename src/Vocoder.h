#ifndef voicechanger_vocoder_h_
#define voicechanger_vocoder_h_

#include "VocoderProcessor.h"

namespace voicechanger {

/** Generate a steady buzz and blend in noise for consonants such as "s". */
struct VocoderCarrier {
  float phase = 0.0f;
  float phaseIncrement = 0.0f;
  float noiseMix = 0.0f;

  void reset() { phase = 0.0f; }
  float carrier(float noise);
  static void shape(float *, float) {}
  static float blend(float, float, float wet) { return wet; }
};

/**
 * Make a steady buzz speak. The vocoder follows the loudness of speech
 * in each frequency range and applies it to the same range of the buzz
 * (the carrier). Set its pitch in hertz and use noiseMix to blend from
 * pure buzz (0) to a whisper made of noise (1).
 *
 * Attack and release control how quickly the sound rises and fades in
 * milliseconds. The gate quiets background sound below a level measured
 * in decibels relative to full scale (dBFS). Each call to processBlock()
 * replaces 128 mono samples. Allow 896 samples of delay at 44.1 kHz.
 *
 * Background:
 *   https://en.wikipedia.org/wiki/Vocoder
 *   https://en.wikipedia.org/wiki/Short-time_Fourier_transform
 */
class ClassicVocoder : public VocoderProcessor<VocoderCarrier>
{
public:
  static constexpr unsigned latencySamples = FFT_SIZE - AUDIO_BLOCK_SAMPLES;
  static constexpr float MIN_CARRIER_HZ = 40.0f;
  static constexpr float MAX_CARRIER_HZ = 1000.0f;
  static constexpr float DEFAULT_CARRIER_HZ = 110.0f;
  static constexpr float DEFAULT_NOISE_MIX = 0.15f;

  ClassicVocoder();
  ClassicVocoder(float carrierHz, float attackMs, float releaseMs,
                 float noiseMix, float gateDbfs);

  // Apply all controls together. Invalid or non-finite values leave the
  // previous configuration unchanged. Pause Audio updates before changing
  // these values or calling reset() on a live stream.
  bool configure(float carrierHz,
                 float attackMs,
                 float releaseMs,
                 float noiseMix,
                 float gateThresholdDbfs);
};

} // namespace voicechanger

#endif
