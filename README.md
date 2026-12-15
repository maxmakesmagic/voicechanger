# Teensy voice changer

A wearable voice changer for Teensy 4.0 and 4.1 with a PJRC Audio Shield.
Each voice runs offline until you install another one.

[Listen to the voices](https://maxmakesmagic.github.io/voicechanger/voices.html),
download the firmware for your board and follow the
[installation guide](https://maxmakesmagic.github.io/voicechanger/install.html).

## Try Foundry on your computer

With a C++17 compiler, CMake and Python 3.9 or later, run these commands
from the repository root. Play `build/foundry.wav` to hear the result.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target audio_example_renderer --parallel
build/audio_example_renderer voice foundry docs/audio/source.wav build/foundry.wav
```

## Guides

- [Add a voice or build the firmware](docs/voices.md)
- [Configure the pitch shifter, stereo chorus or vocoder](docs/effects.md)
- [Run tests and benchmarks](docs/development.md)
- [Compare the original recording and effects](https://maxmakesmagic.github.io/voicechanger/)
