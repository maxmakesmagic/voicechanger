#pragma once

#include <stdint.h>

namespace voicechanger {

/**
 * Use this processor to hear the microphone without an effect or delay.
 * It accepts the same blocks as a voice, so the recovery sketch can use
 * the usual audio connections and switch.
 */
struct PassThrough {
  static constexpr unsigned int latencySamples = 0;
  void processBlock(int16_t *) {}
  void reset() {}
};

} // namespace voicechanger
