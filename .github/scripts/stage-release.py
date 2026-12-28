"""Stage exactly one platform's distributable files from its CI artifact."""

from pathlib import Path
import shutil
import sys

artifact = Path(sys.argv[1]).resolve(strict=True)
out = Path(sys.argv[2])
version, target = sys.argv[3:]
out.mkdir(parents=True, exist_ok=False)


def copy(src: Path, name: str | None = None):
    if not src.is_file() or not src.stat().st_size:
        raise SystemExit(f"Missing or empty {target} package: {src.name}")
    dest = out / (name or src.name)
    shutil.copy2(src, dest)
    print(f"{dest.name} {dest.stat().st_size}")


if target == "android":
    for abi in ("arm64-v8a", "x86_64"):
        src = artifact / f"ariamist-{abi}-release.apk"
        suffix = "" if src.is_file() else "-unsigned"
        copy(artifact / f"ariamist-{abi}-release{suffix}.apk",
             f"ariamist-{version}-android-{abi}{suffix}.apk")
elif target == "web":
    copy(artifact / "application.tar.gz", f"ariamist-{version}-web.tar.gz")
elif target in ("windows", "linux", "macos"):
    patterns = {"windows": ["*-Setup-*.exe"], "linux": ["*.deb", "*.rpm"], "macos": ["*.dmg"]}
    for pattern in patterns[target]:
        matches = list(artifact.glob(pattern))
        if len(matches) != 1:
            raise SystemExit(f"Expected one {target} package matching {pattern}, found {len(matches)}")
        # Also normalize artifacts produced before the Linux CPack filename change.
        name = matches[0].name
        if name.startswith("org.ariamist.app-"):
            name = "ariamist-" + name.removeprefix("org.ariamist.app-")
        copy(matches[0], name)
else:
    raise SystemExit(f"No release packages for {target}")
