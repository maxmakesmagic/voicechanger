# Standalone effects

Each sketch runs one effect on a Teensy 4.0 or 4.1 with a PJRC Audio Shield.
Compare the [audio examples](audio/README.md), then edit the settings in
the sketch's `.ino` file and recompile.

## Compile a sketch

Install [the Arduino toolchain](development.md#arduino-toolchain). From the
repository root, run the command for your board. For the other effects,
replace `pitchshifter` with `chorus` or `vocoder`.

```sh
# Teensy 4.0
arduino-cli compile --warnings all \
  --library libraries/VoiceChangerCommon \
  --fqbn teensy:avr:teensy40:usb=serial,speed=600,opt=o2std,keys=en-us \
  pitchshifter

# Teensy 4.1
arduino-cli compile --warnings all \
  --library libraries/VoiceChangerCommon \
  --fqbn teensy:avr:teensy41:usb=serial,speed=600,opt=o2std,keys=en-us \
  pitchshifter
```

The `--library` option selects [VoiceChangerCommon](../libraries/VoiceChangerCommon/).
It sets up the microphone, reports CPU and audio memory use safely across
interrupts, and clips floating-point output to the signed 16-bit sample range.
In Arduino IDE, set **Sketchbook location** to the repository root. To keep
your current sketchbook, copy or symlink `libraries/VoiceChangerCommon`
into its `libraries/` directory instead.

## [Pitch shifter](../pitchshifter/)

`AudioEffectPitchShiftFFT` uses an FFT phase vocoder to shift the microphone
signal and sends the result to both line outputs. Set `PITCH_RATIO` above
`1.0` to raise the pitch or below `1.0` to lower it. The default is `1.25`.
`PitchShiftFFT.h` and `PitchShiftFFT.cpp` implement the effect.

The serial report shows current CPU use and the one-second peak for both
the effect and the full audio graph. Because `processFrame()` runs on
alternate updates, a single reading can miss the busiest block. After
warm-up, watch the `Pitch CPU` peak. A value near 100% leaves little time
before the next audio block.

## [Stereo chorus](../chorus/)

The chorus keeps the original microphone signal centered and adds a delayed
copy to each channel. As one delay grows, the other shrinks. This moves the
pitch of the two copies in opposite directions and widens the stereo image.

| Control | Default | Sets |
|---|---:|---|
| `CHORUS_DELAY_MS` | 18 ms | Base delay |
| `CHORUS_DEPTH_MS` | 8 ms | Delay variation |
| `CHORUS_RATE_HZ` | 0.8 Hz | Modulation rate |
| `CHORUS_WET_MIX` | 0.6 | Proportion of delayed sound |

`StereoChorus.h` and `StereoChorus.cpp` implement the AudioStream effect.
Both channels share a fixed-size circular buffer in `FractionalDelayLine.h`,
which uses cubic interpolation for delays between samples.

## [Vocoder](../vocoder/)

The vocoder tracks the changing spectral envelope of the microphone signal
and applies it to a harmonic tone called the carrier. Broadband noise helps
keep unvoiced consonants clear. The input gate silences the carrier between
phrases when the microphone picks up low-level background noise.

| Control | Default |
|---|---:|
| `VOCODER_CARRIER_HZ` | 110 Hz |
| `VOCODER_ATTACK_MS` | 8 ms |
| `VOCODER_RELEASE_MS` | 80 ms |
| `VOCODER_NOISE_MIX` | 0.15 |
| `VOCODER_GATE_DBFS` | −45 dBFS |

`Vocoder.h` and `Vocoder.cpp` connect the effect to AudioStream.
`VocoderProcessor.h` handles the spectral processing that the vocoder
shares with the five voices in `SpectralVoices.h`.
