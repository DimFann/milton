"""Time each saved camera and zoom path from the repository root."""
import argparse
import csv
from pathlib import Path
from statistics import median
import subprocess
import sys

HERE = Path(__file__).resolve().parent


def profile(executable, backend, scene):
    result = subprocess.run(
        [executable, "--profile-blur-zoom", backend, scene],
        check=True, stdout=subprocess.PIPE, text=True,
    )
    lines = result.stdout.splitlines()
    start = lines.index("scale,submit_ms,settled_ms")
    rows = list(csv.reader(lines[start + 1:]))
    if len(rows) != 10 or rows[-1][0] != rows[0][0]:
        raise RuntimeError(f"Incomplete zoom path for {scene.name} on {backend}")
    return [(int(scale), float(submit), float(settled)) for scale, submit, settled in rows]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=Path("build/milton_tests.exe" if sys.platform == "win32"
                                                       else "build/milton_tests"))
    parser.add_argument("--backend", choices=["vulkan", "opengl", "both"], default="both")
    parser.add_argument("--runs", type=int, default=1)
    parser.add_argument("scenes", nargs="*", type=Path, help="Specific .mlt paths (default is all fixtures)")
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be positive")
    backends = ["vulkan", "opengl"] if args.backend == "both" else [args.backend]
    out = csv.writer(sys.stdout, lineterminator="\n")
    out.writerow(["scene", "backend", "operation", "scale", "zoom", "submit_ms", "settled_ms"])
    for scene in args.scenes or sorted(HERE.glob("TEST_*.mlt")):
        for backend in backends:
            trials = [profile(args.exe.resolve(), backend, scene.resolve()) for _ in range(args.runs)]
            for i, group in enumerate(zip(*trials)):
                scale, submit, settled = zip(*group)
                if len(set(scale)) > 1:
                    raise RuntimeError(f"Camera changed during benchmark of {scene.name}")
                operation = "first" if i == 0 else "return" if i == len(trials[0])-1 else "zoom"
                out.writerow([scene.name, backend, operation, scale[0], round(trials[0][0][0]/scale[0], 4),
                              median(submit), median(settled)])
            sys.stdout.flush()


if __name__ == "__main__":
    main()
