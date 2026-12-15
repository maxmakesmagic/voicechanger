#pragma once

#include <stdint.h>

namespace voicechanger {

struct PassThrough {
  static constexpr unsigned int latencySamples = 0;
  void processBlock(int16_t *) {}
  void reset() {}
};

} // namespace voicechanger
