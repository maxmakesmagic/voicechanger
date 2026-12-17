# /// script
# requires-python = "==3.12.*"
# dependencies = ["numpy==2.2.6", "scipy==1.18.1"]
# ///
"""Generate the equalizer and stereo preverb filters for Lich."""

import argparse
from pathlib import Path

# uv installs these packages in the script environment, outside the project.
import numpy as np  # ty: ignore[import-not-found]
from scipy.signal import fftconvolve, firwin, firwin2, resample_poly  # ty: ignore[import-not-found]

RATE = 44100
HOP = 512
FACTOR = 4
FRONT = 26460  # The room starts 600 ms before the main voice.
# Both paths use these gains in dB at the geometric centers of the 24 bands.
EDGES = [
    30,
    55,
    80,
    100,
    130,
    160,
    200,
    250,
    320,
    400,
    500,
    640,
    800,
    1000,
    1250,
    1600,
    2000,
    2500,
    3200,
    4000,
    5000,
    6400,
    8000,
    10000,
    10700,
]
EQ = [
    1.052,
    0.555,
    -0.46,
    -1.677,
    1.799,
    3.648,
    -0.612,
    -0.003,
    -0.499,
    0.169,
    -0.255,
    -1.879,
    -2.536,
    -0.855,
    0.059,
    3.275,
    3.193,
    0.462,
    0.126,
    -3.776,
    0.057,
    2.687,
    7,
    6.964,
]


def equalizer() -> np.ndarray:
    """Build a linear-phase filter for the main path."""
    centers = np.sqrt(np.multiply(EDGES[:-1], EDGES[1:]))
    return firwin2(
        6145,
        np.r_[0, 22, centers, 10800, 11500, 22050],
        np.r_[0, 0.25, 10 ** (np.array(EQ) / 20), 0.6, 0, 0],
        fs=RATE,
    )


def stereo_room() -> np.ndarray:
    """Build a stereo impulse response with a 600 ms swell and a 1.6 s decay."""
    color = firwin2(
        4097,
        [
            0,
            30,
            55,
            100,
            160,
            250,
            410,
            600,
            1000,
            1650,
            2300,
            3000,
            4100,
            7000,
            10500,
            22050,
        ],
        [
            0,
            0.40,
            0.50,
            0.45,
            0.70,
            1.01,
            1.04,
            0.76,
            0.62,
            0.49,
            0.31,
            0.22,
            0.12,
            0.07,
            0.02,
            0,
        ],
        fs=RATE,
    )
    distance = np.arange(1, FRONT + 1) / RATE
    pre = np.exp(-0.25 * ((distance - 0.205) / 0.163) ** 2)
    pre *= np.clip((0.6 - distance) / 0.095, 0, 1) ** 2
    time = np.arange(70561) / RATE
    tail = np.exp(-2.76 * time) * np.clip((1.6 - time) / 0.15, 0, 1)
    rng = np.random.default_rng(419)
    channels = []
    for _ in range(2):
        early = rng.standard_normal(len(pre)) * pre
        late = rng.standard_normal(len(tail)) * tail
        early *= np.sqrt(0.70 / np.dot(early, early))
        late *= np.sqrt(0.30 / np.dot(late, late))
        response = np.r_[early[::-1], late]
        channels.append(fftconvolve(response, color, mode="same"))
    mid, side = channels
    return np.column_stack([mid + 1.04 * side, mid - 1.04 * side])


def kernels() -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Return lead, stereo room and sample rate conversion filters."""
    eq = equalizer()
    wet = stereo_room()
    # Fold the final linear EQ into both wet filters. The leading and
    # trailing samples of the room are already tapered to silence.
    wet = fftconvolve(wet, eq[:, None], mode="same", axes=0)
    wet = FACTOR * resample_poly(wet, 1, FACTOR, axis=0, window=("kaiser", 10))
    return eq[:, None], wet, firwin(129, 4790, fs=RATE, window=("kaiser", 8))


def pack(ir: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Pack each partition as signed 16-bit coefficients in CMSIS real FFT order."""
    padded = np.pad(ir, ((0, -len(ir) % HOP), (0, 0)))
    bins = np.fft.rfft(padded.reshape(-1, HOP, ir.shape[1]), n=2 * HOP, axis=1)
    packed = np.empty((len(bins), ir.shape[1], 2 * HOP))
    packed[:, :, 0] = bins[:, 0, :].real
    packed[:, :, 1] = bins[:, -1, :].real
    packed[:, :, 2::2] = bins[:, 1:-1, :].real.transpose(0, 2, 1)
    packed[:, :, 3::2] = bins[:, 1:-1, :].imag.transpose(0, 2, 1)
    scales = np.max(np.abs(packed), axis=-1) / 32767
    scales[scales == 0] = 1
    return np.rint(packed / scales[:, :, None]).astype(np.int16), scales


def tables() -> str:
    """Emit C++ tables that keep the large filter arrays in Teensy flash."""
    eq, wet, filt = kernels()

    def floats(row: np.ndarray) -> str:
        return ", ".join(f"{value:.9e}f" for value in row)

    lines = [
        "#pragma once",
        "#include <stdint.h>",
        "#ifdef __IMXRT1062__",
        "#define PREVERB_FLASH PROGMEM",
        "#else",
        "#define PREVERB_FLASH",
        "#endif",
        "namespace voicechanger::preverb {",
        f"constexpr unsigned front = {FRONT}, eqCenter = {len(eq) // 2};",
        f"constexpr float lowpass[] = {{{floats(filt)}}};",
    ]
    for label, ir in [("eq", eq), ("room", wet)]:
        packed, scales = pack(ir)
        parts, channels, size = packed.shape
        lines.append(f"constexpr unsigned {label}Parts = {parts};")
        lines.append(f"constexpr float {label}Scales[{parts}][{channels}] = {{")
        lines.extend("  {" + floats(row) + "}," for row in scales)
        lines.append("};")
        lines.append(
            f"static const int16_t {label}Kernels[{parts}][{channels}][{size}] PREVERB_FLASH = {{"
        )
        for part in packed:
            lines.append("{")
            for row in part:
                lines.append("{" + ",".join(map(str, row.tolist())) + "},")
            lines.append("},")
        lines.append("};")
    lines.extend(["} // namespace voicechanger::preverb", "#undef PREVERB_FLASH", ""])
    return "\n".join(lines)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    output = parser.parse_args().output
    text = tables()
    if not output.exists() or output.read_text(encoding="utf-8") != text:
        output.write_text(text, encoding="utf-8")
