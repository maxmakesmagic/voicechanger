#include "Preview.h"
{% for header in headers %}
#include "{{ header }}"
{% endfor %}

namespace {

// JavaScript writes one block of microphone samples into the first channel.
// process() replaces them in place and writes the second channel for stereo.
static_assert(AUDIO_BLOCK_SAMPLES == 128 && AUDIO_SAMPLE_RATE_EXACT == 44100);
int16_t samples[2][AUDIO_BLOCK_SAMPLES];

struct Voice {
  void (*process)();
  unsigned channels, trim, tail;
  bool sustains;
};

Voice selected;

template <auto &engine>
Voice start()
{
  using Engine = std::remove_reference_t<decltype(engine)>;
  using Preview = voicechanger::Preview<Engine>;
  engine.reset();
  return {
    [] {
      if constexpr (voicechanger::isStereo<Engine>) {
        engine.processBlock(samples[0], samples[1]);
      } else {
        engine.processBlock(samples[0]);
      }
    },
    Preview::channels, Preview::trim, Preview::tail, voicechanger::sustains<Engine>
  };
}

} // namespace

extern "C" {

int16_t *reset(unsigned index)
{
  switch (index) {
{% for voice in voices %}
  case {{ loop.index0 }}: {
    static auto engine = {{ voice.expression }};
    selected = start<engine>();
    break;
  }
{% endfor %}
  default:
    __builtin_trap();
  }
  return samples[0];
}

void process() { selected.process(); }
unsigned channels() { return selected.channels; }
unsigned trim() { return selected.trim; }
unsigned tail() { return selected.tail; }
bool sustains() { return selected.sustains; }

}
