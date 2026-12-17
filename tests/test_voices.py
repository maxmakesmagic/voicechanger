"""Exercise manifest validation, rendering and firmware pairing without a board."""

import copy
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import unittest
import wave
from pathlib import Path
from unittest.mock import patch

import json5

from voicechanger import ROOT
from voicechanger.catalogue import BOARDS, assemble, firmware
from voicechanger.demos import demos
from voicechanger.engines import MetallicEngine, SpectralEngine
from voicechanger.filters import RingModulator
from voicechanger.firmware import stage_sketch
from voicechanger.pipeline import PipelineEngine
from voicechanger.presets import MANIFEST, PASSTHROUGH, Voice, catalogue, host_header

RENDERER = Path(
    os.environ.get("VOICECHANGER_RENDERER", ROOT / "build/audio_example_renderer")
)


def manifest(name: str) -> dict:
    """Read a preset as editable data before validation."""
    path = ROOT / "voices" / name / "voice.json5"
    return json5.loads(path.read_text(encoding="utf-8"))


class VoiceTest(unittest.TestCase):
    """Test preset validation and catalogue output without a Teensy."""

    def setUp(self) -> None:
        """Create a temporary preset based on Foundry."""
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.directory = Path(work.name)
        self.path = self.directory / "example" / "voice.json5"
        self.path.parent.mkdir()
        self.doc = manifest("foundry")
        self.doc["id"] = self.path.parent.name

    def test_new_voice_only_needs_a_manifest(self) -> None:
        """A new preset must appear in the generated C++ header."""
        self.doc["parameters"]["ringHz"] = 90
        self.path.write_text(json.dumps(self.doc))
        header = host_header(catalogue(self.directory))
        self.assertIn('id == "example"', header)
        self.assertIn("90.0f", header)

    def test_engine_settings(self) -> None:
        """Choose a parameter model from the engine tag and preserve the JSON."""
        self.doc["parameters"]["feedback"] = [0.5, -0.25]
        self.path.write_text(json.dumps(self.doc))
        voice = Voice.read(self.path)
        self.assertIsInstance(voice.engine, MetallicEngine)
        self.assertEqual(voice.model_dump(mode="json", by_alias=True), self.doc)
        self.assertEqual(
            voice.expression,
            "voicechanger::Metallic{voicechanger::Metallic::Preset{"
            "52.0f, {79, 41}, {0.5f, -0.25f}}}",
        )
        choir = Voice.read(ROOT / "voices/choir/voice.json5")
        self.assertIsInstance(choir.engine, SpectralEngine)
        self.assertIn("spectral::Chord", choir.expression)
        self.assertIn("spectral::SmoothBass", choir.expression)
        self.assertIn("spectral::AlignedMix", choir.expression)

    def test_preverb_settings(self) -> None:
        """Keep the levels in range and use one microphone gate on the board."""
        doc = manifest("lich")
        voice = MANIFEST.validate_python(doc)
        stage_sketch(self.directory, voice)
        header = (self.directory / "SelectedVoice.h").read_text()
        self.assertIn(f"auto voice = {voice.expression};", header)
        self.assertIn("voicechanger::MicrophoneVoice engine{voice};", header)
        self.assertTrue((self.directory / "PreverbTables.h").is_file())
        for name, value in (("bassGain", -1), ("drySend", 1.1), ("outputGain", 0)):
            with self.subTest(name=name), self.assertRaises(ValueError):
                MANIFEST.validate_python(
                    doc | {"parameters": doc["parameters"] | {name: value}}
                )

    def test_spectral_recipe(self) -> None:
        """Combine independent choices without registering a new voice in code."""
        doc = manifest("choir")
        doc.update(id="example", name="Example")
        doc["parameters"].update(
            carrier={"type": "cluster", "frequenciesHz": [110, 220, 330]},
            bands="hold",
            mix={"type": "high_pass", "wet": 1, "consonants": 0.25},
        )
        self.path.write_text(json.dumps(doc))
        voice = Voice.read(self.path)
        self.assertEqual(
            voice.expression,
            "voicechanger::spectral::Processor<voicechanger::spectral::Cluster, "
            "voicechanger::spectral::HoldBands, voicechanger::spectral::HighPassMix>"
            "{2.0f, 48.0f, -51.0f, {110.0f, 220.0f, 330.0f}, {1.0f, 0.25f}}",
        )
        doc["name"] = "Different name"
        self.path.write_text(json.dumps(doc))
        self.assertEqual(Voice.read(self.path).expression, voice.expression)

    def test_spectral_limits(self) -> None:
        """Reject unsafe frequencies, missing settings and unknown components."""
        doc = manifest("choir")
        for change in [
            {"carrier": {"type": "noise", "frequenciesHz": []}},
            {"carrier": {"type": "chord", "frequenciesHz": [100, 150, 200]}},
            {"carrier": {"type": "cluster", "frequenciesHz": [200, 150, 40]}},
            {"carrier": {"type": "cluster", "frequenciesHz": [200, 150, True]}},
            {"bands": "choir"},
            {"mix": {"type": "high_pass", "wet": 1, "consonants": -0.1}},
            {"mix": {"type": "duck", "wet": 1, "dry": 0.5}},
            {"mix": doc["parameters"]["mix"] | {"dry": 2.1}},
        ]:
            with self.subTest(change=change), self.assertRaises(ValueError):
                MANIFEST.validate_python(
                    doc | {"parameters": doc["parameters"] | change}
                )

    def test_manifest_schema(self) -> None:
        """Make sure the generated schema describes the files in the catalogue."""
        schema = MANIFEST.json_schema()
        ring = schema["$defs"]["MetallicEngine"]["properties"]["ringHz"]
        self.assertEqual((ring["minimum"], ring["maximum"]), (1, 20000))
        tags = schema["discriminator"]
        self.assertEqual(tags["propertyName"], "engine")
        for voice in catalogue():
            self.assertIn(voice.engine_tag, tags["mapping"])
            doc = manifest(voice.id)
            self.assertEqual(voice.model_dump(mode="json", by_alias=True), doc)
            self.assertEqual(voice.preset()["parameters"], doc["parameters"])

    def test_comments_preserve_the_generated_voice(self) -> None:
        """Only the settings affect the renderer and firmware."""
        self.doc["description"] = "A // or /* inside a string is text."
        text = json.dumps(self.doc)
        self.path.write_text(text)
        original = catalogue(self.directory)
        self.path.write_text("// Keep the buzz low.\n" + text[:-1] + ", /* done */ }")
        annotated = catalogue(self.directory)
        self.assertEqual(annotated, original)
        self.assertEqual(host_header(annotated), host_header(original))

    def test_duplicate_parameters(self) -> None:
        """Reject duplicate keys before the JSON5 parser discards one value."""
        self.doc["parameters"]["ringHz"] = 52
        text = json.dumps(self.doc).replace(
            '"ringHz": 52', '"ringHz": 10, /* another value */ ringHz: 52'
        )
        self.path.write_text(text)
        with self.assertRaisesRegex(ValueError, 'Duplicate key "ringHz"'):
            Voice.read(self.path)

    def test_layered_voice(self) -> None:
        """The board and preview must select the same ordered chain of stages."""
        layers = [
            {"gain": 0.7, "stages": [{"effect": "dry"}]},
            {
                "gain": 0.25,
                "stages": [
                    {"effect": "ring_modulator", "frequencyHz": 50},
                    {"effect": "resonance", "delaySamples": 120, "feedback": 0.4},
                ],
            },
        ]
        self.doc.update(engine="pipeline", parameters={"layers": layers})
        self.path.write_text(json.dumps(self.doc))
        voice = Voice.read(self.path)
        assert isinstance(voice.engine, PipelineEngine)
        self.assertIsInstance(voice.engine.layers[1].stages[0], RingModulator)
        self.assertIn("voicechanger::VoicePipeline{", voice.expression)
        self.assertLess(
            voice.expression.index("RingMod{"), voice.expression.index("Resonance{")
        )
        self.assertIn(f"render({voice.expression});", host_header([voice]))
        stage_sketch(self.directory, voice)
        header = (self.directory / "SelectedVoice.h").read_text()
        self.assertIn(f"auto voice = {voice.expression};", header)
        self.assertIn("voicechanger::MicrophoneVoice engine{voice};", header)
        for name in ("SpeechAnalysis.h", "VoicePipeline.h", "VoiceEffects.h"):
            self.assertTrue((self.directory / name).is_file())
        self.assertNotIn("SpectralVoices.h", header)
        self.assertNotIn("Metallic.h", header)

    def test_firmware_files(self) -> None:
        """Only copy the headers that the selected engine needs."""
        common = {"VoiceControl.h", "VoiceStream.h", "SelectedVoice.h"}
        spectral = {"SpectralVoices.h", "VocoderProcessor.h", "MicrophoneGate.h"}
        for voice, headers, budget in [
            (PASSTHROUGH, {"PassThrough.h"}, "passthrough"),
            (
                Voice.read(ROOT / "voices/foundry/voice.json5"),
                {"Metallic.h", "MicrophoneGate.h"},
                "engine:metallic",
            ),
            (Voice.read(ROOT / "voices/choir/voice.json5"), spectral, "choir"),
        ]:
            with self.subTest(voice=voice.id):
                sketch = self.directory / voice.id
                stage_sketch(sketch, voice)
                self.assertTrue((sketch / f"{voice.id}.ino").is_file())
                self.assertEqual({p.name for p in sketch.glob("*.h")}, common | headers)
                self.assertEqual(voice.size_budget, budget)
                self.assertIn(
                    voice.expression, (sketch / "SelectedVoice.h").read_text()
                )

    def test_distinct_budgets(self) -> None:
        """Prevent a pipeline ID from selecting a shared engine budget."""
        for preset in (
            "foundry",
            "pitch-up",
            "pitch-down",
            "vocoder",
            "chorus",
            "lich",
        ):
            voice = Voice.read(ROOT / "voices" / preset / "voice.json5")
            self.assertEqual(voice.size_budget, f"engine:{voice.engine_tag}")
            self.doc.update(
                id=voice.engine_tag.replace("_", "-"),
                engine="pipeline",
                parameters={"layers": [{"gain": 1, "stages": [{"effect": "dry"}]}]},
            )
            pipeline = MANIFEST.validate_python(self.doc)
            self.assertEqual(pipeline.size_budget, pipeline.id)
            self.assertNotEqual(voice.size_budget, pipeline.size_budget)

    def test_pipeline_headers(self) -> None:
        """Share headers across layers and omit processors with zero gain."""
        layers = []
        for preset in ("foundry", "choir", "foundry"):
            source = manifest(preset)
            stage = {"effect": source["engine"], **source["parameters"]}
            layers.append({"gain": 0.25, "stages": [stage]})
        self.doc.update(engine="pipeline", parameters={"layers": layers})
        pipeline = {"VoicePipeline.h", "SpeechAnalysis.h", "Metallic.h"}
        for gain in (0, 0.25):
            layers[1]["gain"] = gain
            voice = MANIFEST.validate_python(self.doc)
            sketch = self.directory / str(gain)
            stage_sketch(sketch, voice)
            header = (sketch / "SelectedVoice.h").read_text()
            self.assertEqual(header.count('#include "Metallic.h"'), 1)
            self.assertEqual(voice.size_budget, "example")
            expected = pipeline.copy()
            if gain:
                expected.update({"VocoderProcessor.h", "SpectralVoices.h"})
            self.assertEqual({p.name for p in voice.engine.sources()}, expected)
            for name in expected:
                self.assertTrue((sketch / name).is_file())

    def test_effect_sources(self) -> None:
        """Compile source files separately and include only the selected headers."""
        for preset, files in [
            ("pitch-up", {"PitchShiftFFT.cpp", "PitchShiftFFT.h"}),
            ("chorus", {"StereoChorus.cpp", "StereoChorus.h", "FractionalDelayLine.h"}),
            ("vocoder", {"Vocoder.cpp", "Vocoder.h", "VocoderProcessor.h"}),
        ]:
            with self.subTest(preset=preset):
                voice = Voice.read(ROOT / "voices" / preset / "voice.json5")
                sketch = self.directory / voice.id
                stage_sketch(sketch, voice)
                self.assertEqual({path.name for path in voice.engine.sources()}, files)
                self.assertNotIn(".cpp", (sketch / "SelectedVoice.h").read_text())
                for name in files:
                    self.assertTrue((sketch / name).is_file())

    def test_original_parameters(self) -> None:
        """Reject values that the embedded effects cannot use."""
        for preset, invalid in [
            ("pitch-up", {"ratio": 0}),
            ("pitch-down", {"ratio": 1e-50}),
            ("pitch-up", {"ratio": 1e40}),
            ("vocoder", {"carrierHz": 39}),
            ("vocoder", {"noiseMix": 1.01}),
            ("vocoder", {"releaseMs": -1}),
            ("chorus", {"delayMs": 8, "depthMs": 8}),
            ("chorus", {"delayMs": 40, "depthMs": 7}),
            ("chorus", {"rateHz": 6}),
            ("chorus", {"wet": -0.01}),
        ]:
            with (
                self.subTest(preset=preset, invalid=invalid),
                self.assertRaises(ValueError),
            ):
                doc = manifest(preset)
                doc["parameters"].update(invalid)
                MANIFEST.validate_python(doc)

    def test_reject_invalid_manifests(self) -> None:
        """Reject malformed, unsupported and unstable presets."""
        for changes in [
            {"schema": 0},
            {"schema": True},
            {"schema": 1.0},
            {"engineVersion": True},
            {"description": "   "},
            {"name": "\x1c"},
            {"engine": "passthrough", "parameters": {}},
            {"engine": "choir"},
            {"engineVersion": 2},
            {"engine": "unknown"},
            {"revision": True},
            {"id": "../example"},
            {"id": "foundry"},
            {"assets": ["../recording.wav"]},
            {"parameters": {}},
        ]:
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                self.path.write_text(json.dumps(self.doc | changes))
                Voice.read(self.path)
        for changes in [
            {"ringHz": float("nan")},
            {"ringHz": "52"},
            {"ringHz": True},
            {"ring_hz": 52},
            {"tapSamples": [1.0, 2]},
            {"tapSamples": [2, 129]},
            {"tapSamples": [False, 1]},
            {"tapSamples": [1]},
            {"feedback": [0.5, -0.5]},
            {"feedback": [0.75, 0.2499999999]},
            {"feedback": [float("inf"), 0]},
        ]:
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                doc = copy.deepcopy(self.doc)
                doc["parameters"].update(changes)
                self.path.write_text(json.dumps(doc))
                Voice.read(self.path)
        spectral = manifest("choir")
        spectral["id"] = self.path.parent.name
        for key, value in [("gateDbfs", -97), ("attackMs", -1), ("releaseMs", 5001)]:
            doc = copy.deepcopy(spectral)
            doc["parameters"][key] = value
            self.path.write_text(json.dumps(doc))
            with self.subTest(key=key), self.assertRaises(ValueError):
                Voice.read(self.path)
        for raw in ['{"id":"example", "id":"example"}', " " * 16385]:
            self.path.write_text(raw)
            with self.assertRaises(ValueError):
                Voice.read(self.path)

    def test_missing_or_modified_firmware(self) -> None:
        """Reject missing images, changed bytes and mismatched settings."""
        board = "teensy40"
        voice = PASSTHROUGH
        path = self.directory / board / f"{voice.stem}-{board}.hex"
        path.parent.mkdir()
        with self.assertRaises(FileNotFoundError):
            firmware(voice, board, self.directory)
        path.write_bytes(b"image")
        info = voice.image_info(board)
        info["sha256"] = hashlib.sha256(path.read_bytes()).hexdigest()
        record = path.with_suffix(".json")
        record.write_text(json.dumps(info))
        path.write_bytes(b"changed")
        with self.assertRaises(ValueError):
            firmware(voice, board, self.directory)
        path.write_bytes(b"image")
        info["parameters"] = {"ringHz": 100}
        record.write_text(json.dumps(info))
        with self.assertRaises(ValueError):
            firmware(voice, board, self.directory)

    def test_renderer_with_old_presets(self) -> None:
        """Require a rebuild when the renderer contains stale presets."""
        stale = patch(
            "voicechanger.catalogue.subprocess.check_output", return_value=b"[]"
        )
        with (
            stale,
            self.assertRaisesRegex(ValueError, "rebuild audio_example_renderer"),
        ):
            assemble(RENDERER, self.directory, self.directory / "site")

    def test_catalogue(self) -> None:
        """Match each rendered preview to distinct firmware for both boards."""
        for voice in [*catalogue(), PASSTHROUGH]:
            for board in BOARDS:
                folder = self.directory / "firmware" / board
                folder.mkdir(parents=True, exist_ok=True)
                image = folder / f"{voice.stem}-{board}.hex"
                image.write_bytes(image.name.encode())
                image.with_suffix(".json").write_text(
                    json.dumps(
                        {
                            **voice.image_info(board),
                            "sha256": hashlib.sha256(image.read_bytes()).hexdigest(),
                            "bytes": {"FLASH": 10, "RAM1": 20, "RAM2": 30},
                        }
                    )
                )
        site = self.directory / "site"
        site.mkdir()
        stale = site / "retired-voice.hex"
        stale.touch()
        presets = catalogue()
        presets[0] = presets[0].model_copy(
            update={"name": 'A & "B"', "description": "<script>unsafe</script>"}
        )
        # Exercise every stage on a short phrase. The reference audio test
        # and the site build use the full recording.
        docs = self.directory / "docs"
        shutil.copytree(ROOT / "docs", docs)
        with (
            wave.open(str(ROOT / "docs/audio/source.wav")) as original_wav,
            wave.open(str(docs / "audio/source.wav"), "wb") as excerpt,
        ):
            excerpt.setparams(original_wav.getparams())
            excerpt.writeframes(original_wav.readframes(2 * 44100))

        # The catalogue job compares the actual WebAssembly module with the
        # desktop renderer. Keep the native tests independent of the cross-compiler.
        def write_module(voices: list[Voice], path: Path) -> None:
            self.assertEqual(voices, presets)
            path.write_bytes(b"test module")

        with (
            patch("voicechanger.catalogue.build_wasm", side_effect=write_module),
            patch("voicechanger.catalogue.ROOT", self.directory),
            patch("voicechanger.catalogue.catalogue", return_value=presets),
        ):
            assemble(RENDERER, self.directory / "firmware", site)
        self.assertFalse(stale.exists())
        voices = json.loads((site / "voices.json").read_text())["voices"]
        self.assertEqual(len(voices), len(presets) + 1)
        self.assertEqual(voices[0]["name"], presets[0].name)
        html = (site / "index.html").read_text()
        self.assertLess(
            html.index('id="passthrough"'), html.index(f'id="{presets[0].id}"')
        )
        (module,) = site.glob("voices-*.wasm")
        self.assertIn(f'data-wasm="{module.name}"', html)
        self.assertIn('src="player.js"', html)
        self.assertEqual(html.count('name="voice"'), len(voices))
        self.assertIn('id="record"', html)
        self.assertNotIn('href="voices.html"', html)
        legacy = (site / "voices.html").read_text()
        self.assertNotIn("<audio", legacy)
        self.assertIn('content="0; url=./"', legacy)
        self.assertIn("location.hash", legacy)
        self.assertIn('aria-label="A &amp; &#34;B&#34;"', html)
        self.assertIn("&lt;script&gt;unsafe&lt;/script&gt;", html)
        self.assertNotIn("<script>", html)
        self.assertEqual(html.count("<audio controls"), len(voices))
        self.assertIn('href="effects.html"', html)
        self.assertIn('href="install.html"', html)
        install = (site / "install.html").read_text()
        self.assertIn('href="./#passthrough"', install)
        effects = (site / "effects.html").read_text()
        self.assertIn('href="./"', effects)
        self.assertNotIn('href="voices.html"', effects)
        examples = demos(site / "effects.json")
        self.assertEqual(examples, demos())
        self.assertEqual(effects.count("<audio controls"), len(examples) + 1)
        self.assertNotIn("firmware/", effects)
        self.assertEqual(len(list((site / "firmware").iterdir())), len(voices) * 2)
        with wave.open(str(site / "audio/source.wav")) as source:
            frames = source.getnframes()
            original = source.readframes(frames)
        for demo in examples:
            path = f"audio/effects/{demo.id}.wav"
            self.assertIn(f'src="{path}"', effects)
            with wave.open(str(site / path)) as preview:
                self.assertEqual(preview.getframerate(), 44100)
                self.assertEqual(preview.getnchannels(), 1)
                samples = preview.readframes(frames)
                self.assertTrue(any(samples), demo.id)
                self.assertNotEqual(samples, original, demo.id)
        for voice in voices:
            self.assertEqual(html.count(f'src="{voice["preview"]}"'), 1)
            self.assertIn(f'href="{voice["preview"]}"', html)
            self.assertEqual({i["board"] for i in voice["images"]}, set(BOARDS))
            with wave.open(str(site / voice["preview"])) as preview:
                stereo = voice["engine"] in ("chorus", "preverb") or voice[
                    "parameters"
                ].get("chorus")
                self.assertEqual(preview.getnchannels(), 2 if stereo else 1)
                self.assertEqual(preview.getframerate(), 44100)
                self.assertEqual(preview.getsampwidth(), 2)
                self.assertTrue(any(preview.readframes(frames)))
                if voice["engine"] in (
                    "passthrough",
                    "pitch_shift",
                    "vocoder",
                    "chorus",
                ):
                    self.assertEqual(preview.getnframes(), frames)
                else:
                    self.assertGreaterEqual(preview.getnframes(), frames + 2 * 44100)
                    preview.setpos(preview.getnframes() - 4200)
                    self.assertFalse(any(preview.readframes(4200)))
            for image in voice["images"]:
                self.assertIn(f'download href="firmware/{image["file"]}"', html)
                data = (site / "firmware" / image["file"]).read_bytes()
                self.assertEqual(hashlib.sha256(data).hexdigest(), image["sha256"])
        self.assertTrue((site / "SHA256SUMS").is_file())
        result = subprocess.run(
            [RENDERER, "voice", "unknown", site / "audio/source.wav", site / "out.wav"],
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("unknown voice", result.stderr)
