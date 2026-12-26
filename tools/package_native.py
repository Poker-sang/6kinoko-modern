"""Package a committed native build without proprietary DAT or running any code."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import zipfile

parser = argparse.ArgumentParser()
parser.add_argument("--runtime", type=Path, required=True)
parser.add_argument("--platform", choices=["linux-x64", "macos-universal", "windows-x64", "windows-x86"], required=True)
parser.add_argument("--output", type=Path, required=True)
parser.add_argument("--tests-passed", action="store_true", help="Record successful focused compatibility contracts, not gameplay")
args = parser.parse_args()
repo = Path(__file__).resolve().parent.parent
revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=repo, text=True).strip()
name = "6kinoko-modern-" + args.platform + "-" + revision[:8]
windows = args.platform.startswith("windows-")
suffix = ".exe" if windows else ""
archive_suffix = ".zip" if windows else ".tar.gz"
root = args.output / name
archive = args.output / (name + archive_suffix)
if root.exists() or archive.exists():
    raise SystemExit("Refusing to overwrite retained package")

if windows:
    extension = "dxbc"
    launchers = ("launch.cmd", "run-with-diagnostics.cmd")
elif args.platform == "macos-universal":
    extension = "msl"
    launchers = ("Launch.command", "Diagnose.command")
else:
    extension = "spv"
    launchers = ("launch.sh", "diagnose.sh")

# Package only published presets, never a developer's entire config directory.
executables = ("kinoko_modern_gpu" + suffix, "kinoko_gpu_transfer_contract" + suffix)
runtime_files = [
    *executables,
    "fonts/NotoSansCJKjp-Regular.otf",
    "fonts/LICENSE",
    f"shaders/sprite.vert.{extension}",
    f"shaders/sprite.frag.{extension}",
]
files = {relative: args.runtime / relative for relative in runtime_files}
files.update({
    "LICENSE": repo / "LICENSE",
    "config/input-actions.classic.cfg": repo / "config/input-actions.classic.cfg",
    "config/input-actions.split.cfg": repo / "config/input-actions.split.cfg",
    "MODS.md": repo / "docs/modern-platform/mods.md",
    "INPUT-ACTIONS.md": repo / "docs/modern-platform/input-actions.md",
})
if windows:
    files["replay_session.ps1"] = repo / "tools/replay_session.ps1"
    files["REPLAY.md"] = repo / "docs/modern-platform/replay.md"

# Do not reserve this revision's output directory for a build missing an input.
for source in files.values():
    if not source.is_file() or not source.stat().st_size:
        raise SystemExit("Missing required runtime file: " + str(source))
root.mkdir(parents=True)
for relative, source in files.items():
    destination = root / relative
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, destination)
for executable in executables:
    os.chmod(root / executable, 0o755)

if windows:
    for mode, filename in [("record", "Record-Replay.cmd"), ("play", "Play-Replay.cmd")]:
        (root / filename).write_text(
            '@echo off\ncd /d "%~dp0"\n'
            f'powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0replay_session.ps1" -Mode {mode}\n'
            'pause\n', encoding="ascii", newline="\r\n")

for trace, filename in enumerate(launchers):
    launcher = root / filename
    if windows:
        content = (
            '@echo off\nsetlocal\ncd /d "%~dp0"\n'
            f'set "KINOKO_TRACE={trace}"\n'
            'set "KINOKO_TRACE_VERBOSE=0"\nset "KINOKO_TRACE_FILTER="\n'
            'kinoko_modern_gpu.exe %*\n'
        )
    else:
        content = (
            '#!/bin/sh\ncd -- "$(dirname -- "$0")" || exit 1\n'
            f'export KINOKO_TRACE={trace}\n'
            'export KINOKO_TRACE_VERBOSE=0\nunset KINOKO_TRACE_FILTER\n'
            'exec ./kinoko_modern_gpu "$@"\n'
        )
    launcher.write_text(content, encoding="utf-8", newline="\r\n" if windows else "\n")
    os.chmod(launcher, 0o755)


(root / "README.txt").write_text(
    "6kinoko-modern / " + args.platform + "\nSource: " + revision + "\n\n"
    "Copy your original 6kinoko_a.dat, 6kinoko_b.dat and 6kinoko_c.dat into this folder, beside kinoko_modern_gpu.\n"
    "Original game data is not included. Keep shaders/ and fonts/ next to the executable.\n"
    "Launch with ./launch.sh on Linux, or Launch.command on macOS.\n"
    "Linux package targets Ubuntu 24.04 x86_64 or compatible newer systems with a Vulkan-capable graphics driver.\n"
    "macOS package contains Intel x86_64 and Apple Silicon arm64 code; Metal-capable macOS 14 or newer is targeted.\n"
    "The macOS build is unsigned/not notarized. Use the normal macOS Open confirmation for a trusted local build.\n"
    "The directory must be writable for saves. Run from an extracted folder, not inside the archive.\n"
    "Normal launch explicitly disables traces. Windows: launch.cmd; Linux: launch.sh; macOS: Launch.command.\n"
    "Diagnostics: run-with-diagnostics.cmd / diagnose.sh / Diagnose.command.\n"
    "Logs: retdec_trace.log on Windows; kinoko-trace.log on Linux/macOS, beside the executable.\n"
    "Optional hardware check: ./kinoko_gpu_transfer_contract verifies texture upload/readback without game data. Not executed in CI.\n"
    "This build is compiled and packaged; automated contracts do not establish gameplay validation.\n",
    encoding="utf-8")
for source in (repo / "third_party").rglob("*"):
    if source.is_file() and source.name.lower() in ["license", "license.txt", "copying", "copying.txt", "copyright"]:
        target = root / "licenses" / source.relative_to(repo / "third_party")
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
manifest = {"source_commit": revision, "platform": args.platform, "game_run": False,
            "tests_run": args.tests_passed, "original_dat_included": False, "files": {}}
for path in sorted(root.rglob("*")):
    if path.is_file():
        manifest["files"][path.relative_to(root).as_posix()] = hashlib.sha256(path.read_bytes()).hexdigest()
(root / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
if windows:
    with zipfile.ZipFile(archive, "x", zipfile.ZIP_DEFLATED) as output:
        for path in sorted(root.rglob("*")):
            if path.is_file():
                output.write(path, Path(name) / path.relative_to(root))
else:
    def modes(info):
        # Preserve executable permissions even when packaging on Windows.
        info.mode = 0o755 if info.isdir() or Path(info.name).name in (*executables, *launchers) else 0o644
        return info
    with tarfile.open(archive, "x:gz") as output:
        output.add(root, arcname=name, filter=modes)
print(archive)
