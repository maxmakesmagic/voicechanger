"""Filters that move, combine or replay samples from the current layer."""

from math import ceil
from typing import Annotated, Literal, Union

from pydantic import Field

from .stages import DelayFilter
from .validation import Number, arguments, float32

Mix = Annotated[Number, Field(ge=0, le=1)]
TapTime = Annotated[Number, Field(ge=1, le=500)]
Coefficient = Annotated[Number, Field(ge=-1, le=1)]


class Flanger(DelayFilter):
    """Sweep a hollow, synthetic sound through the voice.

    Try {"effect": "flanger", "rateHz": 0.4, "depthMs": 3, "wet": 0.5}.
    A copy of the voice trails the original by 0.2 to 3.2 milliseconds.
    As the delay changes, different notes cancel out. Increase `depthMs`
    to sweep further or `rateHz` to make more sweeps per second. A `wet`
    value of 0.5 mixes equal amounts for the strongest cancellations.
    """

    effect: Literal["flanger"]
    rate_hz: Number = Field(ge=0.05, le=5)
    depth_ms: Number = Field(ge=0.1, le=10)
    wet: Mix

    def initializer(self) -> str:
        """Emit the sweep speed, delay range and mix."""
        values = arguments(self.rate_hz, self.depth_ms, self.wet)
        return f"voicechanger::Flanger{values}"


class MultiTapDelay(DelayFilter):
    """Make two more voices repeat the same words at different times.

        {"effect": "multi_tap_delay", "tapMs": [80, 240], "gains": [0.5, 0.25], "dry": 1}

    The first copy arrives 80 milliseconds late at half amplitude and
    the second after 240 milliseconds at a quarter. Set `dry` to 0 for
    just the copies. A tap reads the input once, so neither copy echoes
    again. Longer delays make the voices easier to hear separately.
    """

    effect: Literal["multi_tap_delay"]
    tap_ms: tuple[TapTime, TapTime] = Field(strict=False)
    gains: tuple[Mix, Mix] = Field(strict=False)
    dry: Mix

    def initializer(self) -> str:
        """Size the shared history for the longer tap at board precision."""
        capacity_ms = ceil(float32(max(self.tap_ms)))
        return (
            f"voicechanger::MultiTapDelay<{capacity_ms}>{{{arguments(*self.tap_ms)}, "
            f"{arguments(*self.gains)}, {float32(self.dry)}f}}"
        )


class Granular(DelayFilter):
    """Break speech into overlapping fragments and shuffle their timing.

        {"effect": "granular", "grainMs": 40, "scatterMs": 100, "wet": 0.8}

    Each fragment, or grain, lasts 40 milliseconds. A new grain starts
    halfway through the last one and picks up the voice from as far as
    100 milliseconds back. Raise `scatterMs` to skip and repeat larger
    parts of words. Shorter grains give a finer flutter. Set `wet` to 1
    for fragments alone or lower it to bring back the original voice.
    """

    effect: Literal["granular"]
    grain_ms: Number = Field(ge=5, le=100)
    scatter_ms: Number = Field(ge=1, le=200)
    wet: Mix

    def initializer(self) -> str:
        """Emit the grain length, range of starting times and mix."""
        values = arguments(self.grain_ms, self.scatter_ms, self.wet)
        return f"voicechanger::Granular{values}"


class Convolution(DelayFilter):
    """Color a voice with the sound of a small object or speaker.

    Try {"effect": "convolution", "impulse": [0.25, 0.5, 0.25]}. Each
    number multiplies a sample, starting with the current one and stepping
    back in time. Adding these three samples softens sharp consonants.

    To model an object, use its response to a brief click, scaled between
    -1 and 1. Include up to 128 samples at 44.1 kHz, about 2.9 milliseconds.
    Lower the layer gain if the samples add up too loudly.
    """

    effect: Literal["convolution"]
    impulse: tuple[Coefficient, ...] = Field(min_length=1, max_length=128, strict=False)

    def initializer(self) -> str:
        """Emit the response samples from earliest to latest."""
        return f"voicechanger::Convolution{arguments(*self.impulse)}"


class FrequencyShift(DelayFilter):
    """Move every tone by the same number of hertz for an eerie voice.

    Try {"effect": "frequency_shift", "shiftHz": 37}. Tones at 200 and
    400 Hz move to 237 and 437 Hz. The higher tone is no longer twice
    the lower one, so the voice sounds out of tune with itself. Negative
    values shift down. Tones crossing zero turn upward again. Use 0 to
    leave the sound unchanged.
    """

    effect: Literal["frequency_shift"]
    shift_hz: Number = Field(ge=-2000, le=2000)

    def initializer(self) -> str:
        """Emit the signed frequency offset."""
        return f"voicechanger::FrequencyShift{{{float32(self.shift_hz)}f}}"


DelayStage = Union[Flanger, MultiTapDelay, Granular, Convolution, FrequencyShift]
