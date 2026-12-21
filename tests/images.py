"""Check image upload and restart with a loopback Chat Completions endpoint."""
import base64
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import secrets
import sqlite3
import subprocess
import sys
import tempfile
import threading

if not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
    sys.exit(77)

token = secrets.token_hex(32)
image = Path(__file__).resolve().parents[1] / "resources/images/ariamist.png"
encoded = "data:image/png;base64," + base64.b64encode(image.read_bytes()).decode()
requests = []
errors = []


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        try:
            assert self.path == "/v1/chat/completions"
            assert self.headers.get("Authorization") == "Bearer " + token
            body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            assert body["model"] == "vision-test"
            messages = body["messages"]
            prompt = next(m["content"] for m in reversed(messages) if m["role"] == "user")
            if isinstance(prompt, list):
                prompt = next(part["text"] for part in prompt if part["type"] == "text")
            attachments = [part["image_url"]["url"] for m in messages if isinstance(m.get("content"), list)
                           for part in m["content"] if part["type"] == "image_url"]
            requests.append((prompt, len(attachments)))
            assert all(url == encoded for url in attachments)
            response = (b'data: {"choices":[{"index":0,"delta":{"content":"OK"},"finish_reason":null}]}\n\n'
                        b'data: {"choices":[{"index":0,"delta":{},"finish_reason":"stop"}]}\n\ndata: [DONE]\n\n')
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Content-Length", str(len(response)))
            self.end_headers()
            self.wfile.write(response)
        except Exception as error:
            errors.append((type(error).__name__, error.__traceback__.tb_lineno))
            self.send_error(400)


with tempfile.TemporaryDirectory() as temp, ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    database = Path(temp, "images.sqlite3")
    for create in (True, False):
        env = dict(os.environ, ARIAMIST_TEST_MODE="images", ARIAMIST_TEST_TOKEN=token,
                   ARIAMIST_TEST_URL=f"http://127.0.0.1:{server.server_port}/v1", ARIAMIST_TEST_PROFILE=str(database),
                   ARIAMIST_TEST_IMAGE=str(image), XDG_DATA_HOME=temp, ARIAMIST_MODEL="", ARIAMIST_BASE_URL="",
                   ARIAMIST_API_KEY="", NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
        if create:
            env["ARIAMIST_IMAGE_CREATE"] = "1"
        else:
            env.pop("ARIAMIST_IMAGE_CREATE", None)
        proc = subprocess.run([sys.argv[1], "protocols"], env=env, capture_output=True, timeout=20)
        output = proc.stdout + proc.stderr
        assert token.encode() not in output
        if proc.returncode or errors:
            print(output[-800:].decode(errors="replace"))
            raise RuntimeError(f"status={proc.returncode}, requests={requests}, errors={errors}")
        with sqlite3.connect(database) as db:
            rows = db.execute("SELECT payload FROM ariamist_images").fetchall()
            assert rows == ([(image.read_bytes(),)] if create else [])
    assert requests == [("removed", 0), ("inspect", 1), ("follow-up", 0), ("reattach", 1)], requests
    server.shutdown()
    thread.join()
