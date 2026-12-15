"""Independent carrier, band and output choices for a spectral processor."""

from abc import ABC, abstractmethod
from typing import Annotated, Literal, Union

from pydantic import Field

from .validation import ManifestModel, Number, arguments, float32

# The cluster oscillators move up to 51 Hz either side of their centers.
Frequency = Annotated[Number, Field(ge=60, le=5000)]
Gain = Annotated[Number, Field(ge=0, le=2)]


class CarrierModel(ManifestModel, ABC):
    """Supply the sound a vocoder shapes into speech.

    Set the `type` of `carrier` to choose a source. Each source supplies
    its own settings. Changing the source leaves the speech measurements
    and the output mix alone.
    """

    @property
    def cpp_type(self) -> str:
        """Use the corresponding source from SpectralVoices.h."""
        return type(self).__name__

    @abstractmethod
    def settings(self) -> tuple[Number, ...]:
        """Return the numeric settings for the carrier."""

    def initializer(self) -> str:
        """Emit a C++ initializer for this source."""
        return arguments(*self.settings())


class Noise(CarrierModel):
    """Make a whisper by shaping a hiss with the speaker's words.

    Set `carrier` to {"type": "noise"}. This sound contains a wide range
    of frequencies, so there are no notes to tune. Try a high-pass mix
    to remove some of the low rumble.
    """

    type: Literal["noise"]

    def settings(self) -> tuple[()]:
        """Noise has no oscillators to tune."""
        return ()


class Chord(CarrierModel):
    """Make four notes sing the same words together.

    Use the following carrier for a D minor chord. Each number gives
    the center frequency of one note in hertz.

        {"type": "chord", "frequenciesHz": [146.83, 220, 293.66, 349.23]}

    The notes drift slightly apart and back together. Double all four
    frequencies to move the chord up one octave.
    """

    type: Literal["chord"]
    frequencies_hz: tuple[Frequency, Frequency, Frequency, Frequency] = Field(
        strict=False
    )

    def settings(self) -> tuple[Number, ...]:
        """Return the four center frequencies."""
        return self.frequencies_hz


class Cluster(CarrierModel):
    """Give the words a fluttering buzz with three moving notes.

    Try {"type": "cluster", "frequenciesHz": [196, 257, 347]} as the
    carrier. Each pitch swings around its frequency in hertz. Move the
    frequencies closer together to hear the pitches cross more often.
    """

    type: Literal["cluster"]
    frequencies_hz: tuple[Frequency, Frequency, Frequency] = Field(strict=False)

    def settings(self) -> tuple[Number, ...]:
        """Return the three center frequencies."""
        return self.frequencies_hz


class FilteredNoise(CarrierModel):
    """Use a softer hiss that sounds like wind.

    Try {"type": "filtered_noise", "cutoffHz": 800}. Lower the cutoff
    to reduce the higher frequencies in the noise before the words
    shape it.
    """

    type: Literal["filtered_noise"]
    cutoff_hz: Number = Field(ge=40, le=20000)

    def settings(self) -> tuple[Number]:
        """Return the frequency above which the hiss gets quieter."""
        return (self.cutoff_hz,)


class Sawtooth(CarrierModel):
    """Give a single buzzing note the rhythm and vowels of speech.

    Set the note and the fraction of noise with
    {"type": "sawtooth", "frequencyHz": 110, "noiseMix": 0.15}.
    A little hiss can help the listener hear consonants.
    """

    type: Literal["sawtooth"]
    frequency_hz: Number = Field(ge=40, le=1000)
    noise_mix: Number = Field(ge=0, le=1)

    def settings(self) -> tuple[Number, Number]:
        """Return the center frequency and noise fraction."""
        return self.frequency_hz, self.noise_mix


class SampleLoop(CarrierModel):
    """Make a short recorded sound speak.

    Put 16 to 2048 signed 16-bit samples from a mono recording at
    44.1 kHz in `samples`. Choose a section that loops without a click.
    Set `noiseMix` to 0.15 to add some hiss if the words sound muffled.

        {"type": "sample_loop", "noiseMix": 0.15,
         "samples": [0, 4000, 8000, 12000, 16000, 12000, 8000, 4000,
                     0, -4000, -8000, -12000, -16000, -12000, -8000, -4000]}
    """

    type: Literal["sample_loop"]
    noise_mix: Number = Field(ge=0, le=1)
    samples: tuple[Annotated[int, Field(ge=-32768, le=32767)], ...] = Field(
        min_length=16, max_length=2048, strict=False
    )

    def settings(self) -> tuple[Number, ...]:
        """Scale the recorded samples to the same level as the oscillators."""
        return tuple(sample / 32768 for sample in self.samples)

    @property
    def cpp_type(self) -> str:
        """Allocate only the number of samples in the manifest."""
        return f"SampleLoop<{len(self.samples)}>"

    def initializer(self) -> str:
        """Keep the sample array separate from the noise control."""
        return f"{{{float32(self.noise_mix)}f, {arguments(*self.settings())}}}"


Carrier = Annotated[
    Union[Noise, Chord, Cluster, FilteredNoise, Sawtooth, SampleLoop],
    Field(discriminator="type"),
]
Bands = Literal[
    "direct",
    "smooth_bass",
    "shift",
    "hold",
    "reply",
    "freeze",
    "smear",
    "invert",
    "delay",
]


class AlignedMix(ManifestModel):
    """Blend the effect and the matching moment of recorded speech.

    Try {"type": "aligned", "wet": 0.9, "consonants": 0.4, "dry": 0.1}.
    The mixer delays the microphone by about 20 ms to keep the words in
    sync with the effect. Raise `wet` for more effect, `dry` for more of
    the original voice or `consonants` to bring out sounds like “s” and “t”.
    Each value multiplies that contribution. A value of 0 removes it.
    """

    type: Literal["aligned"]
    wet: Gain
    consonants: Gain
    dry: Gain

    def settings(self) -> tuple[Number, ...]:
        """Return gains in the order the mixer takes them."""
        return self.wet, self.consonants, self.dry


class HighPassMix(ManifestModel):
    """Thin out the low end of the effect for a brighter whisper.

    Try {"type": "high_pass", "wet": 1.75, "consonants": 0.16}.
    `wet` controls the filtered sound. `consonants` adds the higher
    frequencies of the original voice to make words easier to follow.
    """

    type: Literal["high_pass"]
    wet: Gain
    consonants: Gain

    def settings(self) -> tuple[Number, ...]:
        """Return the filtered signal and consonant gains."""
        return self.wet, self.consonants


class PulseMix(ManifestModel):
    """Make the volume of the effect rise and fall at a steady rate.

    Use these settings for four pulses per second. The multiplier on
    the effect swings from 0.4 to 1.2, centered on `wet`.

        {"type": "pulse", "wet": 0.8, "pulseDepth": 0.4, "pulseHz": 4,
         "consonants": 0.3, "dry": 0.1}

    Increase `pulseDepth` for a larger swing or `pulseHz` for a faster
    pulse. The original voice and added consonants stay at fixed gains.
    """

    type: Literal["pulse"]
    wet: Gain
    consonants: Gain
    dry: Gain
    pulse_depth: Number = Field(ge=0, le=1)
    pulse_hz: Number = Field(ge=0.1, le=100)

    def settings(self) -> tuple[Number, ...]:
        """Return the base gains and the pulse controls."""
        return self.wet, self.consonants, self.dry, self.pulse_depth, self.pulse_hz


class DuckMix(ManifestModel):
    """Keep live speech clear and let the effect fill the pauses.

    Try {"type": "duck", "wet": 1.3, "dry": 0.8, "ducking": 17} with
    `hold` or `reply` bands. The microphone passes through at the `dry`
    gain without a delay. The effect plays at its `wet` gain in quiet
    gaps. Increase `ducking` to turn it down more while you speak.
    Set `ducking` to 0 to keep its gain constant.
    """

    type: Literal["duck"]
    wet: Gain
    dry: Gain
    ducking: Number = Field(ge=0, le=100)

    def settings(self) -> tuple[Number, ...]:
        """Return the gains and sensitivity to live speech."""
        return self.wet, self.dry, self.ducking


Mix = Annotated[
    Union[AlignedMix, HighPassMix, PulseMix, DuckMix], Field(discriminator="type")
]
