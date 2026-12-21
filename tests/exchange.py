"""Exercise both sides of a held AgentKit work request across process restarts."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
import threading

if not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
    sys.exit(77)

token = secrets.token_hex(32)
calls = []


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        assert self.headers.get("Authorization") == "Bearer " + token
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        calls.append(body)
        assert not body.get("tools") and "sender private" not in str(body)
        assert ("selected paragraph" if len(calls) == 1 else "expire") in str(body)
        data = (b'data: {"choices":[{"index":0,"delta":{"content":"model answer"}}]}\n\n'
                b'data: {"choices":[{"index":0,"delta":{},"finish_reason":"stop"}]}\n\n'
                b'data: [DONE]\n\n')
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


with tempfile.TemporaryDirectory() as temp, ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
    threading.Thread(target=server.serve_forever, daemon=True).start()

    def run(scenario):
        env = dict(os.environ, ARIAMIST_TEST_MODE="presets", ARIAMIST_PRESET_SCENARIO="exchange-" + scenario,
                   ARIAMIST_TEST_TOKEN=token, ARIAMIST_TEST_PROFILE=str(Path(temp, "profile.sqlite3")),
                   ARIAMIST_TEST_URL=f"http://127.0.0.1:{server.server_port}/v1",
                   ARIAMIST_MODEL="", ARIAMIST_BASE_URL="", ARIAMIST_API_KEY="",
                   NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", XDG_DATA_HOME=temp)
        proc = subprocess.run([sys.argv[1], "protocols"], env=env, capture_output=True, timeout=16)
        output = proc.stdout + proc.stderr
        assert token.encode() not in output
        if proc.returncode:
            print(output[-1200:].decode(errors="replace"))
            raise RuntimeError((scenario, proc.returncode, len(calls)))
        return [line for line in proc.stdout.splitlines() if line.startswith(b"request ")]

    run("setup")
    request = run("send")
    assert request and not calls
    assert request == run("accept") == run("reply")
    run("reject")
    run("revoke")
    run("withdraw")
    run("timeout")
    assert len(calls) == 1
    run("late")
    run("after-late")
    assert len(calls) == 2
    server.shutdown()
