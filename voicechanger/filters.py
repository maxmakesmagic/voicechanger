"""Filters that can follow any stage, grouped by how they change the sound."""

from typing import Literal, Union

from pydantic import Field

from .delay import DelayStage
from .stages import Filter
from .tone import ToneStage
from .validation import Number, float32


class RingModulator(Filter):
    """Give a voice a metallic buzz by multiplying it by a repeating tone.

    Try {"effect": "ring_modulator", "frequencyHz": 74}. The tone repeats
    74 times per second. Lower the frequency toward 5 Hz to hear a slow
    flutter. The effect needs sound to work, so silence stays silent.

    Use this stage on the microphone or after another effect in the layer.
    """

    effect: Literal["ring_modulator"]
    frequency_hz: Number = Field(ge=1, le=5000)

    def initializer(self) -> str:
        """Emit the carrier frequency."""
        return f"voicechanger::RingMod{{{float32(self.frequency_hz)}f}}"


class Resonance(Filter):
    """Make the input ring by feeding a short echo back into itself.

    Try {"effect": "resonance", "delaySamples": 97, "feedback": 0.6}.
    At 44,100 samples per second the echo returns after about 2.2 ms.
    The echoes overlap and emphasize particular notes. Longer delays
    move those notes lower. Use this on speech or after another stage.

    A feedback of 0 removes the echo. Values closer to 1 or −1 make the
    ringing last longer. Negative values invert each echo and change
    which notes stand out.
    """

    effect: Literal["resonance"]
    delay_samples: int = Field(ge=1, le=256)
    feedback: Number = Field(ge=-0.95, le=0.95)

    def initializer(self) -> str:
        """Emit the delay length and feedback."""
        return f"voicechanger::Resonance{{{self.delay_samples}, {float32(self.feedback)}f}}"


FilterStage = Union[RingModulator, Resonance, ToneStage, DelayStage]
