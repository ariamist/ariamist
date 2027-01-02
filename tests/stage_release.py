"""Check each platform's release staging in isolation, without GitHub credentials."""

from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

script = Path(__file__).resolve().parents[1] / ".github/scripts/stage-release.py"


# Display names and publisher fields must not expose the internal application ID.
platform = Path(__file__).resolve().parents[1] / "platform"
for kind in ("Bundle", "Package"):
    wix = ET.parse(platform / f"windows/package/{kind}.wxs.in").find(f"{{*}}{kind}")
    assert wix.attrib["Name"] == wix.attrib["Manufacturer"] == "Ariamist"
    for shortcut in wix.findall(".//{*}Shortcut"):
        assert shortcut.attrib["Name"] == "Ariamist"
android = ET.parse(platform / "android/app/src/main/AndroidManifest.xml").find("application")
assert android.attrib["{http://schemas.android.com/apk/res/android}label"] == "Ariamist"
assert plistlib.loads((platform / "ios/App/Info.plist").read_bytes())["CFBundleDisplayName"] == "Ariamist"
assert "Name=Ariamist" in (platform / "linux/package/ariamist.desktop").read_text().splitlines()
assert "<title>Ariamist</title>" in (platform / "web/index.html.in").read_text(encoding="utf-8")


def check(target, files, expected, arches=()):
    with tempfile.TemporaryDirectory() as tmp:
        artifact = Path(tmp, "artifact")
        artifact.mkdir()
        for name in files + ["host.txt", "build-report.patch"]:
            (artifact / name).write_text(name)
        for i, arch in enumerate(arches):
            report = artifact / f"build-{i}" / "ariamist-build.txt"
            report.parent.mkdir()
            report.write_text(f"target={target}\nversion=1.2.3\narchitecture={arch}\n")
        out = Path(tmp, "staged")
        run = subprocess.run([sys.executable, script, artifact, out, "1.2.3", target],
                             capture_output=True, text=True)
        if expected is None:
            assert run.returncode != 0, (target, files)
        else:
            assert run.returncode == 0, run.stderr
            assert {p.name: p.read_text() for p in out.iterdir()} == expected, target


for target, raw, arch, files in [
    ("windows", "AMD64", "x86_64", ["ariamist-Setup-1.2.3.exe"]),
    ("windows", "ARM64", "arm64", ["ariamist-Setup-1.2.3.exe"]),
    ("linux", "x86_64", "x86_64", ["ariamist-1.2.3.deb", "ariamist-1.2.3.rpm"]),
    ("linux", "amd64", "x86_64", ["org.ariamist.app-1.2.3.deb", "org.ariamist.app-1.2.3.rpm"]),
    ("macos", "arm64", "arm64", ["ariamist-1.2.3.dmg"]),
]:
    expected = {f"ariamist-1.2.3-{target}-{arch}{Path(name).suffix}": name for name in files}
    check(target, files + ["application.tar.gz"], expected, [raw])
    check(target, files[:-1], None, [raw])
    check(target, files + ["extra-" + files[0]], None, [raw])
    check(target, files, None)
    check(target, files, None, ["x86_64", "arm64"])
    check(target, files, None, ["unknown"])

for suffix in ("", "-unsigned"):
    packages = {f"ariamist-1.2.3-android-{arch}{suffix}.apk": f"ariamist-{abi}-release{suffix}.apk"
                for abi, arch in (("arm64-v8a", "arm64"), ("x86_64", "x86_64"))}
    check("android", list(packages.values()), packages)
    check("android", list(packages.values())[:1], None)

check("web", ["application.tar.gz"], {"ariamist-1.2.3-web-wasm32.tar.gz": "application.tar.gz"}, ["wasm32"])
check("web", ["application.tar.gz"], None, ["AMD64"])
check("web", [], None, ["wasm32"])
check("ios", ["application.zip"], None)
