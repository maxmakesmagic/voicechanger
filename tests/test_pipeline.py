"""Check the pipeline manifest grammar and its generated C++."""

import unittest

from voicechanger.pipeline import pipeline_initializer

DRY = {"effect": "dry"}
RING = {"effect": "ring_modulator", "frequencyHz": 74}
RESONANCE = {"effect": "resonance", "delaySamples": 97, "feedback": 0.5}
SERVO = {"effect": "servo", "minHz": 40, "maxHz": 4000}
SHUTDOWN = {"effect": "shutdown", "durationMs": 1000, "trigger": "speech.end"}
SPARK = {"effect": "spark", "durationMs": 5, "trigger": "speech.onset"}
HARMONIC = {"effect": "harmonic", "ratio": 0.25}
CHOIR = {"effect": "choir", "attackMs": 10, "releaseMs": 20, "gateDbfs": -60}
METALLIC = {
    "effect": "metallic",
    "ringHz": 50,
    "tapSamples": [1, 128],
    "feedback": [0.1, -0.5],
}


def _layer(*stages: object, gain: object = 1) -> dict[str, object]:
    return {"gain": gain, "stages": list(stages)}


class PipelineTest(unittest.TestCase):
    """Validate each layer before instantiating a pipeline."""

    def test_parallel_layers_and_series_stages(self) -> None:
        """Each layer begins with its own input and preserves the stage order."""
        layers = [_layer(DRY, gain=0.75), _layer(RING, RESONANCE, gain=0.25)]
        self.assertEqual(
            pipeline_initializer({"layers": layers}),
            "voicechanger::VoicePipeline{"
            "voicechanger::Layer{0.75f, voicechanger::Dry{}}, "
            "voicechanger::Layer{0.25f, voicechanger::RingMod{74.0f}, "
            "voicechanger::Resonance{97, 0.5f}}}",
        )

    def test_sources(self) -> None:
        """Translate speech triggers to enums and wrap standalone engines."""
        for stage, expression in [
            (SERVO, "Servo{40.0f, 4000.0f}"),
            (HARMONIC, "Harmonic{0.25f}"),
            (SHUTDOWN, "Shutdown{1000.0f, voicechanger::Trigger::End}"),
            (SPARK, "Spark{5.0f, voicechanger::Trigger::Onset}"),
            (
                SPARK | {"trigger": "speech.start"},
                "Spark{5.0f, voicechanger::Trigger::Start}",
            ),
            (CHOIR, "EngineStage{voicechanger::Choir{10.0f, 20.0f, -60.0f}}"),
            (METALLIC, "EngineStage{voicechanger::Metallic{"),
        ]:
            with self.subTest(stage=stage):
                result = pipeline_initializer({"layers": [_layer(stage, RING)]})
                self.assertIn("voicechanger::" + expression, result)

    def test_structure_and_limits(self) -> None:
        """Allow six layers and ten stages together at the upper limits."""
        layers = [_layer(RING, RING, RING, RING, gain=2), _layer(DRY, RING)]
        layers += [_layer(DRY)] * 4
        self.assertEqual(pipeline_initializer({"layers": layers}).count("Layer{"), 6)
        for invalid in [
            None,
            [],
            [None],
            [{"stages": [DRY]}],
            [_layer(DRY) | {"input": "other"}],
            [_layer(DRY) | {"stages": DRY}],
            [_layer()],
            [_layer(*[RING] * 5)],
            [_layer(DRY)] * 7,
            [_layer(RING, RING, RING, RING)] * 3,
            [_layer(DRY, gain=0), _layer(RING, gain=0)],
        ]:
            with self.subTest(layers=invalid), self.assertRaises(ValueError):
                pipeline_initializer({"layers": invalid})
        with self.assertRaises(ValueError):
            pipeline_initializer({"layers": layers, "output": "extra"})
        for gain in [-0.1, 2.1, True, "1", float("nan"), float("inf")]:
            with (
                self.subTest(gain=gain),
                self.assertRaisesRegex(ValueError, r"layers\[0\]"),
            ):
                pipeline_initializer({"layers": [_layer(DRY, gain=gain)]})

    def test_muted_layers(self) -> None:
        """Muted stages still need valid settings but add no latency or processing."""
        layers = [_layer(DRY), _layer(CHOIR, gain=0), _layer(HARMONIC, gain=0)]
        self.assertEqual(
            pipeline_initializer({"layers": layers}),
            pipeline_initializer({"layers": [_layer(DRY)]}),
        )
        layers.append(_layer(RING | {"frequencyHz": -5}, gain=0))
        with self.assertRaises(ValueError):
            pipeline_initializer({"layers": layers})

    def test_order_and_spectral_limit(self) -> None:
        """Reject replaced input and multiple spectral engines across branches."""
        for stage in [DRY, SERVO, SHUTDOWN, SPARK, HARMONIC, CHOIR, METALLIC]:
            with (
                self.subTest(stage=stage),
                self.assertRaisesRegex(ValueError, r"layers\[0\].stages\[1\].*first"),
            ):
                pipeline_initializer({"layers": [_layer(RING, stage)]})
        with self.assertRaisesRegex(ValueError, "only one spectral"):
            pipeline_initializer(
                {"layers": [_layer(CHOIR), _layer(CHOIR | {"effect": "oracle"})]}
            )
        pipeline_initializer({"layers": [_layer(CHOIR), _layer(METALLIC)]})

    def test_invalid_stages(self) -> None:
        """Reject unknown settings, wrong types and values outside the DSP bounds."""
        for stage in [
            None,
            {},
            {"effect": []},
            {"effect": "dry{}; unwanted()"},
            DRY | {"frequencyHz": 10},
            {"effect": "ring_modulator"},
            RING | {"frequencyHz": 0},
            RING | {"frequencyHz": 5001},
            RESONANCE | {"delaySamples": True},
            RESONANCE | {"delaySamples": 1.0},
            RESONANCE | {"delaySamples": 257},
            RESONANCE | {"feedback": -0.951},
            RESONANCE | {"feedback": float("nan")},
            SERVO | {"minHz": 39},
            SERVO | {"maxHz": 4001},
            SERVO | {"minHz": 500, "maxHz": 400},
            {"effect": "shutdown", "durationMs": 100},
            SHUTDOWN | {"trigger": []},
            SHUTDOWN | {"trigger": "speech.end}"},
            SHUTDOWN | {"durationMs": 9},
            SPARK | {"durationMs": 251},
            HARMONIC | {"ratio": 4.1},
            HARMONIC | {"ratio": True},
            CHOIR | {"gateDbfs": -97},
            METALLIC | {"feedback": [0.5, -0.5]},
        ]:
            with (
                self.subTest(stage=stage),
                self.assertRaisesRegex(ValueError, r"layers\[1\].stages\[0\]"),
            ):
                pipeline_initializer({"layers": [_layer(DRY), _layer(stage)]})
