"""Verify vendored archives and their build copies. Update only from pinned upstream URLs."""
import argparse
import hashlib
import io
import json
import os
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import urllib.request
import zipfile

root = Path(__file__).resolve().parents[1]
lock = root / "dependencies.lock.json"
pins = json.loads(lock.read_text())
parser = argparse.ArgumentParser()
parser.add_argument("--update", choices=pins, help="After editing URL and commit, download and relock this dependency")
args = parser.parse_args()


def verify(name, pin):
    archive = root / "third_party" / (name + ".zip")
    if args.update == name:
        with urllib.request.urlopen(pin["url"]) as response:
            data = response.read()
        with zipfile.ZipFile(io.BytesIO(data)) as candidate:
            if candidate.testzip():
                raise SystemExit("Damaged dependency archive")
        pin["sha256"] = hashlib.sha256(data).hexdigest()
        archive.write_bytes(data)
        lock.write_text(json.dumps(pins, indent=2) + "\n")
    if hashlib.sha256(archive.read_bytes()).hexdigest() != pin["sha256"]:
        raise SystemExit(f"Unexpected modification to {archive}")
    target = root / "build" / "vendor" / (name + "-" + pin["sha256"][:12])
    with zipfile.ZipFile(archive) as z:
        files = {i.filename.split("/", 1)[1]: i for i in z.infolist() if not i.is_dir()}
        if target.is_symlink():
            raise SystemExit(f"Unexpected symlink {target}")
        if not target.exists():
            target.parent.mkdir(parents=True, exist_ok=True)
            for key, member in files.items():
                path = (target / key).resolve()
                if target.resolve() not in path.parents:
                    raise SystemExit("Unsafe archive path")
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(z.read(member))
        # Read ZIP members serially. Some Python versions share the seek
        # position when checking for overlapping entries.
        expected = {key: hashlib.sha256(z.read(member)).digest() for key, member in files.items()}

        # Directory enumeration plus bounded parallel reads keeps the full
        # content check usable on Windows and on mounted filesystems.
        def local_files():
            for folder, dirs, names in os.walk(target):
                for directory in dirs:
                    if os.path.islink(os.path.join(folder, directory)):
                        raise SystemExit(f"Unexpected symlink in {folder}")
                for filename in names:
                    yield Path(folder) / filename

        def check(path):
            key = path.relative_to(target).as_posix()
            if path.is_symlink() or key not in files or hashlib.sha256(path.read_bytes()).digest() != expected[key]:
                raise SystemExit(f"Modified dependency file {path}. Restore the pristine build/vendor copy.")
            return key

        with ThreadPoolExecutor(max_workers=8) as pool:
            found = set(pool.map(check, local_files()))
        if found != files.keys():
            raise SystemExit(f"Missing {name} files {sorted(files.keys() - found)[:5]}")
        license_file = root / "build" / (name + ".LICENSE")
        license_text = z.read(files["LICENSE.txt"])
        if not license_file.exists() or license_file.read_bytes() != license_text:
            license_file.write_bytes(license_text)


for dependency, metadata in pins.items():
    verify(dependency, metadata)
