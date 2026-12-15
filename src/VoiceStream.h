#pragma once

#include "VoiceControl.h"

namespace voicechanger {

/**
 * Ignore brief changes in the switch contacts. Pass the initial on/off
 * reading to the constructor. In loop(), call update() with the latest
 * reading and millis(). The result changes after 20 ms of stable input.
 */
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

/**
 * Connect the microphone to input 0. For a mono voice, wire output 0 to
 * both speakers. A stereo voice uses output 0 for left and 1 for right.
 * If AudioMemory runs short, both outputs share the microphone block.
 *
 * Keep the engine alive as long as the stream. In loop(), call
 * control.setEnabled() with the stable switch reading.
 */
template <class Engine>
class VoiceStream : public AudioStream {
public:
  explicit VoiceStream(Engine &engine, OffMode mode = OffMode::Bypass)
    : AudioStream(1, input_), control(engine, mode)
  {
  }

  void update() override
  {
    audio_block_t *left = receiveWritable(0);
    if (!left) {
      return;
    }
    if constexpr (isStereo<Engine>) {
      audio_block_t *right = allocate();
      control.processBlock(left->data, right ? right->data : nullptr);
      transmit(left, 0);
      transmit(right ? right : left, 1);
      if (right) {
        release(right);
      }
    } else {
      control.processBlock(left->data);
      transmit(left);
    }
    release(left);
  }

  VoiceControl<Engine> control;

private:
  audio_block_t *input_[1]{};
};

} // namespace voicechanger
