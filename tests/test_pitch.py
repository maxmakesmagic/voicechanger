"""Check musical effects in generated pipelines and firmware."""

import unittest

from pydantic import ValidationError

from voicechanger.pipeline import PipelineEngine

FORMANT = {"effect": "formant_shift", "ratio": 0.8}
QUANTIZER = {"effect": "pitch_quantizer", "strength": 1}
HARMONY = {"effect": "harmony", "semitones": 7, "mix": 0.4}
DRY = {"effect": "dry"}


def _layer(*stages: object) -> dict[str, object]:
    return {"gain": 1, "stages": list(stages)}


class PitchTest(unittest.TestCase):
    """Check the settings that select and tune each pitch effect."""

    def test_generated_stages(self) -> None:
        """Keep original JSON numbers and emit C++ float arguments."""
        for stage, expected in [
            (FORMANT, "FormantShift{0.800000011920929f}"),
            (QUANTIZER, "PitchQuantizer{1.0f}"),
            (HARMONY, "Harmony{7.0f, 0.4000000059604645f}"),
        ]:
            with self.subTest(stage=stage):
                params = {"layers": [_layer(stage), _layer(DRY)]}
                engine = PipelineEngine.model_validate(params)
                self.assertEqual(engine.model_dump(mode="json", by_alias=True), params)
                self.assertIn("voicechanger::" + expected, engine.initializer())
                files = {path.name for path in engine.sources()}
                self.assertIn("PitchEffects.h", files)
                self.assertIn("VoiceEffects.h", files)
                if stage != FORMANT:
                    self.assertIn("PitchShiftFFT.cpp", files)
                    self.assertIn("PitchShiftFFT.h", files)

    def test_position_and_latency(self) -> None:
        """Use one delayed processor, first in its layer."""
        shift = {"effect": "pitch_shift", "ratio": 1.5}
        for stage in [FORMANT, QUANTIZER, HARMONY]:
            for layers in [
                [_layer(DRY, stage)],
                [_layer(stage), _layer(shift)],
                [_layer(stage), _layer(HARMONY)],
            ]:
                with self.subTest(layers=layers), self.assertRaises(ValidationError):
                    PipelineEngine.model_validate({"layers": layers})

    def test_parameter_bounds(self) -> None:
        """Reject bad settings at the same limits as the native stages."""
        for stage, key, low, high in [
            (FORMANT, "ratio", 0.5, 2),
            (QUANTIZER, "strength", 0, 1),
            (HARMONY, "semitones", -12, 12),
            (HARMONY, "mix", 0, 1),
        ]:
            for endpoint in [low, high]:
                layer = _layer({**stage, key: endpoint})
                PipelineEngine.model_validate({"layers": [layer]})
            for value in [low - 0.01, high + 0.01, "1", True, float("nan")]:
                with (
                    self.subTest(stage=stage, key=key, value=value),
                    self.assertRaises(ValidationError),
                ):
                    layer = _layer({**stage, key: value})
                    PipelineEngine.model_validate({"layers": [layer]})
