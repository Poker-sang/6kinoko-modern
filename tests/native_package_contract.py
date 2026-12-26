"""Package synthetic runtime files and check the engine/SDK distribution boundary."""
import hashlib
import json
from pathlib import Path, PurePosixPath
import subprocess
import sys
import zipfile

repo = Path(__file__).resolve().parents[1]
root = Path(sys.argv[1]).resolve()
root.mkdir(parents=True, exist_ok=False)
runtime = root / "runtime"
output = root / "package"
command = [
    sys.executable, str(repo / "tools/package_native.py"),
    "--runtime", str(runtime), "--platform", "windows-x64", "--output", str(output),
]

fixture = b"synthetic packaging fixture, not executable"
for name in (
    "kinoko_modern_gpu.exe", "kinoko_gpu_transfer_contract.exe",
    "fonts/NotoSansCJKjp-Regular.otf", "fonts/LICENSE", "shaders/sprite.vert.dxbc",
    "6kinoko_a.dat", "input-actions.cfg",
):
    path = runtime / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(fixture)

# The same output path must be usable once the missing shader is built.
missing = subprocess.run(command, cwd=repo, capture_output=True)
assert missing.returncode != 0 and b"sprite.frag.dxbc" in missing.stderr
(runtime / "shaders/sprite.frag.dxbc").write_bytes(fixture)
subprocess.run(command, cwd=repo, check=True)

archive = next(output.glob("*.zip"))
forbidden = {
    "mod_author.py", "mod_reference.py", "mod_manager.py", "mod_session.py", "act_map_edit.py",
    "Choose-Mod-Stage.cmd", "Launch-Mods.cmd", "Install-Mod.cmd", "input-actions.cfg",
}
with zipfile.ZipFile(archive) as bundle:
    manifest = json.loads(bundle.read(f"{archive.stem}/manifest.json"))
    hashes = {}
    for entry in bundle.infolist():
        path = PurePosixPath(entry.filename).relative_to(archive.stem)
        assert path.name not in forbidden and path.suffix.lower() != ".dat", path
        if entry.is_dir() or path.as_posix() == "manifest.json":
            continue
        hashes[path.as_posix()] = hashlib.sha256(bundle.read(entry)).hexdigest()
    assert manifest["files"] == hashes
    assert hashes["LICENSE"] == hashlib.sha256((repo / "LICENSE").read_bytes()).hexdigest()
    assert "MODS.md" in hashes
    assert {path for path in hashes if path.startswith("config/")} == {
        "config/input-actions.classic.cfg", "config/input-actions.split.cfg",
    }

assert all((repo / path).is_file() for path in (
    "src/platform/mod_resources.cpp", "src/squirrel/mod_scripts.cpp",
    "tests/mod_resources_contract.cpp", "tests/mod_scripts_contract.cpp",
))
print("Game distribution excludes SDK and local data; native Mod interfaces retained")
