"""Filters that can process the microphone or follow another stage in a layer."""

from __future__ import annotations

from typing import Literal, Union

from pydantic import Field, model_validator

from .stages import ToneFilter
from .validation import Number, arguments, float32


class BitCrusher(ToneFilter):
    """Give the voice the grainy sound of an early computer.

    Try {"effect": "bit_crusher", "bits": 8}. Each sample rounds to
    one of 256 levels. Lower `bits` for coarser steps and more crunch.
    Very quiet sounds can round to silence. Use 16 for normal precision.
    """

    effect: Literal["bit_crusher"]
    bits: int = Field(ge=2, le=16)

    def initializer(self) -> str:
        """Emit the number of bits per sample."""
        return f"voicechanger::BitCrusher{{{self.bits}}}"


class SampleRateReducer(ToneFilter):
    """Make speech sound like a low-quality digital transmission.

    Try {"effect": "sample_rate_reducer", "factor": 6}. This keeps
    every sixth sample, repeating it until the next one. You hear the
    rough edges of a 7,350 Hz recording at the original speed. Raise
    `factor` for a harsher sound or set it to 1 to keep every sample.
    """

    effect: Literal["sample_rate_reducer"]
    factor: int = Field(ge=1, le=64)

    def initializer(self) -> str:
        """Emit how many samples each value lasts."""
        return f"voicechanger::SampleRateReducer{{{self.factor}}}"


class BandPass(ToneFilter):
    """Keep the middle of the voice for a telephone or radio sound.

    Try {"effect": "band_pass", "lowHz": 300, "highHz": 3400}. Sounds
    below the lower frequency and above the higher frequency get quieter.
    Raise `lowHz` to thin out the bass or lower `highHz` to dull the hiss.
    """

    effect: Literal["band_pass"]
    low_hz: Number = Field(ge=40, le=16000)
    high_hz: Number = Field(ge=40, le=16000)

    @model_validator(mode="after")
    def ordered_range(self) -> BandPass:
        """Keep the cutoffs distinct at the precision used on the board."""
        if float32(self.low_hz) >= float32(self.high_hz):
            raise ValueError("lowHz must be below highHz")
        return self

    def initializer(self) -> str:
        """Emit the lower and upper cutoff frequencies."""
        return f"voicechanger::BandPass{arguments(self.low_hz, self.high_hz)}"


class SoftClip(ToneFilter):
    """Give loud syllables a growl by rounding off the peaks.

    Try {"effect": "soft_clip", "drive": 4}. This multiplies the signal
    by four before rounding the peaks. Increase `drive` for more distortion.
    Lower the layer gain if the result is too loud.
    """

    effect: Literal["soft_clip"]
    drive: Number = Field(ge=1, le=32)

    def initializer(self) -> str:
        """Emit the gain applied before clipping."""
        return f"voicechanger::SoftClip{arguments(self.drive)}"


class Tremolo(ToneFilter):
    """Make the volume pulse while the pitch stays steady.

    Try {"effect": "tremolo", "rateHz": 5, "depth": 0.6}. The volume
    dips five times a second to 40 percent of the original amplitude.
    Increase `rateHz` for a faster flutter. A depth of 1 takes each dip
    down to silence and a depth of 0 leaves the signal unchanged.
    """

    effect: Literal["tremolo"]
    rate_hz: Number = Field(ge=0.1, le=20)
    depth: Number = Field(ge=0, le=1)

    def initializer(self) -> str:
        """Emit the pulse rate and depth."""
        return f"voicechanger::Tremolo{arguments(self.rate_hz, self.depth)}"


class ResonantFilter(ToneFilter):
    """Make the voice ring as if you were speaking into a hollow tube.

    Try {"effect": "resonant_filter", "frequencyHz": 800, "q": 4}.
    The filter keeps low notes, emphasizes sounds near 800 Hz and softens
    higher sounds. Raise `frequencyHz` for a brighter sound. Raise `q`
    for a stronger, narrower peak or lower it toward 0.7 for a gentle cut.
    """

    effect: Literal["resonant_filter"]
    frequency_hz: Number = Field(ge=40, le=16000)
    q: Number = Field(ge=0.5, le=8)

    def initializer(self) -> str:
        """Emit the cutoff frequency and strength of the resonance."""
        return f"voicechanger::ResonantFilter{arguments(self.frequency_hz, self.q)}"


class Compressor(ToneFilter):
    """Bring loud and quiet syllables closer together.

    Try {"effect": "compressor", "thresholdDbfs": -18, "ratio": 4}.
    The threshold is in decibels below full scale, where 0 is the loudest
    recordable level. With this ratio, a sustained 12 dB increase above
    the threshold comes out as 3 dB. Use a ratio of 1 for no compression.
    Raise the layer gain to bring the whole voice forward.
    """

    effect: Literal["compressor"]
    threshold_dbfs: Number = Field(ge=-96, le=0)
    ratio: Number = Field(ge=1, le=20)

    def initializer(self) -> str:
        """Emit the level where compression starts and the compression ratio."""
        return f"voicechanger::Compressor{arguments(self.threshold_dbfs, self.ratio)}"


class NoiseInjection(ToneFilter):
    """Mix electrical static into speech.

    Try {"effect": "noise_injection", "amount": 0.1}. The hiss reaches
    up to a tenth of the nearby peak amplitude in this layer. It follows
    the sound and stops during silence. Increase `amount` to make speech
    harder to hear through the static or use 0 to turn it off.
    """

    effect: Literal["noise_injection"]
    amount: Number = Field(ge=0, le=1)

    def initializer(self) -> str:
        """Emit the amount of static relative to the input signal."""
        return f"voicechanger::NoiseInjection{arguments(self.amount)}"


class Squelch(ToneFilter):
    """Mute background sound between phrases like a two-way radio.

    Try {"effect": "squelch", "thresholdDbfs": -42, "holdMs": 100}.
    A peak 42 decibels below full scale opens the channel. It stays open
    for 100 milliseconds after the last peak that loud. Raise the threshold
    toward 0 to reject louder noise or increase `holdMs` to keep more
    of the ends of words.
    """

    effect: Literal["squelch"]
    threshold_dbfs: Number = Field(ge=-96, le=0)
    hold_ms: Number = Field(ge=0, le=1000)

    def initializer(self) -> str:
        """Emit the opening level and time to wait before closing."""
        return f"voicechanger::Squelch{arguments(self.threshold_dbfs, self.hold_ms)}"


ToneStage = Union[
    BitCrusher,
    SampleRateReducer,
    BandPass,
    SoftClip,
    Tremolo,
    ResonantFilter,
    Compressor,
    NoiseInjection,
    Squelch,
]
