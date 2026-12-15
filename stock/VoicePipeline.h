#pragma once

#include "SpeechAnalysis.h"

#include <VoiceChangerAudioSample.h>

#include <array>
#include <cmath>
#include <tuple>
#include <utility>

namespace voicechanger {

// Existing processors take signed PCM blocks. Keep that conversion at the
// boundary so new stages can run in floating point until the final mix.
template <class Engine>
class EngineStage {
public:
  static constexpr bool needsSpeech = false;
  static constexpr bool needsPitch = false;
  static constexpr unsigned latencySamples = Engine::latencySamples;

  explicit EngineStage(Engine engine) : engine_(std::move(engine)) {}

  void reset() { engine_.reset(); }

  void process(float *samples, const SpeechFrame &)
  {
    int16_t pcm[AUDIO_BLOCK_SAMPLES];
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      pcm[i] = saturatingFloatToInt16(samples[i]);
    }
    engine_.processBlock(pcm);
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      samples[i] = pcm[i];
    }
  }

private:
  Engine engine_;
};

template <class... Stages>
class Layer {
  static_assert(sizeof...(Stages) > 0, "Each layer needs a stage");

public:
  static constexpr bool needsPitch = (Stages::needsPitch || ...);
  static constexpr bool needsSpeech = needsPitch || (Stages::needsSpeech || ...);
  static constexpr unsigned latencySamples = (Stages::latencySamples + ...);

  Layer(float gain, Stages... stages) : gain_(gain), stages_(std::move(stages)...) {}

  void reset()
  {
    std::apply([](auto &...stage) { (stage.reset(), ...); }, stages_);
  }

  void mix(const int16_t *input, const SpeechFrame &speech, float *sum)
  {
    float samples[AUDIO_BLOCK_SAMPLES];
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      samples[i] = input[i];
    }
    std::apply([&](auto &...stage) { (stage.process(samples, speech), ...); }, stages_);
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      sum[i] += gain_ * samples[i];
    }
  }

private:
  float gain_;
  std::tuple<Stages...> stages_;
};

template <class... Layers>
class VoicePipeline {
  static_assert(sizeof...(Layers) > 0, "A pipeline needs at least one layer");
  static_assert(((Layers::latencySamples != 0) + ...) <= 1,
                "Only one layer can have processing latency");

public:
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
    SpeechFrame speech{};
    if constexpr (needsSpeech) {
      speech = analysis_.analyze(samples);
    }

    float sum[AUDIO_BLOCK_SAMPLES]{};
    mix<false>(samples, speech, sum);
    if constexpr (latencySamples > 0) {
      // Align all direct layers with the spectral output using one delay.
      for (auto &sample : sum) {
        std::swap(sample, delay_[head_]);
        if (++head_ == latencySamples) {
          head_ = 0;
        }
      }
      mix<true>(samples, speech, sum);
    }
    for (int i = 0; i < AUDIO_BLOCK_SAMPLES; ++i) {
      samples[i] = limit(sum[i]);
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

  static int16_t limit(float sample)
  {
    // Leave ordinary levels alone. Round off peaks toward ±32000.
    const float excess = fabsf(sample) - 24000.0f;
    if (excess > 0) {
      sample = copysignf(24000.0f + excess / (1.0f + excess / 8000.0f), sample);
    }
    return saturatingFloatToInt16(sample);
  }

  std::tuple<Layers...> layers_;
  SpeechAnalysis<needsPitch> analysis_;
  std::array<float, latencySamples> delay_{};
  unsigned head_ = 0;
};

} // namespace voicechanger
