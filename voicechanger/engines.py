"""Validated parameters for processors used alone or in a pipeline."""

from __future__ import annotations

from abc import ABC, abstractmethod
from pathlib import Path
from typing import Annotated, ClassVar

from pydantic import Field, model_validator

from . import SRC
from .spectral import Bands, Carrier, DuckMix, Mix
from .validation import ManifestModel, Number, arguments, float32

Tap = Annotated[int, Field(ge=1, le=128)]
Feedback = Annotated[Number, Field(ge=-1, le=1)]


class Engine(ManifestModel, ABC):
    """Describe a sound processor that the desktop and board can both run.

    Load a preset with `Voice.read(path)` and use `voice.engine` to get
    the processor settings. Python validates those settings. The generated
    C++ processes the audio. Each engine supplies its source files through
    `sources()` and its C++ constructor through `initializer()`.
    """

    first_only: ClassVar[bool] = True

    @abstractmethod
    def sources(self) -> set[Path]:
        """Return the C++ source and header files the processor needs."""

    @abstractmethod
    def initializer(self) -> str:
        """Emit the C++ constructor shared by the renderer and firmware."""


class MetallicEngine(Engine):
    """Add a metallic edge to vowels while keeping consonants clear.

    Set `engine` to `metallic` and try these `parameters`.

        {"ringHz": 52, "tapSamples": [79, 41], "feedback": [0.56, -0.31]}

    The low part of the voice varies in volume and polarity 52 times
    per second. Raise `ringHz` for a faster buzz. Each tap mixes in an
    earlier sample. At 44,100 samples per second, 79 samples give a
    delay of about 1.8 ms. Change the delays to emphasize different notes.

    Each feedback value controls how much of that tap goes back into
    the delay. A negative value flips its sign. Keep the sum of the two
    absolute values below 1 so the echoes die away.
    """

    ring_hz: Number = Field(ge=1, le=20000)
    tap_samples: tuple[Tap, Tap] = Field(strict=False)
    feedback: tuple[Feedback, Feedback] = Field(strict=False)

    @model_validator(mode="after")
    def stable_feedback(self) -> MetallicEngine:
        """Check the loop gain after rounding both gains and their sum."""
        x, y = self.feedback
        if float32(abs(float32(x)) + abs(float32(y))) >= 1:
            raise ValueError("absolute feedback gains must sum to less than one")
        return self

    def sources(self) -> set[Path]:
        """Include the ring modulator and its feedback delay."""
        return {SRC / "Metallic.h"}

    def initializer(self) -> str:
        """Emit the metallic preset with its tap delays and feedback gains."""
        a, b = self.tap_samples
        x, y = self.feedback
        return (
            "voicechanger::Metallic{voicechanger::Metallic::Preset{"
            f"{float32(self.ring_hz)}f, {{{a}, {b}}}, "
            f"{{{float32(x)}f, {float32(y)}f}}" + "}}"
        )


class SpectralEngine(Engine):
    """Make another sound follow the shape of spoken words.

    A vocoder measures how loud the voice is in 20 frequency ranges
    called bands. It applies those levels to another sound, the carrier.
    Choose `noise` for a whisper, `chord` for four singing notes or
    `cluster` for a buzz with a fast pitch wobble.

    Set `engine` to `spectral` and try these `parameters` for a whisper.

        {"attackMs": 2, "releaseMs": 22, "gateDbfs": -51,
         "carrier": {"type": "noise"}, "bands": "direct",
         "mix": {"type": "high_pass", "wet": 1.75, "consonants": 0.16}}

    `attackMs` and `releaseMs` control how fast the measured levels rise
    and fall, in milliseconds. Increase the release to soften gaps between
    syllables. The gate sets a minimum input level in decibels relative to
    full scale. Raise `gateDbfs` from −51 to −40 to ignore more quiet sounds.

    `direct` uses the measured levels. Try `smooth_bass` for fuller low
    notes, `shift` for a brighter sound, `hold` to sustain vowels or `reply`
    to repeat the last part of a phrase after a pause. The mix controls
    how much of the original speech you hear alongside the result.
    """

    attack_ms: Number = Field(ge=0, le=1000)
    release_ms: Number = Field(ge=0, le=5000)
    gate_dbfs: Number = Field(ge=-96, le=0)
    carrier: Carrier
    bands: Bands
    mix: Mix

    def sources(self) -> set[Path]:
        """Include the vocoder and the components that shape its sound."""
        return {SRC / "SpectralVoices.h", SRC / "VocoderProcessor.h"}

    def initializer(self) -> str:
        """Select C++ components from the settings, independent of the voice name."""
        bands = (
            "SmoothBass"
            if self.bands == "smooth_bass"
            else self.bands.title() + "Bands"
        )
        mix = type(self.mix).__name__
        if isinstance(self.mix, DuckMix) and not float32(self.mix.dry):
            mix = "WetDuckMix"
        components = (self.carrier.cpp_type, bands, mix)
        types = ", ".join(f"voicechanger::spectral::{name}" for name in components)
        return (
            f"voicechanger::spectral::Processor<{types}>{{"
            f"{float32(self.attack_ms)}f, {float32(self.release_ms)}f, "
            f"{float32(self.gate_dbfs)}f, {self.carrier.initializer()}, "
            f"{arguments(*self.mix.settings())}}}"
        )


class PitchShiftEngine(Engine):
    """Raise or lower the pitch of speech without changing its duration.

    Use {"ratio": 1.25} for a higher voice or {"ratio": 0.8} for a
    lower voice. A ratio of 1 keeps the pitch. A ratio of 2 raises it
    by one octave. The processor needs 896 samples (about 20 ms) to
    start. The desktop pitch preview trims that initial delay.
    """

    ratio: Number = Field(gt=0, le=3.4028234663852886e38)

    @model_validator(mode="after")
    def positive_ratio(self) -> PitchShiftEngine:
        """Reject a ratio so small that the board rounds it to zero."""
        if not float32(self.ratio):
            raise ValueError("ratio must stay positive at single precision")
        return self

    def sources(self) -> set[Path]:
        """Include the pitch shifter and its implementation."""
        return {
            SRC / "PitchShiftFFT.h",
            SRC / "PitchShiftFFT.cpp",
        }

    def initializer(self) -> str:
        """Set the output pitch relative to the input pitch."""
        return f"voicechanger::PitchShiftProcessor{{{float32(self.ratio)}f}}"


class VocoderEngine(Engine):
    """Make a single buzzing note speak the words from the microphone.

    Use these settings for a low voice with a hint of breath.

        {"carrierHz": 110, "attackMs": 2, "releaseMs": 35,
         "noiseMix": 0.25, "gateDbfs": -60}

    `carrierHz` sets the pitch of the buzz. Increase `noiseMix` from 0
    toward 1 for more hiss and less buzz. Attack and release set how fast
    each frequency range responds in milliseconds. Raise `gateDbfs` toward
    zero to ignore quieter sounds. You hear only the synthesized voice.
    """

    carrier_hz: Number = Field(ge=40, le=1000)
    attack_ms: Number = Field(ge=0, le=1000)
    release_ms: Number = Field(ge=0, le=5000)
    noise_mix: Number = Field(ge=0, le=1)
    gate_dbfs: Number = Field(ge=-96, le=0)

    def sources(self) -> set[Path]:
        """Build the original carrier with the shared vocoder."""
        return {
            SRC / "Vocoder.h",
            SRC / "Vocoder.cpp",
            SRC / "VocoderProcessor.h",
        }

    def initializer(self) -> str:
        """Set the carrier, response times, noise and gate."""
        values = arguments(
            self.carrier_hz,
            self.attack_ms,
            self.release_ms,
            self.noise_mix,
            self.gate_dbfs,
        )
        return f"voicechanger::ClassicVocoder{values}"


class ChorusEngine(Engine):
    """Spread the voice across two speakers with a moving delay.

    Try {"delayMs": 18, "depthMs": 8, "rateHz": 0.8, "wet": 0.6}.
    Each speaker mixes the voice with a copy delayed by 10 to 26 ms.
    As the delay grows on one side it shrinks on the other. This creates
    the impression of several voices singing together.

    `rateHz` sets the number of sweeps per second. `wet` sets the fraction
    of delayed sound, from 0 for the original to 1 for the delayed copy.
    Use this engine on its own or after a pipeline mixes its mono layers.
    """

    delay_ms: Number = Field(gt=0, le=47)
    depth_ms: Number = Field(ge=0, le=24)
    rate_hz: Number = Field(ge=0, le=5)
    wet: Number = Field(ge=0, le=1)

    @model_validator(mode="after")
    def delay_range(self) -> ChorusEngine:
        """Keep both ends of the sweep inside the C++ delay buffer."""
        samples_per_ms = float32(44.1)
        delay = float32(float32(self.delay_ms) * samples_per_ms)
        depth = float32(float32(self.depth_ms) * samples_per_ms)
        # StereoChorus reserves three samples for interpolation and allows
        # a thousandth of a sample for rounding at the endpoints.
        if float32(delay - depth) < float32(0.999) or float32(delay + depth) > float32(
            2045.001
        ):
            raise ValueError("delayMs ± depthMs must fit between 1 and 2045 samples")
        return self

    def sources(self) -> set[Path]:
        """Include the stereo processor and its delay buffer."""
        return {
            SRC / "StereoChorus.h",
            SRC / "StereoChorus.cpp",
            SRC / "FractionalDelayLine.h",
        }

    def initializer(self) -> str:
        """Set the center delay, sweep depth, speed and mix."""
        values = arguments(self.delay_ms, self.depth_ms, self.rate_hz, self.wet)
        return f"voicechanger::StereoChorus{values}"


class PreverbEngine(Engine):
    """Let the stereo reverb rise for 600 ms before the main voice arrives.

    The main voice combines speech, two pitch shifts, an octave below
    the speaker and short grains of sound. Set `bassGain` to control the
    lowest pitch shift. The room gets a blend of this mix and the original
    speech. Set `drySend` to 0 for the mix alone or 1 for speech alone.
    `outputGain` sets the level of both channels before the limiter.
    """

    bass_gain: Number = Field(ge=0, le=1)
    dry_send: Number = Field(ge=0, le=1)
    output_gain: Number = Field(gt=0, le=1)

    def sources(self) -> set[Path]:
        """Include both pitch shifters and the stereo room."""
        return {
            SRC / "Preverb.h",
            SRC / "PreverbLayers.h",
            SRC / "PartitionedFilter.h",
            SRC / "DelayEffects.h",
            SRC / "SpeechAnalysis.h",
            SRC / "ToneEffects.h",
            SRC / "VoiceEffects.h",
            SRC / "VoicePipeline.h",
            SRC / "PitchShiftFFT.h",
            SRC / "PitchShiftFFT.cpp",
        }

    def initializer(self) -> str:
        """Set the bass level, room input and output gain."""
        values = arguments(self.bass_gain, self.dry_send, self.output_gain)
        return f"voicechanger::Preverb{values}"
