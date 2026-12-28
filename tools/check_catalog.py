"""Check translation coverage and printf arguments without running the UI."""
from pathlib import Path
import re

ui = Path(__file__).resolve().parents[1] / "src" / "ui"
keys = set()
spec = re.compile(r"%(?:%|[-+0#]*\d*(?:\.\d+)?(?:ll|l|z|I64)?[diuoxXfFeEgGcs])")
for line in (ui / "messages.inl").read_text(encoding="utf-8").splitlines():
    if not line or line.startswith(("#", "//")):
        continue
    entry = re.fullmatch(r'ENTRY\((\w+), "(.*?)", "(.*?)"\)', line)
    if not entry:
        raise SystemExit(f"Malformed translation {line}")
    key, en, es = entry.groups()
    if key in keys or not en or not es or spec.findall(en) != spec.findall(es):
        raise SystemExit(f"Invalid translation {key}")
    if en.partition("###")[2] != es.partition("###")[2]:
        raise SystemExit(f"Translated widget ID in {key}")
    keys.add(key)

src = ui.parent
for path in [*ui.glob("gui*.cc"), src / "canvas" / "optimize.cc",
             src / "canvas" / "selection" / "selection_frame.cc",
             *src.joinpath("render").glob("*.cc"),
             *src.joinpath("platform").glob("*.cc"),
             *src.joinpath("canvas").rglob("*.cc"),
             *src.joinpath("app").glob("*.cc"),
             *src.joinpath("persistence").glob("*.cc")]:
    for line_number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if line.lstrip().startswith("//"):
            continue
        if re.search(r'(?:milton_die_gracefully|platform_dialog(?:_yesno(?:cancel)?)?)\s*\(\s*"|ImGui::TextColored\([^,]+,\s*"[A-Za-z]', line):
            raise SystemExit(f"Untranslated dialog or message in {path.name} line {line_number}")
        if re.search(r'ImGui::(?:SetTooltip|MenuItem|TextWrapped|Button|Checkbox)\("[A-Za-z]{2}', line):
            if '"English"' not in line and '"Español"' not in line:
                raise SystemExit(f"Untranslated UI string in {path.name} line {line_number}")
print(f"Checked {len(keys)} message pairs")
