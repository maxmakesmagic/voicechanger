"""Exercise manifest validation, rendering and firmware pairing without a board."""

import copy
import hashlib
import json
import subprocess
import sys
import tempfile
import unittest
import wave
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

from build_catalogue import BOARDS, assemble, firmware

from voices import PASSTHROUGH, Voice, catalogue, host_header


class VoiceTest(unittest.TestCase):
    """Test preset validation and catalogue output without a Teensy."""

    def setUp(self) -> None:
        """Create a temporary preset based on Foundry."""
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.directory = Path(work.name)
        self.path = self.directory / "example" / "voice.json"
        self.path.parent.mkdir()
        self.doc = json.loads((ROOT / "voices/foundry/voice.json").read_text())
        self.doc["id"] = self.path.parent.name

    def test_new_voice_only_needs_a_manifest(self) -> None:
        """A new preset must appear in the generated C++ header."""
        self.doc["parameters"]["ringHz"] = 90
        self.path.write_text(json.dumps(self.doc))
        header = host_header(catalogue(self.directory))
        self.assertIn('id == "example"', header)
        self.assertIn("90.0f", header)

    def test_reject_invalid_manifests(self) -> None:
        """Reject malformed, unsupported and unstable presets."""
        for changes in [
            {"schema": 0},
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
        spectral = json.loads((ROOT / "voices/choir/voice.json").read_text())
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
        stale = patch("build_catalogue.subprocess.check_output", return_value=b"[]")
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
        assemble(RENDERER, self.directory / "firmware", site)
        self.assertFalse(stale.exists())
        voices = json.loads((site / "voices.json").read_text())["voices"]
        self.assertEqual(len(voices), len(catalogue()) + 1)
        with wave.open(str(site / "audio/source.wav")) as source:
            frames = source.getnframes()
        for voice in voices:
            self.assertEqual({i["board"] for i in voice["images"]}, set(BOARDS))
            self.assertFalse(voice["hardwareTested"])
            with wave.open(str(site / voice["preview"])) as preview:
                self.assertEqual(preview.getnchannels(), 1)
                self.assertEqual(preview.getframerate(), 44100)
                self.assertEqual(preview.getsampwidth(), 2)
                self.assertTrue(any(preview.readframes(frames)))
                if voice["id"] == "passthrough":
                    self.assertEqual(preview.getnframes(), frames)
                else:
                    self.assertGreaterEqual(preview.getnframes(), frames + 2 * 44100)
                    preview.setpos(preview.getnframes() - 4200)
                    self.assertFalse(any(preview.readframes(4200)))
            for image in voice["images"]:
                data = (site / "firmware" / image["file"]).read_bytes()
                self.assertEqual(hashlib.sha256(data).hexdigest(), image["sha256"])
        for name in ("index.html", "voices.html", "install.html", "SHA256SUMS"):
            self.assertTrue((site / name).is_file(), name)
        result = subprocess.run(
            [RENDERER, "voice", "unknown", site / "audio/source.wav", site / "out.wav"],
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("unknown voice", result.stderr)


if __name__ == "__main__":
    RENDERER = Path(sys.argv.pop(1)).resolve()
    unittest.main()
