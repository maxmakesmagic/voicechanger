# Development

Run the commands from the repository root. The desktop build uses CMake,
a C++17 compiler and Python 3.9 or later.

## Native tests

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

To run AddressSanitizer and UBSan as CI does, add
`-DVOICECHANGER_ENABLE_SANITIZERS=ON` to the first command.

The [tests](../tests/) drive the production effects through
`AudioStream::update()`. The [host implementations](../tests/support/)
provide the Teensy audio block API and CMSIS DSP functions.

| Test | Coverage |
|---|---|
| [Common library](../tests/test_common.cpp) | PCM16 conversion limits, nonfinite inputs, Audio Shield setup, timing and order of usage reports |
| [Pitch shifter](../tests/test_pitch_shift.cpp) | FFT packing and scaling, interpolation, latency, unity gain above 60 dB signal-to-noise ratio, pitch accuracy, alias suppression and reset |
| [Chorus](../tests/test_chorus.cpp) | Delay interpolation and wraparound, impulse response, stereo modulation, clipping, bypass and allocation failure |
| [Vocoder](../tests/test_vocoder.cpp) | Band isolation, envelope timing, input gate, deterministic carrier and noise, reset and audio block ownership |
| [Voice controls](../tests/test_voice_control.cpp) | Switch debounce, bypass, mute and cancellation of delayed sounds |
| [Stock voices](../tests/test_voices.py) | Manifest validation, preview audio and matching firmware for each board |
| [Audio examples](../ci/check-audio-examples.py) | WAV format, duration, channels and sample differences from the committed files |

See [audio examples](audio/README.md) for the source recording, effect
settings and commands to regenerate the WAV files.

## Python tools

The [voicechanger package](../voicechanger/) uses the standard library.
Run the modules from the repository root. CMake sets this directory
automatically, even when you build elsewhere.

- [`voicechanger.presets`](../voicechanger/presets.py) validates the manifests
  and generates `VoicePresets.h` for the renderer.
- [`voicechanger.firmware`](../voicechanger/firmware.py) compiles the selected
  presets and records each image's checksum and memory use.
- [`voicechanger.catalogue`](../voicechanger/catalogue.py) pairs the previews
  with both boards' firmware and builds the site.

See [Stock voices](voices.md) for the build commands. Use uv to run
the same versions of Ruff and ty as CI. The [lockfile](../uv.lock)
records both versions.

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

To compile one sketch, follow the [standalone effects guide](effects.md).
To compile every top-level sketch, run the command for your board.

```sh
bash ci/compile-arduino-sketches.sh \
  teensy:avr:teensy40:usb=serial,speed=600,opt=o2std,keys=en-us

bash ci/compile-arduino-sketches.sh \
  teensy:avr:teensy41:usb=serial,speed=600,opt=o2std,keys=en-us
```

The [build script](../ci/compile-arduino-sketches.sh) finds sketches named
`<folder>/<folder>.ino` and supplies the local `VoiceChangerCommon` library.
It compares FLASH, RAM1 and RAM2 use with the
[limits for each board and sketch](../ci/arduino-size-budgets.json).
A missing or exceeded limit fails the build. The job summary shows the
measured size and remaining space. Each budget uses the fully qualified
board name, so measure a new baseline if you change the USB or optimization
options.

## Benchmarks

The [benchmarks](../benchmarks/) measure the production `update()` methods.
Keep the computer, compiler, flags and workload the same when comparing
revisions.

```sh
cmake -S . -B build/benchmark \
  -DBUILD_TESTING=OFF \
  -DVOICECHANGER_BUILD_BENCHMARKS=ON \
  -DVOICECHANGER_ENABLE_SANITIZERS=OFF \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG"
cmake --build build/benchmark --target stock_voice_benchmark pitch_shift_benchmark --parallel
./build/benchmark/stock_voice_benchmark docs/audio/source.wav
./build/benchmark/pitch_shift_benchmark
```

### Stock voices

The stock benchmark reads the same presets as the renderer. To measure
only some voices, append their IDs after the WAV path, for example
`foundry choir`. The input must be a nonempty mono 44.1 kHz PCM16 WAV.
The benchmark adds two seconds of silence for replies and held notes.
It runs one warm-up and five timed passes. Each pass must produce the
same samples and release every audio block.

Each 128-sample block contributes its median time across the five passes.
The table shows the mean and 99th percentile of those times in microseconds.
Separate means for odd and even blocks show the extra work of the spectral
transform on every second block. Use these numbers to compare host builds.

### Pitch shift

The pitch shifter processes the same broadband input on each run.
For pitch ratios `0.8`, `1.0` and `1.25`, each trial measures the mean
time per frame. The report gives the median, median absolute deviation,
minimum and 95th percentile across trials. The throughput factor measures
average speed on the host. CI saves the report and the raw results.
Shared runner load varies, so CI enforces no timing threshold.

To measure CPU use on a Teensy, keep the board, core, build options,
pitch ratio, audio graph and input the same. Discard the first two seconds.
Collect at least 30 `Pitch CPU` peak reports per revision and compare the
median, 95th percentile and maximum. If a revision predates the per-effect
CPU report, use the same instrumented sketch and change only the DSP code.

## GitHub Pages

The [workflow](../.github/workflows/ci.yml) runs on pull requests and
pushes to `main`. The `Success` job requires the Python checks, native
tests, benchmark, both board builds and the voice catalogue. After a
successful run on `main`, the workflow publishes `build/site/`. Set the
Pages source to GitHub Actions in the repository settings.
