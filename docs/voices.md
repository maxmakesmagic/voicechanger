# Stock voices

A voice can use one processor or mix several [layers](#mix-a-layered-voice).
The same [manifest](../voices/foundry/voice.json5) supplies the desktop
preview and the firmware.
Each board image contains one voice. Passthrough is a separate recovery image.

## Compare voices in your browser

Press `Play` on the homepage. Choose a voice to switch at the same point
in the recording. `Passthrough` plays the original.

To try your microphone, open the site over HTTPS or on localhost. Press
`Record` and allow microphone access. Speak for up to 20 seconds, then
press `Stop recording`. The browser applies each voice to the same take.
Your audio stays in the tab. Choose `WAV` to save the selected voice or
`Use sample` to return to the example.

The firmware links always download the selected preset. If the browser
cannot run WebAssembly, the page shows a WAV player for each voice.

## Try a voice on a computer

[Build the renderer](../README.md#try-foundry-on-your-computer). From the
repository root, list the available presets and render one by its ID.

```sh
build/audio_example_renderer voices
build/audio_example_renderer voice choir docs/audio/source.wav build/choir.wav
```

To hear one effect in isolation, choose an ID from
[the demo list](../voicechanger/demos.json). Each entry contains a single
stage that you can copy into a voice. Demos have no firmware downloads.

```sh
build/audio_example_renderer demos
build/audio_example_renderer demo formant-shift docs/audio/source.wav build/formant.wav
```

The input must be a nonempty mono 44.1 kHz PCM16 WAV. The four original
effects keep the length of the input. The pitch shifter trims its initial
896 samples of delay. Other voices add at least two seconds of quiet input
so delayed replies and sustained notes can finish. The renderer waits for
100 ms of silence and stops with an error if the effect still plays after
a minute.

For a short comparison, record a phrase followed by a pause. The catalogue
uses the same [20-second Aetherdrift clip](audio/README.md) for every voice
and preserves each preset's output level.

## Build firmware and the site

Install [Arduino CLI and the Teensy core](development.md#arduino-toolchain).
The commands below use [uv](development.md#python-tools) to run the modules.
To compile only Foundry for Teensy 4.0, run the following command.

```sh
uv run --locked -m voicechanger.firmware teensy40 --voice foundry
```

The resulting file is `build/firmware/teensy40/foundry-r1-teensy40.hex`.
The build stages the sketch and selected processor under `build/arduino/`.
Edit the source files in [src/](../src/).
The next build replaces the staged files.

To build the full catalogue, run the following commands after the desktop
build. Neither board needs to be connected.

```sh
uv run --locked -m voicechanger.firmware teensy40
uv run --locked -m voicechanger.firmware teensy41
uv run --locked -m voicechanger.catalogue build/audio_example_renderer
uv run --locked python -m http.server 8019 --bind 127.0.0.1 --directory build/site
```

Open [Voices and firmware](http://127.0.0.1:8019/) or
[Individual effects](http://127.0.0.1:8019/effects.html). The catalogue builder
replaces `build/site/` on success. It rejects missing images, changed firmware
checksums and settings that differ between the manifests, firmware records
and renderer. `voices.json` lists the versions and measured memory use.
`SHA256SUMS` covers only the firmware.

CI measures flash, RAM1 and RAM2 for each voice on each board.
In [the budget file](../ci/arduino-size-budgets.json), pitch shift,
metallic, chorus, preverb and vocoder presets share a limit per engine. For
example, both pitch presets use `engine:pitch_shift`. Spectral voices
and pipelines can select different processors. Add a limit under each
new voice ID for those engines on both boards. Review size increases
before you raise a limit. The catalogue job assembles the site. Only a
successful build on `main` deploys it.

## Add a preset

1. Copy a voice directory to `voices/<id>/`. Change the ID to match the directory.
2. Give the voice a name, description and revision. Set all the parameters.
3. Rebuild the renderer and listen to the new voice. Rebuild both boards and
   the catalogue before distributing the files.

Each voice lives in a `voice.json5` file. Use `//` for a short note or
`/* ... */` for several lines. For example, explain why the voice mixes
in some of the original speech. Comments do not change the sound or the
revision. The demo list and generated files still use standard JSON.

A parameter change needs no C++ edits. Increase the revision when you change
the sound of an existing voice. A new processing algorithm needs an engine
implementation, manifest validation, tests and size limits for both boards.

To get field suggestions in your editor, generate the JSON Schema and
associate it with `voices/*/voice.json5` in the editor settings.

```sh
uv run --locked -m voicechanger.presets --schema build/voice.schema.json
```

The build also validates rules that involve several fields, such as the
total feedback gain and the order of the stages.

### Manifest version 1

Every field in [Foundry](../voices/foundry/voice.json5) is required. The
[validator](../voicechanger/presets.py) rejects unknown fields, duplicate keys,
unsupported versions, nonfinite numbers and manifests larger than 16 KiB.
Version 1 accepts no external assets or executable code.

| Field | Accepted values |
|---|---|
| `schema`, `engineVersion` | Integer 1 |
| `id` | 1 to 48 lowercase ASCII letters, digits or hyphens, starting with a letter. The ID must match the directory. `passthrough` is reserved. |
| `name`, `description` | Nonempty text |
| `revision` | Integer from 1 to 65535 |
| `engine` | `metallic`, `spectral`, `pitch_shift`, `vocoder`, `chorus`, `preverb` or `pipeline` |
| `parameters` | The exact fields for the selected engine, as listed below |

| Engine | Parameter | Range |
|---|---|---|
| Metallic | `ringHz` | 1 to 20000 Hz |
| Metallic | `tapSamples` | Two integer delays, each 1 to 128 samples |
| Metallic | `feedback` | Two gains. Their absolute values must sum to less than 1 at single precision. |
| Spectral | `attackMs` | 0 to 1000 ms |
| Spectral | `releaseMs` | 0 to 5000 ms |
| Spectral | `gateDbfs` | −96 to 0 dBFS |

## Use the original effects

The four [processed examples](audio/README.md#processed-examples) use the
same manifests as the generated firmware. Each engine takes one microphone
input.

- `pitch_shift` changes pitch without changing how fast you speak. Set
  `ratio` to a positive number. [Pitch up](../voices/pitch-up/voice.json5)
  uses 1.25 and [Pitch down](../voices/pitch-down/voice.json5) uses 0.8.
- `vocoder` makes a single buzzing note follow the words. Set `carrierHz`
  from 40 to 1000 Hz. Raise `noiseMix` from 0 toward 1 for more hiss.
  The [original vocoder](../voices/vocoder/voice.json5) uses the same
  attack, release and gate ranges as the spectral engine.
- `chorus` sends different copies to the two speakers. In the
  [stereo example](../voices/chorus/voice.json5), `delayMs` is 18 and
  `depthMs` is 8. The delay sweeps from 10 to 26 ms. Both endpoints
  must fit between 1 and 2045 samples at 44.1 kHz. Set `rateHz` from
  0 to 5 sweeps per second and `wet` from 0 for the original voice
  to 1 for the delayed copies.

## Lich and stereo preverb

[Lich](../voices/lich/voice.json5) blends speech with two copies that
sound 3 and 13 semitones lower. The `preverb` engine delays the main
voice so the stereo reverb can rise for 600 ms before the words arrive.
The first reflections start about 75 ms after you speak. The main voice
arrives about 675 ms after you speak. The preview keeps both delays.

- Set `bassGain` from 0 to 1 to control the lower of the two copies.
- Set `drySend` from 0 to 1 to choose what the room hears. At 0 it hears
  the layered voice. At 1 it hears the original speech.
- Set `outputGain` above 0 and up to 1 to control both channels before
  the limiter.

The two pitch shifters take turns running their Fourier transforms on
alternate audio blocks. The engine processes speech at 44,100 Hz and
the room at 11,025 Hz. This lets both Teensy models run the effect
with their built-in memory.

## Make a spectral voice

The vocoder measures the energy in 20 frequency bands of your speech.
It uses those measurements to shape another sound, called the carrier.
The `spectral` engine takes three choices in addition to the envelope and
gate settings above.

- `carrier` selects the sound. Use `{"type": "noise"}` for a whisper.
  For a chord with slow pitch drift, set `type` to `chord` and give
  `frequenciesHz` four notes. For faster flutter, use `cluster` with
  three notes. Each frequency must be between 60 and 5000 Hz.
  To hear detuned voices, give the four notes of a chord slightly
  different frequencies around the same note.
- `bands` controls the speech measurements. Use `direct` to keep them,
  `smooth_bass` to spread low notes across the bass bands, `shift` to
  shift energy up two bands, `hold` to sustain vowels or `reply` to
  replay the recent pattern after a pause. See the table below for
  four more ways to change the timing and order of the bands.
- `mix` combines the processed signal (`wet`) with speech. All gains
  range from 0 to 2. The table lists the fields for each `type`.

| Mix type | Settings |
|---|---|
| `aligned` | `wet`, `consonants`, `dry` |
| `high_pass` | `wet`, `consonants` |
| `pulse` | `wet`, `consonants`, `dry`, `pulseDepth` (0 to 1), `pulseHz` (0.1 to 100) |
| `duck` | `wet`, `dry`, `ducking` (0 to 100). Higher values reduce the processed sound more as speech gets louder. |

| Band setting | What you hear |
|---|---|
| `freeze` | The last clear vowel keeps playing until another replaces it or you switch off. The preview fades after two extra seconds. |
| `smear` | Each band spreads into its neighbors and fades slowly. Word boundaries blur. |
| `invert` | The 20 bands reverse order. A low voice excites the high frequencies of the carrier. |
| `delay` | The low bands play first. Each higher band follows about 23 ms later. |

The [carrier classes](../voicechanger/spectral.py) also support these sources.

- Set `type` to `sawtooth` for one buzzing note. Set `frequencyHz` from
  40 to 1000 and `noiseMix` from 0 to 1.
- Use `filtered_noise` with `cutoffHz` from 40 to 20000 for a softer hiss.
- Use `sample_loop` with 16 to 2048 signed 16-bit microphone `samples`
  at 44.1 kHz. The recording repeats. Choose a short section whose
  ends meet cleanly. Set `noiseMix` from 0 to 1 to blend in a hiss.
  The entire manifest must still fit in 16 KiB.

[Choir](../voices/choir/voice.json5) and [Oracle](../voices/oracle/voice.json5)
use the same four notes. Choir smooths the bass and blends in consonants.
Oracle holds vowels and fades the chord under live speech. To hear a
whispered reply, [Haunting](../voices/haunting/voice.json5) combines noise
with `reply` and `duck`.

## Mix a layered voice

Set `engine` to `pipeline` and use the following object for `parameters`.
The first layer keeps the words clear. The second layer adds a buzz and
then feeds it into a short echo. Set either gain to zero and rebuild the
renderer to hear the other layer on its own.

```json
{
  "layers": [
    {"gain": 0.7, "stages": [{"effect": "dry"}]},
    {
      "gain": 0.25,
      "stages": [
        {"effect": "ring_modulator", "frequencyHz": 50},
        {"effect": "resonance", "delaySamples": 120, "feedback": 0.4}
      ]
    }
  ]
}
```

Set `parameters.layers` to an array of 1 to 6 layers. Each layer takes
a `gain` from 0 to 2 and 1 to 4 `stages`. Keep at least one gain above
zero and use at most 10 stages in total. The generator omits layers with zero
gain after it validates their settings. A filter can go anywhere in a
layer. A source such as `servo` replaces its input and must come first.

### Filters

The [tone controls](../voicechanger/tone.py) and
[delay effects](../voicechanger/delay.py) include JSON examples. Use Hz
for cycles per second and ms for milliseconds. A `wet` value of 0 keeps
the original input and 1 plays the effect alone.

| Effect | Required settings | Sound |
|---|---|---|
| `ring_modulator` | `frequencyHz` from 1 to 5000 | The input multiplied by a tone |
| `resonance` | Integer `delaySamples` from 1 to 256 and `feedback` from −0.95 to 0.95 | A comb filter with a short echo |
| `bit_crusher` | `bits` from 2 to 16 | Fewer levels make the sound grainy. |
| `sample_rate_reducer` | Integer `factor` from 1 to 64 | Keep every nth sample for a rough digital sound. |
| `band_pass` | `lowHz` and `highHz` from 40 to 16000, low first | Only the middle of the voice comes through. |
| `soft_clip` | `drive` from 1 to 32 | Higher drive flattens peaks and distorts the voice. |
| `tremolo` | `rateHz` from 0.1 to 20, `depth` from 0 to 1 | Volume rises and falls at a steady rate. |
| `resonant_filter` | `frequencyHz` from 40 to 16000, `q` from 0.5 to 8 | A larger Q gives a sharper peak at the cutoff. |
| `compressor` | `thresholdDbfs` from −96 to 0, `ratio` from 1 to 20 | Loud syllables come closer to quiet ones in level. |
| `noise_injection` | `amount` from 0 to 1 | Static follows the voice. |
| `squelch` | `thresholdDbfs` from −96 to 0, `holdMs` from 0 to 1000 | The sound cuts out below a threshold after a short wait. |
| `flanger` | `rateHz` from 0.05 to 5, `depthMs` from 0.1 to 10, `wet` | A moving echo sweeps through the voice. |
| `multi_tap_delay` | Two `tapMs` values from 1 to 500, two `gains` and `dry` from 0 to 1 | Two copies repeat the words at different times. |
| `granular` | `grainMs` from 5 to 100, `scatterMs` from 1 to 200, `wet` | Short fragments overlap and repeat. |
| `convolution` | `impulse` of 1 to 128 numbers from −1 to 1 | A short recording of a click through an object gives the voice some of that object's sound. |
| `frequency_shift` | `shiftHz` from −2000 to 2000 | Every frequency moves by the same number of Hz. |

### Sources and pitch controls

Put these stages first. See the [pitch examples](../voicechanger/pitch.py)
to change how large a speaker sounds without moving the note.

| Effect | Required settings | Sound |
|---|---|---|
| `dry` | None | The original microphone signal |
| `formant_shift` | `ratio` from 0.5 to 2 | Lower ratios make the speaker sound larger at the same pitch. |
| `pitch_quantizer` | `strength` from 0 to 1 | Pulls vowels toward the nearest semitone. |
| `harmony` | `semitones` from −12 to 12, `mix` from 0 to 1 | A second voice sings the same words at a musical interval. |
| `servo` | `minHz` and `maxHz` from 40 to 4000, with `minHz` ≤ `maxHz` | A whine that rises in pitch as you speak louder |
| `harmonic` | `ratio` from 0.25 to 4 | A tone that follows the detected pitch times the ratio |
| `spark` | `durationMs` from 5 to 250 and `trigger` | A burst of crackle |
| `shutdown` | `durationMs` from 10 to 1000 and `trigger` | A falling tone |

The `servo` effect imitates the sound of a small electric motor. Its main
tone follows the volume of your voice. For example, set `minHz` to 100 and
`maxHz` to 900. Say “ah” softly and then loudly at the same pitch. The
whine rises toward 900 Hz and fades when you stop. Set both limits to
440 Hz to keep the note steady. To follow the note you sing, use
`harmonic` instead. For a subharmonic, set its `ratio` to 0.5 to add a
tone one octave below the speaker.

For `trigger`, use `speech.start`, `speech.end` or `speech.onset`.
`speech.onset` fires both at the start of a phrase and on sudden increases in
volume. Two loud blocks start a phrase. About 150 ms of quiet ends it.
Loud background sounds can also trigger these events. Each burst
finishes before it accepts another trigger.

To start a layer with a complete processor, set its first `effect` to
`metallic`, `pitch_shift`, `vocoder` or `spectral`. Put the fields from that
engine's `parameters` beside `effect`. Across the whole pipeline, use at
most one of `pitch_shift`, `vocoder`, `spectral`, `formant_shift`, `harmony`
and `pitch_quantizer`. The pipeline delays the other layers by 896 samples
to match that stage. A `duck` mix with a nonzero `dry` gain includes
live speech, so the other layers follow the live microphone.

To add stereo after the layers mix, put `chorus` beside `layers` and give
it the same settings as the chorus voice. The following `parameters`
blend a lower voice with the microphone, then spread the mix over both
speakers.

```json
{
  "layers": [
    {"gain": 0.7, "stages": [{"effect": "dry"}]},
    {"gain": 0.3, "stages": [{"effect": "pitch_shift", "ratio": 0.8}]}
  ],
  "chorus": {"delayMs": 18, "depthMs": 8, "rateHz": 0.8, "wet": 0.6}
}
```

The [generator](../voicechanger/pipeline.py) turns the manifest into C++
at build time. The board stores one fixed pipeline. Each block shares one
set of speech measurements across the stages that use them. Only
`harmonic` and `pitch_quantizer` need the pitch tracker.

## Controls and hardware tests

The [firmware template](../src/firmware.ino) sets the microphone gain to
30 dB. It also sets the switch pin and off mode.
The default latching switch connects pin 2 to ground. Leave
it open for the effect. The switch must be stable for 20 ms. Bypass passes
the live mic through. For silence instead, set `offMode` to
`voicechanger::OffMode::Mute` and rebuild. Both modes fade over two audio
blocks and discard pending replies and held notes.

When the effect is on, a [noise gate](../src/MicrophoneGate.h) turns
the microphone down by 18 dB between phrases. The gate runs before the
voice so echoes and replies can finish. Bypass and the passthrough
image still pass the original signal through. Desktop and browser
previews omit the gate.

The gate measures the average power of each block after a 90 Hz
high-pass filter. Only the detector uses the filter, so the voice keeps
its bass. At −48 dBFS the gate opens over 3 ms. If the level stays
below −52 dBFS for about 120 ms, the gain falls over 80 ms.
Loud background sounds can still open the gate. Try a few words
that start with a quiet “s” or “f” after a pause. Listen for any
missing sounds at the start of each word.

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
