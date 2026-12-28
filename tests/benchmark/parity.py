"""Compare settled exports from the same camera, with both surface precisions."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np

HERE = Path(__file__).resolve().parent
# Maximum RGB channel difference per pixel, in 8-bit output levels.
# Bound the mean and both tails. Stencil edge outliers are localized.
LIMITS = {
    "rect_pressure": (1, 2, 5),
    "opacity_layers": (3.5, 11, 12),
    "opacity_merged": (3.5, 11, 12),
    "masks": (1.2, 4, 45),
    "effects_layers": (1.2, 6, 9),
    "effects_merged": (1.2, 6, 9),
    "bristles": (1.5, 14, 45),
    "nightmare": (1.4, 8, 30),
}


def capture(exe, temp, name, backend, depth):
    path = temp / "frame.rgba"
    subprocess.run([exe, "--capture-parity", backend, HERE / f"TEST_{name}.mlt",
                    str(depth), path], check=True, stdout=subprocess.DEVNULL)
    pixels = np.fromfile(path, np.uint8).reshape(-1, 4)
    if not len(pixels) or np.ptp(pixels[:, :3], axis=0).max() < 20 or not np.all(pixels[:, 3] == 255):
        raise ValueError(f"Invalid export for {name} on {backend}")
    return pixels[:, :3]


def compare(label, a, b, limits, peak=255):
    if a.shape != b.shape:
        raise ValueError(f"Different frame sizes for {label}")
    error = np.abs(a.astype(np.int16) - b).max(axis=1)
    values = (error.mean(), *np.percentile(error, [99, 99.9]), error.max())
    print(label, *(f"{v:.3f}" for v in values), sep=",")
    if any(v > cap for v, cap in zip(values, (*limits, peak))):
        raise ValueError(f"Pixel tolerance exceeded for {label}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=Path("build/milton_tests.exe"
                        if sys.platform == "win32" else "build/milton_tests"))
    exe = parser.parse_args().exe.resolve()
    print("comparison,mean,p99,p99.9,peak")
    with tempfile.TemporaryDirectory() as folder:
        low = {}
        for depth in (8, 16):
            pairs = {}
            for name, limits in LIMITS.items():
                gl, vk = (capture(exe, Path(folder), name, b, depth)
                          for b in ("opengl", "vulkan"))
                if name.startswith("opacity") and depth == 16:
                    limits = (1, 2, 4)
                compare(f"{name}-{depth}", gl, vk, limits)
                for backend, image in (("gl", gl), ("vk", vk)):
                    if name.endswith("_layers"):
                        pairs[backend] = image
                    if name.endswith("_merged"):
                        compare(f"{backend}-{name}-{depth}", pairs[backend], image,
                                (.01, 1, 1), 2)
                    if name == "opacity_merged":
                        if depth == 8:
                            low[backend] = image
                        else:
                            compare(f"{backend}-opacity-precision", low[backend], image,
                                    (4, 12, 12) if backend == "gl" else (.6, 2, 2))


if __name__ == "__main__":
    main()
