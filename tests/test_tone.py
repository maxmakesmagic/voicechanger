"""Check the settings and C++ constructors for the tone filters."""

import unittest

from pydantic import TypeAdapter, ValidationError

from voicechanger.tone import ToneStage

FILTER = TypeAdapter(ToneStage)


class ToneTest(unittest.TestCase):
    """Check each filter independently of the rest of its layer."""

    def test_constructors(self) -> None:
        """Preserve manifest numbers and use single precision in C++."""
        for settings, expected in [
            ({"effect": "bit_crusher", "bits": 8}, "BitCrusher{8}"),
            (
                {"effect": "sample_rate_reducer", "factor": 6},
                "SampleRateReducer{6}",
            ),
            (
                {"effect": "band_pass", "lowHz": 300, "highHz": 3400},
                "BandPass{300.0f, 3400.0f}",
            ),
            ({"effect": "soft_clip", "drive": 1.5}, "SoftClip{1.5f}"),
            (
                {"effect": "tremolo", "rateHz": 5, "depth": 0.6},
                "Tremolo{5.0f, 0.6000000238418579f}",
            ),
            (
                {"effect": "resonant_filter", "frequencyHz": 800, "q": 4},
                "ResonantFilter{800.0f, 4.0f}",
            ),
            (
                {"effect": "compressor", "thresholdDbfs": -18, "ratio": 4},
                "Compressor{-18.0f, 4.0f}",
            ),
            (
                {"effect": "noise_injection", "amount": 0.25},
                "NoiseInjection{0.25f}",
            ),
            (
                {"effect": "squelch", "thresholdDbfs": -42, "holdMs": 100},
                "Squelch{-42.0f, 100.0f}",
            ),
        ]:
            with self.subTest(settings=settings):
                stage = FILTER.validate_python(settings)
                self.assertEqual(stage.initializer(), "voicechanger::" + expected)
                self.assertEqual(stage.model_dump(by_alias=True), settings)

    def test_invalid_settings(self) -> None:
        """Reject values outside the DSP limits and indistinguishable cutoffs."""
        for settings in [
            {"effect": "bit_crusher", "bits": 1},
            {"effect": "bit_crusher", "bits": 17},
            {"effect": "bit_crusher", "bits": 8.0},
            {"effect": "sample_rate_reducer", "factor": True},
            {"effect": "sample_rate_reducer", "factor": 65},
            {"effect": "band_pass", "lowHz": 500, "highHz": 400},
            {"effect": "band_pass", "lowHz": 500, "highHz": 500.000001},
            {"effect": "band_pass", "lowHz": 39, "highHz": 400},
            {"effect": "soft_clip", "drive": 0},
            {"effect": "soft_clip", "drive": 33},
            {"effect": "tremolo", "rateHz": 0, "depth": 1},
            {"effect": "tremolo", "rateHz": 5, "depth": 1.01},
            {"effect": "resonant_filter", "frequencyHz": 800, "q": 0},
            {"effect": "resonant_filter", "frequencyHz": 16001, "q": 4},
            {"effect": "compressor", "thresholdDbfs": -97, "ratio": 4},
            {"effect": "compressor", "thresholdDbfs": -18, "ratio": 0.99},
            {"effect": "noise_injection", "amount": float("nan")},
            {"effect": "noise_injection", "amount": 1.01},
            {"effect": "squelch", "thresholdDbfs": 1, "holdMs": 100},
            {"effect": "squelch", "thresholdDbfs": -42, "holdMs": -1},
        ]:
            with self.subTest(settings=settings), self.assertRaises(ValidationError):
                FILTER.validate_python(settings)
