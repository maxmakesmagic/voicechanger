# Stock voices

A voice is a named set of settings for one audio processor. The same
[manifest](../voices/foundry/voice.json) supplies the desktop preview and the firmware.
Each board image contains one voice. Passthrough is a separate recovery image.

## Try a voice on a computer

[Build the renderer](../README.md#try-foundry-on-your-computer). From the
repository root, list the available presets and render one by its ID.

```sh
build/audio_example_renderer voices
build/audio_example_renderer voice choir docs/audio/source.wav build/choir.wav
```

The input must be a nonempty mono 44.1 kHz PCM16 WAV. The renderer adds at
least two seconds of quiet input so delayed replies and sustained notes can
finish. It waits for 100 ms of silence and stops with an error if the effect
still plays after a minute. For a short comparison, record a phrase followed
by a pause. The catalogue uses the same [CC0 recording](audio/README.md)
for each voice and preserves the output level.

## Build firmware and the site

Install [Arduino CLI and the Teensy core](development.md#arduino-toolchain).
The commands below use [uv](development.md#python-tools) to run the modules.
To compile only Foundry for Teensy 4.0, run the following command.

```sh
uv run --locked -m voicechanger.firmware teensy40 --voice foundry
```

The resulting file is `build/firmware/teensy40/foundry-r1-teensy40.hex`.
The build stages the sketch and selected processor under `build/stock/`.
Edit the source files in [stock/](../stock/) or [vocoder/](../vocoder/).
The next build replaces the staged files.

To build the full catalogue, run the following commands after the desktop
build. Neither board needs to be connected.

```sh
uv run --locked -m voicechanger.firmware teensy40
uv run --locked -m voicechanger.firmware teensy41
uv run --locked -m voicechanger.catalogue build/audio_example_renderer
uv run --locked python -m http.server 8019 --bind 127.0.0.1 --directory build/site
```

Open [Stock voices](http://127.0.0.1:8019/voices.html). The catalogue builder
replaces `build/site/` on success. It rejects missing images, changed firmware
checksums and settings that differ between the manifests, firmware records
and renderer. `voices.json` lists the versions and measured memory use.
`SHA256SUMS` covers only the firmware.

CI compiles each board and measures flash, RAM1 and RAM2. The limits in
[the budget file](../ci/arduino-size-budgets.json) apply to each engine on
each board. Review size increases before raising a limit. The catalogue job
assembles the site. Only a successful build on `main` deploys it.

## Add a preset

Run `check` to list the available IDs. To make a variation of Foundry, give
it a new ID and change the ring frequency.

```sh
uv run --locked -m voicechanger check
uv run --locked -m voicechanger new bell --from foundry --set ringHz=90
cmake --build build --target audio_example_renderer --parallel
build/audio_example_renderer voice bell docs/audio/source.wav build/bell.wav
```

The command creates `voices/bell/voice.json` at revision 1. It derives the
name from the ID and copies the source description unless you supply
`--name` or `--description`. Repeat `--set` for more changes. Quote arrays
such as `--set 'tapSamples=[65,31]'`. You can also edit the file directly.
Run `check` after editing, then rebuild the renderer and listen to the result.
Build both boards and the catalogue before distributing the files.

A parameter change needs no C++ edits. Increase the revision when you change
the sound of an existing voice. A new processing algorithm needs an engine
implementation, manifest validation, tests and size limits for both boards.

### Manifest version 1

Every field in [Foundry](../voices/foundry/voice.json) is required. The
[validator](../voicechanger/presets.py) rejects unknown fields, duplicate keys,
unsupported versions, nonfinite numbers and manifests larger than 16 KiB.
Version 1 accepts no external assets or executable code.

| Field | Accepted values |
|---|---|
| `schema`, `engineVersion` | Integer 1 |
| `id` | 1 to 48 lowercase ASCII letters, digits or hyphens, starting with a letter. The ID must match the directory. `passthrough` is reserved. |
| `name`, `description` | Nonempty text |
| `revision` | Integer from 1 to 65535 |
| `engine` | `metallic`, `choir`, `wraith`, `swarm`, `haunting` or `oracle` |
| `parameters` | The exact fields for the selected engine, as listed below |

| Engine | Parameter | Range |
|---|---|---|
| Metallic | `ringHz` | 1 to 20000 Hz |
| Metallic | `tapSamples` | Two integer delays, each 1 to 128 samples |
| Metallic | `feedback` | Two gains. Their absolute values must sum to less than 1 at single precision. |
| All five spectral engines | `attackMs` | 0 to 1000 ms |
| All five spectral engines | `releaseMs` | 0 to 5000 ms |
| All five spectral engines | `gateDbfs` | −96 to 0 dBFS |

## Controls and hardware tests

The [sketch](../stock/firmware/firmware.ino) sets the mic gain, switch pin
and off mode. The default latching switch connects pin 2 to ground. Leave
it open for the effect. The switch must be stable for 20 ms. Bypass passes
the live mic through. For silence instead, set `offMode` to
`voicechanger::OffMode::Mute` and rebuild. Both modes fade over two audio
blocks and discard pending replies and held notes.

Follow the [wiring and installation guide](install.html).
Record the following results for each board and voice.

- Measure peak whole-graph CPU and audio memory use from the serial reports.
  Each 128-sample block has 2.90 ms at 44.1 kHz. The initial target is under
  70% peak CPU. Include the heavier alternate blocks for spectral voices.
- Measure mic-to-line-out latency with a short burst. Listen for dropouts
  during sustained speech, silence, rapid switching and extended use.
- Test bypass, mute and a power cycle. Listen for delayed replies or held
  notes after switching off and on. Try the passthrough recovery image.
- In the costume, ask a listener to repeat words in background noise. Record
  missed words, unwanted replies and the level at which feedback starts.
