"""Stage exactly one platform's distributable files from its CI artifact."""

from pathlib import Path
import shutil
import sys

artifact = Path(sys.argv[1]).resolve(strict=True)
out = Path(sys.argv[2])
version, target = sys.argv[3:]
out.mkdir(parents=True, exist_ok=False)


def architecture():
    # Read the target, not the architecture of the Ubuntu upload runner.
    aliases = {"amd64": "x86_64", "x64": "x86_64", "aarch64": "arm64", "win32": "x86", "i686": "x86"}
    arches = set()
    for report in artifact.glob("build-*/ariamist-build.txt"):
        fields = dict(line.split("=", 1) for line in report.read_text().splitlines() if "=" in line)
        if fields.get("target") != target or fields.get("version") != version:
            raise SystemExit(f"Unexpected build report: {report}")
        raw = fields.get("architecture", "").lower()
        arches.add(aliases.get(raw, raw))
    allowed = {"wasm32", "wasm64"} if target == "web" else {"x86_64", "arm64", "x86"}
    if len(arches) != 1 or not arches <= allowed:
        raise SystemExit(f"Expected one supported {target} architecture, got {sorted(arches)}")
    return arches.pop()


def copy(src: Path, arch: str, suffix: str):
    if not src.is_file() or not src.stat().st_size:
        raise SystemExit(f"Missing or empty {target} package: {src.name}")
    dest = out / f"ariamist-{version}-{target}-{arch}{suffix}"
    shutil.copy2(src, dest)
    print(f"{dest.name} {dest.stat().st_size}")


if target == "android":
    for abi, arch in (("arm64-v8a", "arm64"), ("x86_64", "x86_64")):
        src = artifact / f"ariamist-{abi}-release.apk"
        suffix = "" if src.is_file() else "-unsigned"
        copy(artifact / f"ariamist-{abi}-release{suffix}.apk", arch, f"{suffix}.apk")
elif target == "web":
    copy(artifact / "application.tar.gz", architecture(), ".tar.gz")
elif target in ("windows", "linux", "macos"):
    arch = architecture()
    patterns = {"windows": ["*-Setup-*.exe"], "linux": ["*.deb", "*.rpm"], "macos": ["*.dmg"]}
    for pattern in patterns[target]:
        matches = list(artifact.glob(pattern))
        if len(matches) != 1:
            raise SystemExit(f"Expected one {target} package matching {pattern}, found {len(matches)}")
        copy(matches[0], arch, matches[0].suffix)
else:
    raise SystemExit(f"No release packages for {target}")
