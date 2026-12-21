"""Exercise the DesktopUpdater GitHub adapter without fetching or installing a package."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import subprocess
import sys
import tempfile
import threading

if not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
    sys.exit(77)

latest = "/repos/ariamist/ariamist/releases/latest"
requests = []


class Feed(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        requests.append(self.path)
        if "Authorization" in self.headers or "Cookie" in self.headers:
            requests.append("unexpected credentials")
            self.send_error(403)
            return
        if len(requests) <= 2:
            self.send_error(404 if len(requests) == 1 else 403)
            return
        if self.path == latest:
            payload = {"tag_name": "v99.0.0", "prerelease": False, "draft": False,
                       "assets": [{"name": "update-manifest.json", "browser_download_url": base + "/manifest"}]}
        elif self.path == "/manifest":
            digest = "invalid" if len(requests) == 4 else "0" * 64
            payload = {"schema_version": 1, "channel": "stable", "version": "99.0.0",
                       "assets": [{"platform": "linux", "arch": arch, "format": "linux_appimage",
                                   "url": base + "/package", "sha256": digest, "size": 150}
                                  for arch in ("x64", "arm64", "x86")]}
        else:
            self.send_error(400)
            return
        body = json.dumps(payload).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


with tempfile.TemporaryDirectory() as temp, ThreadingHTTPServer(("127.0.0.1", 0), Feed) as server:
    base = f"http://127.0.0.1:{server.server_port}"
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    env = dict(os.environ, ARIAMIST_TEST_TOKEN="", ARIAMIST_TEST_MODE="updates", ARIAMIST_TEST_URL=base,
               ARIAMIST_MODEL="", ARIAMIST_BASE_URL="", ARIAMIST_API_KEY="", NO_PROXY="127.0.0.1",
               no_proxy="127.0.0.1", XDG_DATA_HOME=temp, XDG_CACHE_HOME=temp)
    env.pop("APPIMAGE", None)
    result = subprocess.run([sys.argv[1], "protocols"], env=env, timeout=20)
    server.shutdown()
    thread.join()
    assert requests == [latest, latest] + [latest, "/manifest"] * 3, requests
    assert result.returncode == 0
