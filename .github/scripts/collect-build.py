"""Collect only the selected CI build's reports and application files."""

from pathlib import Path
import os
import shutil
import subprocess
import tarfile
import zipfile

target = os.environ["TARGET"]
root = Path.cwd()
evidence = root / "evidence"
evidence.mkdir(exist_ok=True)
build = root / os.environ.get("BUILD_PATH", "build")
search = [build]
if target in {"ios", "android"}:
    search = [root / ".huxerui", root / "dist", root / "platform" / target]

found = 0
for tree in search:
    for report in sorted(tree.rglob("ariamist-build.txt")):
        info = dict(line.split("=", 1) for line in report.read_text().splitlines() if "=" in line)
        if info.get("target") != target:
            continue
        deps = report.with_name("ariamist-dependencies.txt")
        if not deps.is_file():
            raise RuntimeError(f"Missing dependency report for {target}")
        directory = evidence / f"build-{found}"
        directory.mkdir(exist_ok=True)
        shutil.copy2(report, directory)
        shutil.copy2(deps, directory)
        print(report.read_text(), deps.read_text())
        if info["modules"] != os.environ["MODULES"]:
            raise RuntimeError("Actual module setting differs from CI matrix")
        found += 1
if not found:
    raise RuntimeError(f"No CMake build report for {target}")

if target in {"linux", "windows", "web"}:
    if target == "web":
        files = [build / ("ariamist" + suffix) for suffix in [".html", ".js", ".wasm"]]
        files += list(build.glob("ariamist.*.js")) + list(build.glob("ariamist.*.png")) + list(build.glob("ariamist.*.svg"))
        files += list(build.glob("ariamist.data"))
    else:
        files = [build / ("ariamist.exe" if target == "windows" else "ariamist"), build / "ariamist.resources"]
        files += list(build.glob("*.dll"))
    with tarfile.open(evidence / "application.tar.gz", "w:gz") as package:
        for file in files:
            package.add(file, arcname=file.name)
elif target == "android":
    apk = root / "platform/android/app/build/outputs/apk/release/app-release-unsigned.apk"
    with zipfile.ZipFile(apk) as archive:
        for abi in ("x86_64", "arm64-v8a"):
            if f"lib/{abi}/libariamist.so" not in archive.namelist():
                raise RuntimeError(f"Missing Android library for {abi}")
    shutil.copy2(apk, evidence / "ariamist-release-unsigned.apk")
else:
    applications = [app for tree in search for app in tree.rglob("ariamist.app")
                    if (app / ("Contents/MacOS/ariamist" if target == "macos" else "ariamist")).is_file()]
    if not applications:
        raise RuntimeError(f"No application bundle for {target}")
    subprocess.run(["ditto", "-c", "-k", "--keepParent", applications[0], evidence / "application.zip"], check=True)
