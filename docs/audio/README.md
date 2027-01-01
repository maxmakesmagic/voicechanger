# Audio example provenance

All five WAV files use the same [20-second voice recording](source.wav?raw=1).
They contain uncompressed 16-bit PCM audio at 44.1 kHz.

## Source recording

Max ([@maxmakesmagic](https://github.com/maxmakesmagic)) recorded the narration
for the Aetherdrift edition of *Weird Things You Can Do in Magic: The Gathering*.
The mono clip combines the two opening takes with the voiceover about
Radiant Lotus.

Each take uses a fixed gain to match the loudness of the other takes.
The cuts use 10 ms fades during pauses. The clip keeps the original speed
and contains no music.

## Processed examples

`tools/render-audio-examples.sh` regenerates the examples with the
[voice manifests](../../voices/) and the same C++ processors as the board.
The renderer keeps the original output levels.

| File | Processing | Channels |
|---|---|---:|
| [source.wav](source.wav?raw=1) | Original recording | 1 |
| [pitch-up-1.25.wav](pitch-up-1.25.wav?raw=1) | Pitch ratio 1.25 | 1 |
| [pitch-down-0.80.wav](pitch-down-0.80.wav?raw=1) | Pitch ratio 0.80 | 1 |
| [chorus.wav](chorus.wav?raw=1) | 18 ms delay, 8 ms depth, 0.8 Hz, 60% wet | 2 |
| [vocoder.wav](vocoder.wav?raw=1) | 110 Hz carrier, 2 ms attack, 35 ms release, 25% noise mix, -60 dBFS gate | 1 |

The vocoder's input gate prevents the source recording's low-level noise floor
from holding the synthetic carrier open between spoken phrases.
The [vocoder preset](../../voices/vocoder/voice.json5) mixes noise into the
carrier to keep consonants clear.

The renderer reads mono 44.1 kHz PCM16 WAV files in 128-sample blocks.
It removes the pitch shifter's processing latency from the output.
The source WAV and all rendering code are in the repository, so you can
regenerate the examples offline.

The host renderer links the production DSP sources to the tested portable
CMSIS implementations in `tests/support/`. Cortex-M7 floating-point rounding
can differ from these renders by a few least-significant bits.

Build and regenerate them with:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target audio_example_renderer --parallel
tools/render-audio-examples.sh build/audio_example_renderer
```

CI regenerates the examples and checks their format, duration, channels, and
PCM samples against the committed files. A substantive DSP change therefore
requires intentionally rerendering these artifacts.
