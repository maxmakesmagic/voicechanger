# Stock voices

A voice can use one processor or mix several [layers](#mix-a-layered-voice).
The same [manifest](../voices/foundry/voice.json) supplies the desktop
preview and the firmware.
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

1. Copy a voice directory to `voices/<id>/`. Change the ID to match the directory.
2. Give the voice a name, description and revision. Set all the parameters.
3. Rebuild the renderer and listen to the new voice. Rebuild both boards and
   the catalogue before distributing the files.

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
| `engine` | `metallic`, `choir`, `wraith`, `swarm`, `haunting`, `oracle` or `pipeline` |
| `parameters` | The exact fields for the selected engine, as listed below |

| Engine | Parameter | Range |
|---|---|---|
| Metallic | `ringHz` | 1 to 20000 Hz |
| Metallic | `tapSamples` | Two integer delays, each 1 to 128 samples |
| Metallic | `feedback` | Two gains. Their absolute values must sum to less than 1 at single precision. |
| All five spectral engines | `attackMs` | 0 to 1000 ms |
| All five spectral engines | `releaseMs` | 0 to 5000 ms |
| All five spectral engines | `gateDbfs` | −96 to 0 dBFS |

## Mix a layered voice

[Machinist](../voices/machinist/voice.json) mixes the microphone with a
metallic copy, a motor, sparks and a shutdown tone. Copy its manifest to
start a new voice. Keep `engine` set to `pipeline`. To hear the motor alone,
set the gain of every other layer to zero and rebuild the renderer.

Each layer gets the same microphone input. Its stages run in order.
For example, this layer passes the ring modulator output through a resonator
before it adds the result to the mix at 35% gain.

```json
{
  "gain": 0.35,
  "stages": [
    {"effect": "ring_modulator", "frequencyHz": 74},
    {"effect": "resonance", "delaySamples": 97, "feedback": 0.6}
  ]
}
```

Set `parameters.layers` to an array of 1 to 6 layers. Each layer takes
a `gain` from 0 to 2 and 1 to 4 `stages`. Keep at least one gain above
zero and use at most 10 stages in total. The generator omits layers with zero
gain after it validates their settings. You can place `ring_modulator`
and `resonance` anywhere in a layer. All other stages must come first.

| Effect | Required settings | Sound |
|---|---|---|
| `ring_modulator` | `frequencyHz` from 1 to 5000 | The input multiplied by a tone |
| `resonance` | Integer `delaySamples` from 1 to 256 and `feedback` from −0.95 to 0.95 | A comb filter with a short echo |
| `dry` | None | The original microphone signal |
| `servo` | `minHz` and `maxHz` from 40 to 4000 in ascending order | A motor that speeds up as you speak louder |
| `harmonic` | `ratio` from 0.25 to 4 | A tone that follows the detected pitch times the ratio |
| `spark` | `durationMs` from 5 to 250 and `trigger` | A burst of crackle |
| `shutdown` | `durationMs` from 10 to 1000 and `trigger` | A falling tone |

For `trigger`, use `speech.start`, `speech.end` or `speech.onset`.
`speech.onset` fires both at the start of a phrase and on sudden increases in
volume. Two loud blocks start a phrase. About 150 ms of quiet ends it.
Loud background sounds can also trigger these events. Each burst
finishes before it accepts another trigger.

You can also use any of the six original engines as the first stage.
Set `effect` to the engine name and put its parameters beside `effect`.
Use at most one spectral engine across all layers. The mixer delays the
other layers to match Choir, Wraith or Swarm. Haunting and Oracle already
pass through live speech. A limiter rounds off peaks in the final mix.

The [generator](../voicechanger/pipeline.py) turns the manifest into C++
at build time. The board stores one fixed pipeline. Each block shares one
set of speech measurements across the stages that use them. Only
`harmonic` needs the pitch tracker.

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
