#pragma once

#include "PartitionedFilter.h"
#include "PreverbLayers.h"
#include "PreverbTables.h"

namespace voicechanger {
namespace preverb {

// Keep the dry path and EQ at 44.1 kHz. Only the diffuse sound passes
// through these two linear-phase rate converters.
class RoomRate {
public:
  static constexpr unsigned factor = 4;
  static constexpr unsigned step = AUDIO_BLOCK_SAMPLES / factor;
  static constexpr unsigned delay = 128;
  static_assert(sizeof(lowpass) / sizeof(float) == delay + 1);

  void down(const float *input, float *out)
  {
    memcpy(mic_ + delay, input, AUDIO_BLOCK_SAMPLES * sizeof(float));
    for (unsigned i = 0; i < step; ++i) {
      const float *x = mic_ + i * factor;
      float sum = 0;
      for (unsigned j = 0; j <= delay; ++j) {
        sum += x[delay - j] * lowpass[j];
      }
      out[i] = sum;
    }
    memmove(mic_, mic_ + AUDIO_BLOCK_SAMPLES, delay * sizeof(float));
  }

  void up(unsigned c, const float *input, float *out)
  {
    constexpr unsigned past = delay / factor;
    float *history = wet_[c];
    memcpy(history + past, input, step * sizeof(float));
    for (unsigned i = 0; i < step; ++i) {
      for (unsigned phase = 0; phase < factor; ++phase) {
        float sum = 0;
        for (unsigned j = phase; j <= delay; j += factor) {
          sum += history[past + i - j / factor] * lowpass[j];
        }
        out[factor * i + phase] = sum * factor;
      }
    }
    memmove(history, history + step, past * sizeof(float));
  }

private:
  float mic_[delay + AUDIO_BLOCK_SAMPLES]{};
  float wet_[2][delay / factor + step]{};
};

struct Storage {
  FilterStorage<eqParts, 1> lead;
  FilterStorage<roomParts, 2> room;
};

#ifdef __IMXRT1062__
// The firmware runs one voice. Keep its large FFT buffers in RAM2.
static Storage storage DMAMEM;
#endif

} // namespace preverb

/**
 * Delay the main voice by 600 ms relative to the start of the stereo
 * reverb. This makes the room swell audible before each spoken word.
 */
class Preverb {
  using RoomRate = preverb::RoomRate;
  static constexpr unsigned block = AUDIO_BLOCK_SAMPLES;
  using Lead = preverb::PartitionedFilter<preverb::eqParts, 1, block>;
  // Start with two silent sub-blocks already in the room buffer. This
  // keeps its forward FFT off the callback with the lead's forward FFT.
  using Room = preverb::PartitionedFilter<preverb::roomParts, 2, RoomRate::step, 2>;
  static constexpr unsigned roomDelay = Room::delay * RoomRate::factor + RoomRate::delay;
  static constexpr unsigned hold = roomDelay + preverb::front - (Lead::delay + preverb::eqCenter);
  static_assert(roomDelay + preverb::front > Lead::delay + preverb::eqCenter);
  static_assert(AUDIO_SAMPLE_RATE_EXACT == 44100 && block == 128);

public:
  static constexpr bool stereo = true;
  // VoiceControl uses latencySamples to decide when to fade out bypass.
  // It must let the early room through, before the main words arrive.
  static constexpr unsigned latencySamples = preverb::Layers::latencySamples + roomDelay;
  static constexpr unsigned mainSamples = latencySamples + preverb::front;

  Preverb(float bassGain, float drySend, float outputGain)
    : voice_(bassGain, drySend),
      lead_(storage_.lead, preverb::eqKernels, preverb::eqScales),
      room_(storage_.room, preverb::roomKernels, preverb::roomScales),
      outputGain_(outputGain)
  {
    voice_.reset();
  }

  // Each filter holds a reference to its own history.
  Preverb(const Preverb &) = delete;
  Preverb &operator=(const Preverb &) = delete;

  void reset()
  {
    voice_.reset();
    lead_.reset();
    room_.reset();
    rate_ = {};
    head_ = 0;
    memset(line_, 0, sizeof(line_));
  }

  void processBlock(int16_t *left, int16_t *right)
  {
    float body[block], send[block], eq[1][block];
    voice_.process(left, body, send);
    lead_.process(body, eq);
    float down[RoomRate::step], wet[2][RoomRate::step];
    rate_.down(send, down);
    room_.process(down, wet);
    rate_.up(0, wet[0], body);
    rate_.up(1, wet[1], send);
    for (unsigned i = 0; i < block; ++i) {
      const float main = line_[head_];
      line_[head_] = eq[0][i];
      if (++head_ == hold) {
        head_ = 0;
      }
      // When the right channel has no block, advance both histories and
      // keep the microphone intact for VoiceStream's dry fallback.
      if (right) {
        left[i] = limitMix(outputGain_ * (main + body[i]));
        right[i] = limitMix(outputGain_ * (main + send[i]));
      }
    }
  }

private:
#ifdef __IMXRT1062__
  preverb::Storage &storage_ = preverb::storage;
#else
  preverb::Storage storage_;
#endif
  preverb::Layers voice_;
  Lead lead_;
  Room room_;
  RoomRate rate_;
  const float outputGain_;
  unsigned head_ = 0;
  float line_[hold]{};
};

} // namespace voicechanger
