#pragma once

#include "VoiceControl.h"

namespace voicechanger {

// Latching switch to ground, open for the selected voice.
class VoiceSwitch {
public:
  explicit VoiceSwitch(bool enabled) : stable_(enabled), reading_(enabled) {}

  bool update(bool enabled, uint32_t nowMs)
  {
    if (enabled != reading_) {
      reading_ = enabled;
      changedAt_ = nowMs;
    } else if (nowMs - changedAt_ >= 20) {
      stable_ = reading_;
    }
    return stable_;
  }

private:
  bool stable_;
  bool reading_;
  uint32_t changedAt_ = 0;
};

template <class Engine>
class StockVoice : public AudioStream {
public:
  explicit StockVoice(Engine &engine, OffMode mode = OffMode::Bypass)
    : AudioStream(1, input_), control(engine, mode)
  {
  }

  void update() override
  {
    audio_block_t *block = receiveWritable(0);
    if (!block) {
      return;
    }
    control.processBlock(block->data);
    transmit(block);
    release(block);
  }

  VoiceControl<Engine> control;

private:
  audio_block_t *input_[1]{};
};

} // namespace voicechanger
