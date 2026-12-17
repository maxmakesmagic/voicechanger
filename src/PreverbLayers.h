#pragma once

#include "DelayEffects.h"
#include "PitchShiftFFT.h"
#include "SpeechAnalysis.h"
#include "ToneEffects.h"
#include "VoiceEffects.h"
#include "VoicePipeline.h"

namespace voicechanger::preverb {

// Build two synchronized signals in PCM16 units. The room gets a little
// unprocessed speech so the swell carries some of the original consonants.
class Layers {
public:
  static constexpr unsigned latencySamples = PitchShiftProcessor::latencySamples;
  Layers(float bassGain, float drySend) : bassGain_(bassGain), drySend_(drySend) {}

  void reset()
  {
    analysis_.reset();
    lead_.reset();
    clip_.reset();
    leadEcho_.reset();
    octave_.reset();
    octaveEcho_.reset();
    grainBand_.reset();
    grains_.reset();
    grainEcho_.reset();
    doublePitch_.reset();
    doubleEcho_.reset();
    lowPitch_.reset();
    lowBand_.reset();
    lowCompressor_.reset();
    lowEcho_.reset();
    head_ = 0;
    primed_ = 0;
    memset(microphone_, 0, sizeof(microphone_));
  }

  void process(const int16_t *mic, float *main, float *room)
  {
    int16_t *aligned = microphone_[head_];
    const int16_t *previous = microphone_[head_ ? head_ - 1 : blocks - 1];

    // The higher double has no direct tap. Run its FFT one block late and
    // shorten both echo taps by that exact amount. The pitch processors now
    // alternate 256-sample hops without changing any audible sample.
    int16_t shifted[block];
    if (primed_) {
      memcpy(shifted, previous, sizeof(shifted));
      doublePitch_.processBlock(shifted);
    } else {
      memset(shifted, 0, sizeof(shifted));
    }
    for (unsigned i = 0; i < block; ++i) {
      main[i] = shifted[i];
    }
    doubleEcho_.process(main, {});

    // Limit the lower layer separately before adding it to the mix.
    memcpy(shifted, mic, sizeof(shifted));
    lowPitch_.processBlock(shifted);
    for (unsigned i = 0; i < block; ++i) {
      room[i] = shifted[i];
    }
    lowBand_.process(room, {});
    lowCompressor_.process(room, {});
    lowEcho_.process(room, {});

    if (primed_ == blocks) {
      // Delay the microphone before the unshifted paths. Start their state
      // on sample zero so the grains start at the same point after each reset.
      const auto speech = analysis_.analyze(aligned);
      float lead[block], sub[block], grain[block];
      for (unsigned i = 0; i < block; ++i) {
        lead[i] = sub[i] = grain[i] = aligned[i];
      }
      lead_.process(lead, speech);
      clip_.process(lead, speech);
      leadEcho_.process(lead, speech);
      octave_.process(sub, speech);
      octaveEcho_.process(sub, speech);
      grainBand_.process(grain, speech);
      grains_.process(grain, speech);
      grainEcho_.process(grain, speech);
      for (unsigned i = 0; i < block; ++i) {
        // Preserve VoicePipeline's summation order and separate integer limiters.
        const int16_t live = limitMix(0.88f * lead[i] + 0.3481f * sub[i]
                                      + 0.2641f * grain[i] + 0.299f * main[i]);
        const int16_t bass = limitMix(room[i]);
        main[i] = live + bassGain_ * bass;
        room[i] = (1.0f - drySend_) * main[i] + drySend_ * dryLevel * aligned[i];
      }
    } else {
      ++primed_;
      memset(main, 0, block * sizeof(float));
      memset(room, 0, block * sizeof(float));
    }

    memcpy(aligned, mic, sizeof(microphone_[0]));
    if (++head_ == blocks) {
      head_ = 0;
    }
  }

private:
  static constexpr unsigned block = AUDIO_BLOCK_SAMPLES;
  static constexpr unsigned blocks = latencySamples / block;
  static constexpr float staggerMs = block * 1000.0f / AUDIO_SAMPLE_RATE_EXACT;
  static_assert(block == 128 && blocks == 7 && blocks * block == latencySamples);
  static_assert(PitchShiftProcessor::HOP_SIZE == 2 * block);
  static_assert(effects::delaySamples(10 - staggerMs) + block ==
                effects::delaySamples(10));
  static_assert(effects::delaySamples(194.24f - staggerMs) + block ==
                effects::delaySamples(194.24f));

  // Match the dry microphone level to the typical RMS of the mixed voice.
  static constexpr float dryLevel = 0.86596156f;
  const float bassGain_, drySend_;
  unsigned head_ = 0, primed_ = 0;
  int16_t microphone_[blocks][block]{};
  SpeechAnalysis<true> analysis_;
  Compressor lead_{-17, 3};
  SoftClip clip_{1.65f};
  MultiTapDelay<369> leadEcho_{{184.24f, 368.48f}, {0.22f, 0.11f}, 1};
  Harmonic octave_{0.5f};
  MultiTapDelay<369> octaveEcho_{{184.24f, 368.48f}, {0.17f, 0.085f}, 1};
  BandPass grainBand_{185, 3100};
  Granular grains_{45, 92, 1};
  MultiTapDelay<364> grainEcho_{{180, 364}, {0.84f, 0.52f}, 0.46f};
  PitchShiftProcessor doublePitch_{0.8408964f}; // Down 3 semitones
  MultiTapDelay<192> doubleEcho_{{10 - staggerMs, 194.24f - staggerMs},
                                {1, 0.45f}, 0};
  PitchShiftProcessor lowPitch_{0.4719372f}; // Down 13 semitones
  BandPass lowBand_{41, 3300};
  Compressor lowCompressor_{-18, 3};
  MultiTapDelay<187> lowEcho_{{48, 187}, {0.25f, 0.25f}, 1};
};

} // namespace voicechanger::preverb
