#ifndef voicechanger_vocoder_processor_h_
#define voicechanger_vocoder_processor_h_

#include <Arduino.h>
#include <AudioStream.h>
#include <VoiceChangerAudioSample.h>
#include <arm_math.h>
#include <arm_common_tables.h>
#include <arm_const_structs.h>

#include <math.h>
#include <stdint.h>
#include <string.h>

namespace voicechanger {

/**
 * Make a synthetic sound (the carrier) speak. Every 256 samples, the
 * vocoder measures how loud the microphone is in 20 frequency ranges
 * (bands). Voice supplies the carrier, adjusts those levels and mixes the
 * resulting sound with live or delayed speech.
 *
 * Attack and release set how quickly the band levels rise and fall, in
 * milliseconds. Short attacks catch the starts of words. Longer releases
 * let sounds linger. Below the gate threshold, the levels fade toward
 * silence. The threshold is in decibels relative to full scale (dBFS).
 * Raising it from -60 to -40 rejects more background noise.
 *
 * Derive from this class to use the same block processing on the host
 * and the board without requiring an AudioStream.
 */
template <typename Voice>
class VocoderProcessor
{
public:
  static constexpr int FFT_SIZE = 1024;
  static constexpr int NUM_BINS = FFT_SIZE / 2 + 1;
  static constexpr int HOP_SIZE = 256;
  static constexpr int OUT_FIFO_SIZE = 512;
  static constexpr int NUM_BANDS = 20;

  // Half-open FFT-bin ranges used by the spectral envelope follower. Narrower
  // low bands preserve individual carrier harmonics while progressively wider
  // high bands follow the ear's coarser frequency resolution.
  inline static constexpr uint16_t BAND_EDGE_BINS[NUM_BANDS + 1] = {
    2, 3, 4, 5, 6, 8, 10, 13, 16, 20, 25,
    31, 39, 49, 61, 76, 95, 118, 146, 181, 234
  };

  static constexpr float MAX_ATTACK_MS = 1000.0f;
  static constexpr float MAX_RELEASE_MS = 5000.0f;
  static constexpr float MIN_GATE_DBFS = -96.0f;
  static constexpr float MAX_GATE_DBFS = 0.0f;

  static constexpr float DEFAULT_ATTACK_MS = 8.0f;
  static constexpr float DEFAULT_RELEASE_MS = 80.0f;
  static constexpr float DEFAULT_GATE_THRESHOLD_DBFS = -45.0f;

  static_assert(FFT_SIZE == 1024, "the fixed CMSIS RFFT requires 1024 samples");
  static_assert(FFT_SIZE == 4 * HOP_SIZE, "the WOLA gain assumes 75% overlap");
  static_assert(HOP_SIZE % AUDIO_BLOCK_SAMPLES == 0,
                "vocoder frames must align with Teensy audio blocks");
  static_assert(OUT_FIFO_SIZE >= HOP_SIZE, "the FIFO must hold a complete hop");
  static_assert((OUT_FIFO_SIZE & (OUT_FIFO_SIZE - 1)) == 0,
                "the output FIFO size must be a power of two");
  static_assert(BAND_EDGE_BINS[NUM_BANDS] <= NUM_BINS - 1,
                "vocoder bands must end below the real-only Nyquist bin");

  // Keep the current configuration when clearing the streaming state.
  void reset()
  {
    outputFifoHead = outputFifoTail = outputFifoCount = 0;
    inputFill = 0;
    noiseState = 0x6D2B79F5U;
    voice.reset();

    // The transforms overwrite both scratch buffers in full on every hop.
    memset(modulatorHistory, 0, sizeof(modulatorHistory));
    memset(carrierHistory, 0, sizeof(carrierHistory));
    memset(bandEnvelope, 0, sizeof(bandEnvelope));
    memset(outputAccumulator, 0, sizeof(outputAccumulator));
  }

  // Consume a single microphone block in place. While the first hop fills,
  // the wet path is silent. The live and delayed taps stay available to the
  // voice throughout, including during priming.
  void processBlock(int16_t *samples)
  {
    constexpr int historyStart = FFT_SIZE - AUDIO_BLOCK_SAMPLES;
    memmove(modulatorHistory, modulatorHistory + AUDIO_BLOCK_SAMPLES,
            historyStart * sizeof(float));
    memmove(carrierHistory, carrierHistory + AUDIO_BLOCK_SAMPLES,
            historyStart * sizeof(float));

    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      modulatorHistory[historyStart + i] = static_cast<float>(samples[i]);
      carrierHistory[historyStart + i] = 16384.0f * voice.carrier(whiteNoise());
    }

    inputFill += AUDIO_BLOCK_SAMPLES;
    if (inputFill >= HOP_SIZE) {
      inputFill -= HOP_SIZE;
      processFrame();
    }

    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      float wet = 0.0f;
      if (outputFifoCount != 0U) {
        wet = outputFifo[outputFifoTail];
        outputFifoTail = (outputFifoTail + 1U) & (OUT_FIFO_SIZE - 1U);
        --outputFifoCount;
      }
      samples[i] = saturatingFloatToInt16(
        voice.blend(samples[i], modulatorHistory[i], wet));
    }
  }

protected:
  Voice voice;

  VocoderProcessor(float attackMs, float releaseMs, float gateThresholdDbfs)
  {
    rfft.Sint = arm_cfft_sR_f32_len512;
    rfft.fftLenRFFT = FFT_SIZE;
    rfft.pTwiddleRFFT = const_cast<float32_t *>(twiddleCoef_rfft_1024);

    constexpr float twoPi = 6.283185307179586476925286766559f;
    for (int i = 0; i < FFT_SIZE; ++i) {
      window[i] = 0.5f - 0.5f * cosf(twoPi * static_cast<float>(i) / FFT_SIZE);
    }
    // The generator rejects invalid manifests. If a direct C++ caller passes
    // invalid controls, fall back to the entire stock envelope as a unit.
    if (!configureEnvelope(attackMs, releaseMs, gateThresholdDbfs)) {
      configureEnvelope(DEFAULT_ATTACK_MS, DEFAULT_RELEASE_MS,
                        DEFAULT_GATE_THRESHOLD_DBFS);
    }
    reset();
  }

  bool configureEnvelope(float attackMs, float releaseMs, float gateThresholdDbfs)
  {
    if (!isfinite(attackMs) || !isfinite(releaseMs) ||
        !isfinite(gateThresholdDbfs) ||
        attackMs < 0.0f || attackMs > MAX_ATTACK_MS ||
        releaseMs < 0.0f || releaseMs > MAX_RELEASE_MS ||
        gateThresholdDbfs < MIN_GATE_DBFS || gateThresholdDbfs > MAX_GATE_DBFS) {
      return false;
    }

    // A periodic Hann window has mean-square gain 3/8. Positive frequencies
    // hold half the non-DC power, so convert dBFS to unscaled RFFT power.
    const float threshold = 32768.0f * powf(10.0f, gateThresholdDbfs / 20.0f);
    gatePower = threshold * threshold * FFT_SIZE * FFT_SIZE * (3.0f / 16.0f);
    attackCoefficient = envelopeCoefficient(attackMs);
    releaseCoefficient = envelopeCoefficient(releaseMs);
    return true;
  }

private:
  static float envelopeCoefficient(float milliseconds)
  {
    if (milliseconds == 0.0f) {
      return 0.0f;
    }
    const float samples = milliseconds * (AUDIO_SAMPLE_RATE_EXACT / 1000.0f);
    return expf(-static_cast<float>(HOP_SIZE) / samples);
  }

  float whiteNoise()
  {
    noiseState ^= noiseState << 13;
    noiseState ^= noiseState >> 17;
    noiseState ^= noiseState << 5;
    return static_cast<float>(noiseState >> 8) * (1.0f / 8388608.0f) - 1.0f;
  }

  // Both transforms use the same scratch space. Only the microphone band
  // powers must survive the second transform.
  void analyze(const float *history, float *powers)
  {
    for (int i = 0; i < FFT_SIZE; ++i) {
      fftTimeBuffer[i] = history[i] * window[i];
    }
    arm_rfft_fast_f32(&rfft, fftTimeBuffer, spectrum, 0);
    for (int band = 0; band < NUM_BANDS; ++band) {
      float power = 0.0f;
      for (int bin = BAND_EDGE_BINS[band]; bin < BAND_EDGE_BINS[band + 1]; ++bin) {
        const float real = spectrum[2 * bin];
        const float imaginary = spectrum[2 * bin + 1];
        power += real * real + imaginary * imaginary;
      }
      powers[band] = power;
    }
  }

  void processFrame()
  {
    float levels[NUM_BANDS];
    float carrierPowers[NUM_BANDS];
    analyze(modulatorHistory, levels);
    analyze(carrierHistory, carrierPowers);

    float totalPower = 0.0f;
    for (float power : levels) {
      totalPower += power;
    }

    const bool gateIsOpen = totalPower >= gatePower;
    for (int band = 0; band < NUM_BANDS; ++band) {
      const float target = gateIsOpen ? sqrtf(levels[band]) : 0.0f;
      const float coefficient =
        target > bandEnvelope[band] ? attackCoefficient : releaseCoefficient;
      bandEnvelope[band] = coefficient * bandEnvelope[band] +
                           (1.0f - coefficient) * target;
      levels[band] = bandEnvelope[band];
    }

    // Shape a copy, so a held chord or replay cannot feed the next frame.
    const float rms = sqrtf(totalPower * (16.0f / 3.0f)) / (32768.0f * FFT_SIZE);
    voice.shape(levels, rms);
    for (int band = 0; band < NUM_BANDS; ++band) {
      float gain = 0.0f;
      if (carrierPowers[band] > 0.0f) {
        gain = levels[band] / sqrtf(carrierPowers[band]);
        if (gain > 64.0f) {
          gain = 64.0f;
        }
      }
      for (int bin = BAND_EDGE_BINS[band]; bin < BAND_EDGE_BINS[band + 1]; ++bin) {
        spectrum[2 * bin] *= gain;
        spectrum[2 * bin + 1] *= gain;
      }
    }

    // The packed real FFT stores DC and Nyquist at indices 0 and 1.
    // Suppress all frequencies outside the speech bands.
    memset(spectrum, 0, 2 * BAND_EDGE_BINS[0] * sizeof(float));
    constexpr int end = 2 * BAND_EDGE_BINS[NUM_BANDS];
    memset(spectrum + end, 0, (FFT_SIZE - end) * sizeof(float));
    arm_rfft_fast_f32(&rfft, spectrum, fftTimeBuffer, 1);

    // Weighted overlap-add of four Hann windows. Keep the output in float
    // until the voice has added any consonants, echoes or live microphone.
    constexpr float wolaGain = 1.0f / 1.5f;
    for (int i = 0; i < FFT_SIZE; ++i) {
      outputAccumulator[i] += fftTimeBuffer[i] * window[i] * wolaGain;
    }
    for (int i = 0; i < HOP_SIZE; ++i) {
      outputFifo[outputFifoHead] = outputAccumulator[i];
      outputFifoHead = (outputFifoHead + 1U) & (OUT_FIFO_SIZE - 1U);
      ++outputFifoCount;
    }

    memmove(outputAccumulator, outputAccumulator + HOP_SIZE,
            (FFT_SIZE - HOP_SIZE) * sizeof(float));
    memset(outputAccumulator + FFT_SIZE - HOP_SIZE, 0, HOP_SIZE * sizeof(float));
  }

  arm_rfft_fast_instance_f32 rfft;
  float window[FFT_SIZE];
  float modulatorHistory[FFT_SIZE];
  float carrierHistory[FFT_SIZE];
  float fftTimeBuffer[FFT_SIZE]{};
  float spectrum[FFT_SIZE]{};
  float bandEnvelope[NUM_BANDS];
  float outputAccumulator[FFT_SIZE];
  float outputFifo[OUT_FIFO_SIZE]{};
  unsigned int outputFifoHead;
  unsigned int outputFifoTail;
  unsigned int outputFifoCount;
  int inputFill;
  uint32_t noiseState;
  float attackCoefficient;
  float releaseCoefficient;
  float gatePower;
};

} // namespace voicechanger

#endif
