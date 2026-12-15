#pragma once

#include "SpeechAnalysis.h"

#include <VoiceChangerAudioSample.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <tuple>
#include <type_traits>
#include <utility>

namespace voicechanger {

// A frozen vowel can keep playing until the wearer switches the effect off.
// Propagate that choice so the desktop renderer can end the preview cleanly.
template <class T, class = void>
inline constexpr bool sustains = false;

template <class T>
inline constexpr bool sustains<T, std::void_t<decltype(T::sustains)>> = T::sustains;

/**
 * Use a complete processor as the first stage of a layer. For example,
 * EngineStage{Metallic{preset}} lets you follow the metallic voice with
 * another effect. The stage owns its processor and resets it with the layer.
 *
 * A processor on its own uses the microphone block directly. With more
 * stages or layers, it reads a private copy and converts the result to
 * floating point for the next stage or the final mix.
 */
template <class Engine>
class EngineStage {
public:
  static constexpr bool sustains = voicechanger::sustains<Engine>;
  static constexpr bool needsSpeech = false;
  static constexpr bool needsPitch = false;
  static constexpr unsigned latencySamples = Engine::latencySamples;

  explicit EngineStage(Engine engine) : engine_(std::move(engine)) {}

  void reset() { engine_.reset(); }

  void processInPlace(int16_t *samples) { engine_.processBlock(samples); }

  void process(const int16_t *input, float *samples)
  {
    int16_t pcm[AUDIO_BLOCK_SAMPLES];
    std::copy_n(input, AUDIO_BLOCK_SAMPLES, pcm);
    processInPlace(pcm);
    std::copy_n(pcm, AUDIO_BLOCK_SAMPLES, samples);
  }

private:
  Engine engine_;
};

inline constexpr int mixThreshold = 24000;

inline int16_t limitMix(float sample)
{
  // Leave ordinary levels alone. Round off peaks toward ±32000.
  const float excess = fabsf(sample) - mixThreshold;
  if (excess > 0) {
    sample = copysignf(mixThreshold + excess / (1.0f + excess / 8000.0f), sample);
  }
  return saturatingFloatToInt16(sample);
}

/**
 * Run effects in order on the microphone input.
 * Layer{0.35f, RingMod{74}, Resonance{97, 0.6f}} gives the voice a buzz,
 * feeds that buzz into a short echo, then adds the result to the mix at
 * 35 percent of its amplitude. A gain of 1 keeps the original level.
 *
 * A stage such as Spark generates a new sound and overwrites its input.
 * Put it first so it cannot erase earlier effects.
 */
template <class... Stages>
class Layer {
  static_assert(sizeof...(Stages) > 0, "Each layer needs a stage");

public:
  static constexpr bool sustains = (voicechanger::sustains<Stages> || ...);
  static constexpr bool needsPitch = (Stages::needsPitch || ...);
  static constexpr bool needsSpeech = needsPitch || (Stages::needsSpeech || ...);
  static constexpr unsigned latencySamples = (Stages::latencySamples + ...);

  Layer(float gain, Stages... stages) : gain_(gain), stages_(std::move(stages)...) {}

  void reset()
  {
    std::apply([](auto &...stage) { (stage.reset(), ...); }, stages_);
  }

  // Only a single engine with no following stages owns its input block.
  // Keep the same peak limiting as a mix, even at unit gain.
  void processInPlace(int16_t *samples)
  {
    static_assert(sizeof...(Stages) == 1, "A chain needs a floating-point mix");
    std::get<0>(stages_).processInPlace(samples);
    if (gain_ == 1.0f) {
      for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
        if (samples[i] < -mixThreshold || samples[i] > mixThreshold) {
          samples[i] = limitMix(samples[i]);
        }
      }
    } else {
      for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
        samples[i] = limitMix(gain_ * samples[i]);
      }
    }
  }

  void mix(const int16_t *input, const SpeechFrame &speech, float *sum)
  {
    float samples[AUDIO_BLOCK_SAMPLES];
    std::apply([&](auto &first, auto &...rest) {
      start(first, input, samples, speech);
      (rest.process(samples, speech), ...);
    }, stages_);
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      sum[i] += gain_ * samples[i];
    }
  }

private:
  template <class Stage>
  static void start(Stage &stage, const int16_t *input, float *samples,
                    const SpeechFrame &speech)
  {
    std::copy_n(input, AUDIO_BLOCK_SAMPLES, samples);
    stage.process(samples, speech);
  }

  template <class Engine>
  static void start(EngineStage<Engine> &stage, const int16_t *input,
                    float *samples, const SpeechFrame &)
  {
    stage.process(input, samples);
  }

  float gain_;
  std::tuple<Stages...> stages_;
};

template <class... Layers>
inline constexpr bool singleEngine = false;

template <class Engine>
inline constexpr bool singleEngine<Layer<EngineStage<Engine>>> = true;

/**
 * Mix layers that listen to the same microphone. Use this example to hear
 * the original words with a quieter tone one octave below the speaker.
 *
 * @code
 * using namespace voicechanger;
 * VoicePipeline voice{Layer{0.8f, Dry{}}, Layer{0.3f, Harmonic{0.5f}}};
 * void process(int16_t *samples) { voice.processBlock(samples); }
 * @endcode
 *
 * Include VoiceEffects.h for Dry and Harmonic. Keep one pipeline per
 * stream. Each call replaces 128 mono samples at 44.1 kHz. Call reset()
 * between recordings to clear notes, delays and speech measurements.
 *
 * The pipeline measures speech once per block if any stage needs it.
 * If one layer delays the sound, the pipeline delays the other layers
 * to match it. It then adds the layers and softens the loudest peaks.
 */
template <class... Layers>
class VoicePipeline {
  static_assert(sizeof...(Layers) > 0, "A pipeline needs at least one layer");
  static_assert(((Layers::latencySamples != 0) + ...) <= 1,
                "Only one layer can have processing latency");

public:
  static constexpr bool sustains = (voicechanger::sustains<Layers> || ...);
  static constexpr bool needsSpeech = (Layers::needsSpeech || ...);
  static constexpr bool needsPitch = (Layers::needsPitch || ...);
  static constexpr unsigned latencySamples = (Layers::latencySamples + ...);

  explicit VoicePipeline(Layers... layers) : layers_(std::move(layers)...) {}

  void reset()
  {
    std::apply([](auto &...layer) { (layer.reset(), ...); }, layers_);
    if constexpr (needsSpeech) {
      analysis_.reset();
    }
    delay_.fill(0);
    head_ = 0;
  }

  void processBlock(int16_t *samples)
  {
    if constexpr (singleEngine<Layers...>) {
      std::get<0>(layers_).processInPlace(samples);
      return;
    }

    SpeechFrame speech{};
    if constexpr (needsSpeech) {
      speech = analysis_.analyze(samples);
    }

    float sum[AUDIO_BLOCK_SAMPLES]{};
    mix<false>(samples, speech, sum);
    if constexpr (alignmentSamples > 0) {
      // A lone processor has latency but no other layers to align with it.
      for (auto &sample : sum) {
        std::swap(sample, delay_[head_]);
        if (++head_ == alignmentSamples) {
          head_ = 0;
        }
      }
    }
    if constexpr (latencySamples > 0) {
      mix<true>(samples, speech, sum);
    }
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      samples[i] = limitMix(sum[i]);
    }
  }

private:
  template <bool Delayed>
  void mix(const int16_t *input, const SpeechFrame &speech, float *sum)
  {
    auto add = [&](auto &layer) {
      using L = std::decay_t<decltype(layer)>;
      if constexpr ((L::latencySamples != 0) == Delayed) {
        layer.mix(input, speech, sum);
      }
    };
    std::apply([&](auto &...layer) { (add(layer), ...); }, layers_);
  }

  std::tuple<Layers...> layers_;
  SpeechAnalysis<needsPitch> analysis_;
  static constexpr unsigned alignmentSamples = sizeof...(Layers) > 1 ? latencySamples : 0;
  std::array<float, alignmentSamples> delay_{};
  unsigned head_ = 0;
};

/**
 * Apply a stereo effect to the finished mono mix. For example, use
 * StereoOutput{pipeline, chorus} to hear the layers in both speakers
 * with the delayed copies moving in opposite directions.
 *
 * Pass the microphone samples in left. The output replaces left and
 * fills right. A null right buffer advances both processors but keeps
 * the original input for the audio library's fallback to mono.
 */
template <class Mono, class Stereo>
class StereoOutput {
public:
  static constexpr bool sustains = voicechanger::sustains<Mono>;
  static constexpr bool stereo = true;
  static constexpr unsigned latencySamples = Mono::latencySamples + Stereo::latencySamples;

  StereoOutput(Mono mono, Stereo output)
    : mono_(std::move(mono)), output_(std::move(output)) {}

  void reset()
  {
    mono_.reset();
    output_.reset();
  }

  void processBlock(int16_t *left, int16_t *right)
  {
    if (right) {
      mono_.processBlock(left);
      output_.processBlock(left, right);
    } else {
      int16_t scratch[AUDIO_BLOCK_SAMPLES];
      std::copy_n(left, AUDIO_BLOCK_SAMPLES, scratch);
      mono_.processBlock(scratch);
      output_.processBlock(scratch, nullptr);
    }
  }

private:
  Mono mono_;
  Stereo output_;
};

} // namespace voicechanger
