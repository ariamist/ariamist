"""Collect publishable packages from downloaded *-Release CI artifacts."""

from pathlib import Path
import shutil
import sys

artifacts = Path(sys.argv[1]).resolve(strict=True)
out = Path(sys.argv[2])
version = sys.argv[3]
out.mkdir(parents=True, exist_ok=True)

windows = sorted(artifacts.glob("windows-Release/**/*.exe"))
linux_deb = sorted(artifacts.glob("linux-Release/**/*.deb"))
linux_rpm = sorted(artifacts.glob("linux-Release/**/*.rpm"))
android_signed = sorted(artifacts.glob("android-Release/**/ariamist-*-release.apk"))
android_unsigned = sorted(artifacts.glob("android-Release/**/ariamist-*-release-unsigned.apk"))
web_bundle = sorted(artifacts.glob("web-Release/**/application.tar.gz"))
mac_dmg = sorted(artifacts.glob("macos-Release/**/*.dmg"))

missing = []
if not windows:
    missing.append("windows installer (.exe)")
if not linux_deb and not linux_rpm:
    missing.append("linux package (.deb or .rpm)")
if missing:
    raise SystemExit("Missing required release packages: " + ", ".join(missing))

copied = []


def copy(src: Path, name: str | None = None):
    dest = out / (name or src.name)
    if dest in copied:
        return
    shutil.copy2(src, dest)
    copied.append(dest)


for src in windows:
    copy(src)
for src in linux_deb + linux_rpm:
    copy(src)
for src in (android_signed or android_unsigned):
    if src.name.endswith("-release-unsigned.apk"):
        abi = src.name.removeprefix("ariamist-").removesuffix("-release-unsigned.apk")
        copy(src, f"ariamist-{version}-android-{abi}-unsigned.apk")
    else:
        abi = src.name.removeprefix("ariamist-").removesuffix("-release.apk")
        copy(src, f"ariamist-{version}-android-{abi}.apk")
for src in web_bundle[:1]:
    copy(src, f"ariamist-{version}-web.tar.gz")
for src in mac_dmg[:1]:
    copy(src)

for path in copied:
    print(f"{path.name} {path.stat().st_size}")
