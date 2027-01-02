"""Test a disposable Linux installation. Only --relaunch executes an explicit local AppImage."""
from base64 import b64encode
from hashlib import sha256
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from tempfile import TemporaryDirectory
import argparse
import json
import sqlite3
import os
import subprocess
import threading
import time

from virtual_display import isolate_display

parser = argparse.ArgumentParser()
parser.add_argument("runner")
parser.add_argument("release")
parser.add_argument("package", type=Path, nargs="?")
parser.add_argument("--relaunch", action="store_true", help="Launch this local signed-build AppImage on a private X server")
args = parser.parse_args()
runner, release = args.runner, args.release
if args.relaunch:
    if not args.package or args.package.suffix != ".AppImage" or not os.environ.get("DISPLAY"):
        parser.error("--relaunch requires a trusted local .AppImage and a dedicated X display")
    from Xlib import X, display, protocol
    xserver = display.Display()
    if any(window.get_attributes().map_state == X.IsViewable for window in xserver.screen().root.query_tree().children):
        parser.error("Use a fresh display for the relaunch test")
else:
    isolate_display()
package = (args.package or Path("/usr/bin/true")).read_bytes()
latest = "/repos/ariamist/ariamist/releases/latest"
requests = []


def openssl(*args):
    return subprocess.check_output(["openssl", *args])


def manifest(version, signer):
    assets = []
    digest = sha256(package).hexdigest()
    for arch in ("x64", "arm64", "x86"):
        payload = root / "payload"
        payload.write_text("\n".join(["huxerui-update-v1", version, "linux", arch,
                                      "linux_appimage", digest, str(len(package))]))
        signature = openssl("pkeyutl", "-sign", "-rawin", "-inkey", signer, "-in", payload)
        assets.append(dict(platform="linux", arch=arch, format="linux_appimage",
                           url=base + "/package/" + version, sha256=digest, size=len(package),
                           ed25519_sig=b64encode(signature).decode()))
    return dict(schema_version=1, channel="stable", version=version, assets=assets)


class Feed(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        requests.append(self.path)
        if "Authorization" in self.headers or "Cookie" in self.headers:
            self.send_error(403)
            return
        if self.path == latest:
            version = versions.pop(0)
            assets = [dict(name="update-manifest.json", browser_download_url=base + "/manifest/" + version)]
            if version == "99.0.2":
                assets = [dict(name="ariamist-99.0.2-web-wasm32.tar.gz", browser_download_url=base + "/wrong"),
                          dict(name="SHA256SUMS", browser_download_url=base + "/SHA256SUMS")]
                for name, item in sidecars.items():
                    assets.append(dict(name=name, size=item["size"], browser_download_url=item["url"]))
                    assets.append(dict(name=name + ".sig", browser_download_url=base + "/" + name + ".sig"))
            body = json.dumps(dict(tag_name="v" + version, prerelease=False, draft=False, assets=assets)).encode()
        elif self.path == "/SHA256SUMS":
            body = "".join(f"{item['sha256']}  {name}\n" for name, item in sorted(sidecars.items())).encode()
        elif self.path.endswith(".sig"):
            body = (sidecars[self.path[1:-4]]["ed25519_sig"] + "\n").encode()
        elif self.path.startswith("/manifest/"):
            body = json.dumps(manifests[self.path.split("/")[-1]]).encode()
        elif self.path.startswith("/package/"):
            body = package
            if self.path == "/package/99.0.1":
                body = package[:-1] + bytes([package[-1] ^ 1])
        else:
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream" if self.path.startswith("/package/") else "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def wait_until(ready):
    deadline = time.monotonic() + 12
    while not ready():
        if time.monotonic() > deadline:
            raise TimeoutError("Update helper did not reach expected state")
        time.sleep(0.05)


with TemporaryDirectory() as temp, ThreadingHTTPServer(("127.0.0.1", 0), Feed) as server:
    root = Path(temp)
    key, wrong = root / "ephemeral", root / "wrong"
    for path in (key, wrong):
        openssl("genpkey", "-algorithm", "Ed25519", "-out", path)
    public = openssl("pkey", "-in", key, "-pubout", "-outform", "DER")[-32:]
    base = f"http://127.0.0.1:{server.server_port}"
    versions = ["0.0.0", "99.0.0", "99.0.1", "99.0.2", release, release]
    manifests = {v: manifest(v, wrong if v == "99.0.0" else key) for v in set(versions)}
    sidecars = {"ariamist-99.0.2-linux-" + ("x86_64" if a["arch"] == "x64" else a["arch"]) + ".AppImage": a
                for a in manifests["99.0.2"]["assets"]}
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("HUXERUI_UPDATER_", "ARIAMIST_", "SNAP", "FLATPAK_"))}
    target = root / "sample.AppImage"
    backup = root / ".sample.AppImage.huxerui-backup"
    staged = root / ".sample.AppImage.huxerui-update.tmp"
    target.write_bytes(b"previous")
    env.update(ARIAMIST_TEST_TOKEN=b64encode(public).decode(), ARIAMIST_TEST_URL=base,
               APPIMAGE=str(target), NO_PROXY="127.0.0.1", no_proxy="127.0.0.1",
               XDG_DATA_HOME=temp, XDG_CACHE_HOME=temp, XDG_CONFIG_HOME=temp)

    def run(mode):
        subprocess.run([runner, "protocols"], env=dict(env, ARIAMIST_TEST_MODE=mode), timeout=15, check=True)

    if args.relaunch:
        env.update(APPIMAGE_EXTRACT_AND_RUN="1", GDK_BACKEND="x11", ARIAMIST_TEST_SHA256=sha256(package).hexdigest())
        db = root / "ariamist" / "ariamist.sqlite3"
        db.parent.mkdir()
        session = subprocess.check_output([runner, "write", db], env=env, text=True, timeout=15).strip()
        assert session
        with sqlite3.connect(db) as conn:
            conn.execute("INSERT OR REPLACE INTO ariamist_settings VALUES ('language', 'zh')")

    run("update-rejections")
    assert [p for p in requests if p.startswith("/package/")] == ["/package/99.0.1", "/package/99.0.2"]
    assert "/SHA256SUMS" in requests and sum(p.endswith(".AppImage.sig") for p in requests) == 1
    assert target.read_bytes() == b"previous" and not backup.exists() and not staged.exists()
    for rollback in (True, False):
        relaunch = args.relaunch and not rollback
        mode = "update-relaunch" if relaunch else "update-handoff"
        with subprocess.Popen([runner, "protocols"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              env=dict(env, ARIAMIST_TEST_MODE=mode)) as process:
            try:
                assert process.stdout.readline().strip() == b"handoff" and staged.exists()
                if rollback:
                    # The helper waits for process exit. Remove its temp file to force the second rename to fail.
                    staged.unlink()
                # Reap the parent first. Its detached helper inherits stdout and waits for the parent PID.
                process.stdin.close()
                assert process.wait(timeout=10) == 0
            finally:
                if process.poll() is None:
                    process.kill()

        def finished():
            for report in root.rglob("last-update.json"):
                if ('"rolled_back"' if rollback else '"succeeded"') in report.read_text():
                    return True
            return False

        if relaunch:
            # The real application acknowledges the report only after the profile is ready.
            def windows():
                return [w for w in xserver.screen().root.query_tree().children
                        if w.get_attributes().map_state == X.IsViewable and w.get_wm_name() == "Ariamist"]

            # The rollback report belongs to ariamist_tests. Only the launched
            # application's own report and backup are consumed by its startup hook.
            report = root / "ariamist" / "huxerui-updater" / "last-update.json"
            wait_until(lambda: windows() and not backup.exists() and not report.exists())
            assert target.read_bytes() == package
            window, = windows()
            close = protocol.event.ClientMessage(window=window, client_type=xserver.intern_atom("WM_PROTOCOLS"),
                                                 data=(32, [xserver.intern_atom("WM_DELETE_WINDOW"), X.CurrentTime, 0, 0, 0]))
            window.send_event(close)
            xserver.flush()
            wait_until(lambda: not windows())
            xserver.close()
            assert session == subprocess.check_output([runner, "read", db], env=env, text=True, timeout=15).strip()
            with sqlite3.connect(db) as conn:
                assert conn.execute("SELECT value FROM ariamist_settings WHERE key='language'").fetchone() == ("zh",)
            print("AppImage relaunch, health confirmation, history and preference recovery passed")
            continue

        wait_until(finished)
        if rollback:
            assert target.read_bytes() == b"previous" and not backup.exists()
            run("update-rollback")
        else:
            assert target.read_bytes() == package and backup.read_bytes() == b"previous"
            run("update-health")
            assert not backup.exists() and not list(root.rglob("last-update.json"))
    assert not versions
    server.shutdown()
    thread.join()
