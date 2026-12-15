"""Check the manifest and generated C++ for filters that store audio."""

import unittest

from pydantic import ValidationError

from voicechanger.pipeline import PipelineEngine

FLANGER = {"effect": "flanger", "rateHz": 0.5, "depthMs": 3, "wet": 0.5}
DELAY = {
    "effect": "multi_tap_delay",
    "tapMs": [1, 500],
    "gains": [0.5, 0.25],
    "dry": 1,
}
GRANULAR = {"effect": "granular", "grainMs": 40, "scatterMs": 100, "wet": 0.75}
CONVOLUTION = {"effect": "convolution", "impulse": [0.25, -0.5, 0.125]}
SHIFT = {"effect": "frequency_shift", "shiftHz": -37}


def _pipeline(*stages: object) -> PipelineEngine:
    return PipelineEngine.model_validate({"layers": [{"gain": 1, "stages": stages}]})


class DelayTest(unittest.TestCase):
    """Keep the file format, C++ controls and stage order in sync."""

    def test_filters(self) -> None:
        """Every filter can act on either the microphone or an earlier effect."""
        for stage, expression in [
            (FLANGER, "Flanger{0.5f, 3.0f, 0.5f}"),
            (DELAY, "MultiTapDelay<500>{{1.0f, 500.0f}, {0.5f, 0.25f}, 1.0f}"),
            (GRANULAR, "Granular{40.0f, 100.0f, 0.75f}"),
            (CONVOLUTION, "Convolution{0.25f, -0.5f, 0.125f}"),
            (SHIFT, "FrequencyShift{-37.0f}"),
        ]:
            with self.subTest(stage=stage):
                pipeline = _pipeline(stage)
                self.assertEqual(
                    pipeline.layers[0].stages[0].model_dump(mode="json", by_alias=True),
                    stage,
                )
                self.assertEqual(
                    {source.name for source in pipeline.sources()},
                    {
                        "VoicePipeline.h",
                        "SpeechAnalysis.h",
                        "VoiceEffects.h",
                        "DelayEffects.h",
                    },
                )
                chain = _pipeline({"effect": "dry"}, stage)
                self.assertIn("Dry{}, voicechanger::" + expression, chain.initializer())

    def test_delay_storage(self) -> None:
        """Round up only the longer tap after conversion to float32."""
        for taps, size in [([12.25, 2], 13), ([1, 12.00000001], 12), ([1, 1], 1)]:
            with self.subTest(taps=taps):
                code = _pipeline(DELAY | {"tapMs": taps}).initializer()
                self.assertIn(f"MultiTapDelay<{size}>", code)

    def test_limits(self) -> None:
        """Keep the largest legal buffers and both signs of the offset."""
        pipeline = _pipeline(
            FLANGER | {"rateHz": 5, "depthMs": 10, "wet": 0},
            GRANULAR | {"grainMs": 100, "scatterMs": 200, "wet": 1},
            CONVOLUTION | {"impulse": [1, -1] * 64},
            SHIFT | {"shiftHz": 2000},
        )
        self.assertIn(
            "Convolution{" + "1.0f, -1.0f, " * 63 + "1.0f, -1.0f}",
            pipeline.initializer(),
        )
        _pipeline(
            FLANGER | {"rateHz": 0.05, "depthMs": 0.1, "wet": 1},
            GRANULAR | {"grainMs": 5, "scatterMs": 1, "wet": 0},
            CONVOLUTION | {"impulse": [1]},
            SHIFT | {"shiftHz": -2000},
        )

    def test_invalid_settings(self) -> None:
        """Reject bad times, unmatched taps and malformed impulse responses."""
        for stage in [
            FLANGER | {"rateHz": 0},
            FLANGER | {"depthMs": 10.001},
            FLANGER | {"wet": 1.01},
            DELAY | {"tapMs": [0, 100]},
            DELAY | {"tapMs": [100, 501]},
            DELAY | {"tapMs": [1]},
            DELAY | {"gains": [0.5, 0.5, 0.5]},
            DELAY | {"gains": [True, 1]},
            DELAY | {"dry": -0.01},
            GRANULAR | {"grainMs": 4.9},
            GRANULAR | {"scatterMs": 201},
            GRANULAR | {"wet": "1"},
            CONVOLUTION | {"impulse": []},
            CONVOLUTION | {"impulse": [1] * 129},
            CONVOLUTION | {"impulse": [1, -1.1]},
            CONVOLUTION | {"impulse": [float("nan")]},
            SHIFT | {"shiftHz": -2001},
            SHIFT | {"shiftHz": 2001},
            SHIFT | {"shiftHz": True},
            SHIFT | {"wet": 0},
        ]:
            with self.subTest(stage=stage), self.assertRaises(ValidationError):
                _pipeline(stage)
