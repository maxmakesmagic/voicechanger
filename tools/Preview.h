#pragma once

#include "PitchShiftFFT.h"
#include "StereoChorus.h"
#include "Vocoder.h"
#include "VoiceControl.h"
#include "VoicePipeline.h"

#include <type_traits>

namespace voicechanger {

/**
 * Keep the browser and desktop previews in sync. Skip the standalone
 * pitch shifter's startup delay. The four original examples end with
 * the input. Other voices get at least two seconds to fade or reply.
 */
template <class Engine>
struct Preview {
  static constexpr unsigned channels = isStereo<Engine> ? 2 : 1;
  static constexpr bool pitch = std::is_same_v<Engine, PitchShiftProcessor>;
  static constexpr unsigned trim = pitch ? Engine::latencySamples : 0;
  static constexpr bool keepTail = !pitch && !std::is_same_v<Engine, ClassicVocoder>
                                         && !std::is_same_v<Engine, StereoChorus>;
  static constexpr unsigned tail = keepTail ? 2 * static_cast<unsigned>(AUDIO_SAMPLE_RATE_EXACT) : 0;
  static_assert(trim % AUDIO_BLOCK_SAMPLES == 0);
};

} // namespace voicechanger
