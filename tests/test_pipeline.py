"""Check the pipeline manifest grammar and its generated C++."""

import unittest

from pydantic import ValidationError

from voicechanger.pipeline import PipelineEngine

PITCH = {"effect": "pitch_shift", "ratio": 1.25}
VOCODER = {
    "effect": "vocoder",
    "carrierHz": 110,
    "attackMs": 2,
    "releaseMs": 35,
    "noiseMix": 0.25,
    "gateDbfs": -60,
}
CHORUS = {"delayMs": 18, "depthMs": 8, "rateHz": 0.8, "wet": 0.6}
DRY = {"effect": "dry"}
RING = {"effect": "ring_modulator", "frequencyHz": 74}
RESONANCE = {"effect": "resonance", "delaySamples": 97, "feedback": 0.5}
SERVO = {"effect": "servo", "minHz": 40, "maxHz": 4000}
SHUTDOWN = {"effect": "shutdown", "durationMs": 1000, "trigger": "speech.end"}
SPARK = {"effect": "spark", "durationMs": 5, "trigger": "speech.onset"}
HARMONIC = {"effect": "harmonic", "ratio": 0.25}
SPECTRAL = {
    "effect": "spectral",
    "attackMs": 10,
    "releaseMs": 20,
    "gateDbfs": -60,
    "carrier": {"type": "noise"},
    "bands": "direct",
    "mix": {"type": "aligned", "wet": 1, "consonants": 0, "dry": 0.5},
}
METALLIC = {
    "effect": "metallic",
    "ringHz": 50,
    "tapSamples": [1, 128],
    "feedback": [0.1, -0.5],
}


def _render(params: dict[str, object]) -> str:
    return PipelineEngine.model_validate(params).initializer()


def _layer(*stages: object, gain: object = 1) -> dict[str, object]:
    return {"gain": gain, "stages": list(stages)}


class PipelineTest(unittest.TestCase):
    """Validate each layer before instantiating a pipeline."""

    def test_parallel_layers_and_series_stages(self) -> None:
        """Each layer begins with its own input and preserves the stage order."""
        layers = [_layer(DRY, gain=0.75), _layer(RING, RESONANCE, gain=0.25)]
        self.assertEqual(
            _render({"layers": layers}),
            "voicechanger::VoicePipeline{"
            "voicechanger::Layer{0.75f, voicechanger::Dry{}}, "
            "voicechanger::Layer{0.25f, voicechanger::RingMod{74.0f}, "
            "voicechanger::Resonance{97, 0.5f}}}",
        )

    def test_sources(self) -> None:
        """Translate speech triggers to enums and wrap engines."""
        for stage, expression in [
            (SERVO, "Servo{40.0f, 4000.0f}"),
            (HARMONIC, "Harmonic{0.25f}"),
            (SHUTDOWN, "Shutdown{1000.0f, voicechanger::Trigger::End}"),
            (SPARK, "Spark{5.0f, voicechanger::Trigger::Onset}"),
            (
                SPARK | {"trigger": "speech.start"},
                "Spark{5.0f, voicechanger::Trigger::Start}",
            ),
            (
                SPECTRAL,
                "EngineStage{voicechanger::spectral::Processor<voicechanger::spectral::Noise,",
            ),
            (METALLIC, "EngineStage{voicechanger::Metallic{"),
        ]:
            with self.subTest(stage=stage):
                result = _render({"layers": [_layer(stage, RING)]})
                self.assertIn("voicechanger::" + expression, result)

    def test_original_effects_in_layers(self) -> None:
        """Use mono processors before filters and stereo chorus on the final mix."""
        for stage in [PITCH, VOCODER, SPECTRAL]:
            params = {"layers": [_layer(stage, RING), _layer(DRY)], "chorus": CHORUS}
            engine = PipelineEngine.model_validate(params)
            code = engine.initializer()
            self.assertTrue(code.startswith("voicechanger::StereoOutput{"))
            self.assertIn("voicechanger::EngineStage{", code)
            self.assertIn("voicechanger::StereoChorus{", code)
            self.assertIn("StereoChorus.cpp", {p.name for p in engine.sources()})
            self.assertEqual(engine.model_dump(mode="json", by_alias=True), params)
            for other in [PITCH, VOCODER, SPECTRAL]:
                with (
                    self.subTest(stage=stage, other=other),
                    self.assertRaises(ValueError),
                ):
                    _render({"layers": [_layer(stage), _layer(other)]})
        with self.assertRaises(ValueError):
            _render({"layers": [_layer({"effect": "chorus", **CHORUS})]})

    def test_spectral_processors(self) -> None:
        """Select the new band operations and wrap a recording as an inline array."""
        cases = [
            ("freeze", {"type": "noise"}, "Noise"),
            ("smear", {"type": "filtered_noise", "cutoffHz": 800}, "FilteredNoise"),
            (
                "invert",
                {"type": "sawtooth", "frequencyHz": 110, "noiseMix": 0.25},
                "Sawtooth",
            ),
            (
                "delay",
                {"type": "sample_loop", "samples": [-32768, 16384] * 8, "noiseMix": 0},
                "SampleLoop<16>",
            ),
        ]
        for bands, carrier, name in cases:
            stage = SPECTRAL | {"carrier": carrier, "bands": bands}
            code = _render({"layers": [_layer(stage)]})
            self.assertIn(f"spectral::{name}", code)
            self.assertIn(f"spectral::{bands.title()}Bands", code)
        self.assertIn("{0.0f, {-1.0f, 0.5f", code)
        for samples in [[0] * 15, [0] * 2049, [32768] * 16, [True] * 16]:
            stage = SPECTRAL | {
                "carrier": {"type": "sample_loop", "samples": samples, "noiseMix": 0}
            }
            with self.assertRaises(ValueError):
                _render({"layers": [_layer(stage)]})
        duck = {"type": "duck", "wet": 1, "dry": 0, "ducking": 15}
        code = _render({"layers": [_layer(DRY), _layer(SPECTRAL | {"mix": duck})]})
        self.assertIn("WetDuckMix", code)

    def test_structure_and_limits(self) -> None:
        """Allow six layers and ten stages together at the upper limits."""
        layers = [_layer(RING, RING, RING, RING, gain=2), _layer(DRY, RING)]
        layers += [_layer(DRY)] * 4
        self.assertEqual(_render({"layers": layers}).count("Layer{"), 6)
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
                _render({"layers": invalid})
        with self.assertRaises(ValueError):
            _render({"layers": layers, "output": "extra"})
        for gain in [-0.1, 2.1, True, "1", float("nan"), float("inf")]:
            with (
                self.subTest(gain=gain),
                self.assertRaisesRegex(ValidationError, r"layers\.0\.gain"),
            ):
                _render({"layers": [_layer(DRY, gain=gain)]})

    def test_muted_layers(self) -> None:
        """Muted stages still need valid settings but add no latency or processing."""
        layers = [_layer(DRY), _layer(SPECTRAL, gain=0), _layer(HARMONIC, gain=0)]
        self.assertEqual(
            _render({"layers": layers}),
            _render({"layers": [_layer(DRY)]}),
        )
        layers.append(_layer(RING | {"frequencyHz": -5}, gain=0))
        with self.assertRaises(ValueError):
            _render({"layers": layers})

    def test_order_and_spectral_limit(self) -> None:
        """Reject replaced input and multiple spectral engines across branches."""
        for stage in [DRY, SERVO, SHUTDOWN, SPARK, HARMONIC, SPECTRAL, METALLIC]:
            with (
                self.subTest(stage=stage),
                self.assertRaisesRegex(ValidationError, r"stages\[1\].*first"),
            ):
                _render({"layers": [_layer(RING, stage)]})
        with self.assertRaisesRegex(ValueError, "at most one spectral"):
            _render(
                {"layers": [_layer(SPECTRAL), _layer(SPECTRAL | {"bands": "hold"})]}
            )
        _render({"layers": [_layer(SPECTRAL), _layer(METALLIC)]})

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
            SPECTRAL | {"gateDbfs": -97},
            METALLIC | {"feedback": [0.5, -0.5]},
        ]:
            with (
                self.subTest(stage=stage),
                self.assertRaises(ValidationError) as raised,
            ):
                _render({"layers": [_layer(DRY), _layer(stage)]})
            self.assertEqual(
                raised.exception.errors()[0]["loc"][:4], ("layers", 1, "stages", 0)
            )
