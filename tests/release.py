"""Exercise the desktop release CLI with synthetic assets and temporary OpenSSL keys."""
from base64 import b64encode
from hashlib import sha256
from pathlib import Path
from tempfile import TemporaryDirectory
import json
import subprocess
import sys


def openssl(*args):
    return subprocess.check_output(["openssl", *args])


def run(*args, success=True):
    result = subprocess.run([sys.argv[1], *args], capture_output=True, text=True, timeout=10)
    if (result.returncode == 0) != success:
        raise RuntimeError(f"Unexpected release result for {args[0]}: {result.stderr}")


with TemporaryDirectory() as temp:
    root = Path(temp)
    key = root / "ephemeral"
    openssl("genpkey", "-algorithm", "Ed25519", "-out", key)
    public = b64encode(openssl("pkey", "-in", key, "-pubout", "-outform", "DER")[-32:]).decode()
    digest = sha256(public.encode()).hexdigest()
    assets = [
        ("linux", "x86_64", "x64", "linux_appimage", ".AppImage"),
        ("windows", "AMD64", "x64", "windows_setup_exe", ".exe"),
        ("macos", "arm64", "arm64", "macos_dmg", ".dmg"),
    ]
    inputs = []
    for target, architecture, arch, fmt, suffix in assets:
        source = root / ("example package" + suffix)
        source.write_bytes(("test fixture " + target).encode())
        report = root / (target + ".txt")
        report.write_text(f"target={target}\narchitecture={architecture}\nconfiguration=Release\n"
                          f"version=1.2.3\nupdate_key_sha256={digest}\n")
        inputs.extend((source, report))

    # A partial preparation must never yield a publishable manifest.
    run("prepare", root / "duplicate", *inputs, *inputs[:2], success=False)
    run("finalize", root / "duplicate", public, success=False)
    run("prepare", root / "wrong-format", inputs[2], inputs[1], success=False)
    for field, replacement in [("1.2.3", "1.2.4"), ("Release", "Debug"), (digest, ""), (digest, "0" * 64),
                               ("arm64", "unknown"), ("macos", "ios")]:
        bad = root / "bad.txt"
        bad.write_text(inputs[-1].read_text().replace(field, replacement))
        run("prepare", root / ("bad-" + field + replacement), *inputs[:-1], bad, success=False)

    work = root / "candidate"
    run("prepare", work, *inputs)
    run("prepare", work, *inputs, success=False)
    output = work / "packages"
    manifest = output / "update-manifest.json"
    run("finalize", work, public, success=False)
    for i, (target, architecture, arch, fmt, suffix) in enumerate(assets):
        data = inputs[i * 2].read_bytes()
        payload = work / f"{target}-{arch}.payload"
        expected = "\n".join(("huxerui-update-v1", "1.2.3", target, arch, fmt, sha256(data).hexdigest(), str(len(data))))
        assert payload.read_bytes() == expected.encode()
        signature = openssl("pkeyutl", "-sign", "-rawin", "-inkey", key, "-in", payload)
        payload.with_suffix(".sig").write_bytes(b64encode(signature) + b"\r\n")

    run("finalize", work, b64encode(bytes(32)).decode(), success=False)
    extra = output / "unlisted.exe"
    extra.write_bytes(b"unlisted")
    run("finalize", work, public, success=False)
    extra.unlink()
    payload = work / "linux-x64.payload"
    original = payload.read_bytes()
    payload.write_bytes(original + b"\n")
    run("finalize", work, public, success=False)
    payload.write_bytes(original)
    linux, = output.glob("*.AppImage")
    data = linux.read_bytes()
    linux.write_bytes(data + b"changed")
    run("finalize", work, public, success=False)
    linux.write_bytes(data)
    signed = work / "macos-arm64.sig"
    signature = signed.read_bytes()
    signed.write_bytes((work / "windows-x64.sig").read_bytes())
    run("finalize", work, public, success=False)
    signed.write_bytes(signature)
    assert not manifest.exists()
    assert not (output / "SHA256SUMS").exists() and not list(output.glob("*.sig"))
    run("finalize", work, public)
    run("finalize", work, public, success=False)
    result = json.loads(manifest.read_bytes())
    assert result["schema_version"] == 1 and result["version"] == "1.2.3" and result["channel"] == "stable"
    assert len(result["assets"]) == len(assets)
    packages = {"ariamist-1.2.3-linux-x86_64.AppImage", "ariamist-1.2.3-windows-x86_64.exe",
                "ariamist-1.2.3-macos-arm64.dmg"}
    assert {p.name for p in output.iterdir()} == (
        packages | {name + ".sig" for name in packages} | {"update-manifest.json", "SHA256SUMS"})
    sums = "".join(f"{sha256((output / name).read_bytes()).hexdigest()}  {name}\n" for name in sorted(packages))
    assert (output / "SHA256SUMS").read_bytes() == sums.encode()
    for item in result["assets"]:
        package, = [file for file in output.iterdir() if file.name == item["url"].split("/")[-1]]
        assert item["url"] == "https://github.com/ariamist/ariamist/releases/download/v1.2.3/" + package.name
        assert item["sha256"] == sha256(package.read_bytes()).hexdigest()
        assert item["size"] == package.stat().st_size
        message = work / (item["platform"] + "-" + item["arch"] + ".sig")
        assert item["ed25519_sig"] == message.read_text().strip()
        assert (output / (package.name + ".sig")).read_bytes() == (item["ed25519_sig"] + "\n").encode()
    print("Verified release metadata, target separation, package integrity and detached signatures")
