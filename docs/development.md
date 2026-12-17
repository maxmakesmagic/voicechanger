# Development

Run the commands from the repository root. The desktop build uses CMake,
a C++17 compiler and [uv](#python-tools).

## Native tests

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

To run AddressSanitizer and UBSan as CI does, add
`-DVOICECHANGER_ENABLE_SANITIZERS=ON` to the first command.
To run just the C++ tests that need no generated presets, add
`-DVOICECHANGER_BUILD_AUDIO_RENDERER=OFF`. This build works without uv or Python.

The [tests](../tests/) drive the production effects through
`AudioStream::update()`. The [host implementations](../tests/support/)
provide the Teensy audio block API and CMSIS DSP functions.

| Test | Coverage |
|---|---|
| [Common library](../tests/test_common.cpp) | PCM16 conversion limits, nonfinite inputs, Audio Shield setup, timing and order of usage reports |
| [Pitch shifter](../tests/test_pitch_shift.cpp) | FFT packing and scaling, interpolation, latency, unity gain above 60 dB signal-to-noise ratio, pitch accuracy, alias suppression and reset |
| [Chorus](../tests/test_chorus.cpp) | Delay interpolation and wraparound, impulse response, stereo modulation, clipping, bypass and allocation failure |
| [Preverb](../tests/test_preverb.cpp) | Stereo convolution, timing of the swell and main voice, decay, reset and recovery after a missing audio block |
| [Vocoder](../tests/test_vocoder.cpp) | Band isolation, envelope timing, input gate, deterministic carrier and noise, reset and audio block ownership |
| [Voice controls](../tests/test_voice_control.cpp) | Switch debounce, bypass, mute and cancellation of delayed sounds |
| [Microphone gate](../tests/test_microphone_gate.cpp) | Hum rejection, gain changes, switch reset and stereo fallback |
| [Speech analysis](../tests/test_speech_analysis.cpp) | Activity, pauses, stress, pitch estimates and reset |
| [Voice effects](../tests/test_voice_effects.cpp) | Filters, oscillators and sounds that respond to speech |
| [Voice pipeline](../tests/test_voice_pipeline.cpp) | Stage order, shared events, alignment with a spectral layer, peak levels and bypass |
| [Pitch effects](../tests/test_pitch_effects.cpp) | Formant movement, harmony, pitch rounding and equivalence between the processor and a pitch layer |
| [Tone filters](../tests/test_tone_effects.cpp) | Changes in level, frequency response, noise and distortion |
| [Delay effects](../tests/test_delay_effects.cpp) | Tap timing, flanging, grains, convolution and frequency shift |
| [Spectral effects](../tests/test_spectral_effects.cpp) | Sustained vowels, spread, inversion and delayed bands |
| [Stock audio](../tests/test_stock_audio.cpp) | Ring modulation, chord frequencies, whisper and flutter, replies over noise, decay after music and claps, and dropouts |
| [Stock voices](../tests/test_voices.py) | Manifest validation, preview audio and matching firmware for each board |
| [Layered voices](../tests/test_pipeline.py) | Layer and stage limits, speech triggers and generated C++ |
| [Audio examples](../ci/check-audio-examples.py) | WAV format, duration, channels and sample differences from the committed files |

See [audio examples](audio/README.md) for the source recording, effect
settings and commands to regenerate the WAV files.

The stock audio tests use generated signals and measure the output of the
six original presets. For a longer run, use a Release build and pass
`--soak` to stream ten minutes of continuous input per voice.

```sh
cmake -S . -B build/soak -DCMAKE_BUILD_TYPE=Release
cmake --build build/soak --target stock_audio_tests --parallel
build/soak/stock_audio_tests --soak
```

## Python tools

Install [uv](https://docs.astral.sh/uv/getting-started/installation/).
The [voicechanger package](../voicechanger/) uses Python 3.9 or later.
It reads voice manifests with `json5` and validates them with Pydantic 2.
CMake uses `uv run --locked` from
the repository root to generate the presets and run the Python tests.
uv selects a compatible Python and installs the dependencies from
[`uv.lock`](../uv.lock) into `.venv` on the first run.

- [`voicechanger.presets`](../voicechanger/presets.py) validates the manifests
  and generates `VoicePresets.h` for the renderer. It generates
  `DemoPresets.h` separately from [single-stage examples](../voicechanger/demos.json).
- For builds that include Lich, uv runs the [filter generator](../tools/preverb_tables.py)
  in a separate Python 3.12 environment with NumPy and SciPy. It writes
  `PreverbTables.h` in the build directory. The board reads these filters
  from flash at startup.
- [`voicechanger.firmware`](../voicechanger/firmware.py) compiles the selected
  presets and records each image's checksum and memory use.
- [`voicechanger.catalogue`](../voicechanger/catalogue.py) pairs the previews
  with both boards' firmware. It uses Jinja2 to render both
  [catalogue templates](../voicechanger/templates/).
- [`voicechanger.wasm`](../voicechanger/wasm.py) compiles the same C++
  processors and settings for the browser. The catalogue build uses uv
  to install the pinned Zig compiler in `build/zig`. The native tests
  and firmware builds run without Zig.

After you build the [catalogue](voices.md#build-firmware-and-the-site),
run `node tests/voices.mjs build/site` to compare browser audio with the
desktop WAVs. CI runs this comparison before it publishes the site.
[The player](player.js) sends one mono recording to a [worker](render.js)
in the tab. The worker processes the selected voice first, then prepares
the others so you can switch during playback.

See [Stock voices](voices.md) for the build commands. Use uv to run
the same versions of Ruff and ty as CI.

```sh
uv run --locked ruff check
uv run --locked ruff format --check
uv run --locked ty check --error-on-warning
```

## Arduino toolchain

Install Arduino CLI 1.5.1. Then install the Teensy core.

```sh
arduino-cli core update-index \
  --additional-urls https://www.pjrc.com/teensy/package_teensy_index.json
arduino-cli core install teensy:avr@1.62.0 \
  --additional-urls https://www.pjrc.com/teensy/package_teensy_index.json
```

[Build one voice or all of them](voices.md#build-firmware-and-the-site)
with the [firmware generator](../voicechanger/firmware.py). It combines the
selected processors with the shared audio controls and uses the local
`VoiceChangerCommon` library. Each build compares FLASH, RAM1 and RAM2 use
with the [limits for each board and voice](../ci/arduino-size-budgets.json).
A missing or exceeded limit fails the build. The job summary shows the
measured size and remaining space. Each budget uses the fully qualified
board name, so measure a new baseline if you change the USB or optimization
options.

## Benchmarks

The [benchmarks](../benchmarks/) time the production `update()` methods.
Use the same computer, compiler, flags and input when comparing revisions.

```sh
cmake -S . -B build/benchmark \
  -DBUILD_TESTING=OFF \
  -DVOICECHANGER_BUILD_BENCHMARKS=ON \
  -DVOICECHANGER_ENABLE_SANITIZERS=OFF \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG"
cmake --build build/benchmark --target pitch_shift_benchmark stock_voice_benchmark --parallel
build/benchmark/stock_voice_benchmark docs/audio/source.wav
build/benchmark/stock_voice_benchmark docs/audio/source.wav --demos
build/benchmark/pitch_shift_benchmark
```

### Generated voices

Each block of 128 samples takes 2.90 ms to play at 44.1 kHz. If the
processor takes longer to fill the next block, the listener can hear a
gap. The benchmark counts each block over that deadline as a miss.

The benchmark runs each generated voice with the firmware microphone
gate. The individual effect demos omit the gate. To time one or more
voices, append their IDs after the WAV path. Use a nonempty
mono 44.1 kHz PCM16 file. The benchmark adds two seconds of silence for
replies. It plays one warm-up pass and times five more. Every output
sample on each channel must match the warm-up.

The report gives times in microseconds. The odd and even means show the
extra work on every other block for voices that analyze 256 samples at a
time. The 99th percentile (p99) covers 99% of all measured blocks. Max
includes pauses when the operating system runs another task. To find
repeatable slow blocks, the benchmark also takes the median time at each
position and reports the largest of those medians.

CI saves the report. Desktop times depend on the machine and the
[desktop math routines](../tests/support/). Use the [board measurements](voices.md#controls-and-hardware-tests)
to assess the full audio system against the 70% peak CPU target.

### Pitch shift

The pitch benchmark uses the same broadband signal on each run.
For pitch ratios `0.8`, `1.0` and `1.25`, each trial measures the mean
time per frame. The report gives the median, median absolute deviation,
minimum and 95th percentile across trials. The throughput factor measures
average speed on the host. CI saves the report and the raw results.
Shared runner load varies, so CI enforces no timing threshold.

Use `--path voice` (the default) for the generated pitch voice with its
on/off control. Use `--path layer` for the same control around a pipeline
with one pitch layer at full volume. Compare the output checksums for each
ratio before you compare times. Alternate the order of runs to reduce the
effect of changes in CPU speed.

To see how much work the pipeline adds, compare the two `VoiceStream`
implementations of `update()` in the compiled benchmark.

```sh
objdump -dC build/benchmark/pitch_shift_benchmark > build/benchmark/pitch.asm
```

The pitch processor calls `processFrame()` every other block. Both paths
use that same function. For one engine at full volume, the pipeline can
use the original block and test each sample against the peak limit as an
integer. Only peaks beyond ±24,000 need the floating-point calculation.
Extra stages or layers use the general mixer. For the board instructions,
open `build/arduino/<board>/objects/firmware.ino.lst` after you build the
voice. The next build for that board replaces the listing.

To measure CPU use on a Teensy, keep the board, core, build options,
pitch ratio, audio graph and input the same. Discard the first two seconds.
Collect at least 30 peak CPU reports per revision for the selected voice.
Compare the median, 95th percentile and maximum. The pitch processor
does more work on alternate blocks, so a single reading can miss the peak.

## GitHub Pages

The [workflow](../.github/workflows/ci.yml) runs on pull requests and
pushes to `main`. The `Success` job requires the Python checks, native
tests, benchmark, both board builds and the voice catalogue. After a
successful run on `main`, the workflow publishes `build/site/`. Set the
Pages source to GitHub Actions in the repository settings.
