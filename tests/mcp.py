"""Loopback-only MCP services for stdio and HTTP. No model or developer credentials."""
from collections import Counter
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
import threading
import time


def packets(request, case):
    assert request["jsonrpc"] == "2.0"
    meta = request["params"]["_meta"]
    assert meta["io.modelcontextprotocol/clientInfo"]["name"] == "Ariamist"
    assert meta["io.modelcontextprotocol/clientCapabilities"] == {}
    method = request["method"]
    if method == "tools/list":
        second = request["params"].get("cursor") == "page2"
        result = {"resultType": "complete", "tools": [
            {"name": "extra" if second else "sample", "inputSchema": {"type": "object"}}]}
        if case == "probe" and not second:
            result["nextCursor"] = "page2"
    else:
        assert method == "tools/call" and request["params"]["name"] == "sample"
        yield {"jsonrpc": "2.0", "method": "notifications/tools/list_changed"}
        result = {"resultType": "complete", "content": [{"type": "text", "text": "done"}]}
    if case == "incomplete":
        result.pop("resultType")
    if case == "deep":
        nested = []
        for _ in range(80):
            nested = [nested]
        result["invalid"] = nested
    yield {"jsonrpc": "2.0", "id": "unexpected" if case == "wrong" else request["id"], "result": result}


if len(sys.argv) > 1 and sys.argv[1] == "stdio":
    audit, case = Path(sys.argv[2]), sys.argv[3]
    assert "ARIAMIST_TEST_TOKEN" not in os.environ and os.getcwd() == "/"
    with audit.open("a") as log:
        print("pid", os.getpid(), file=log, flush=True)
        for line in sys.stdin:
            request = json.loads(line)
            method = request["method"]
            print(case, method, file=log, flush=True)
            if case == "exit" or (case == "drop" and method == "tools/call"):
                break
            if case in ("timeout", "cancel"):
                continue
            if case == "bad":
                print("{malformed", flush=True)
                continue
            for value in packets(request, case):
                data = json.dumps(value)
                sys.stdout.write(data[:5])
                sys.stdout.flush()
                time.sleep(0.005)
                print(data[5:], flush=True)
    sys.exit(0)

if not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
    sys.exit(77)

token = secrets.token_hex(32)
observed = []
errors = []


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        try:
            case = self.path.strip("/")
            assert self.headers.get("Authorization") == "Bearer " + token
            request = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            method = request["method"]
            observed.append((case, method))
            assert self.headers.get("Mcp-Method") == method
            assert self.headers.get("MCP-Protocol-Version") == request["params"]["_meta"]["io.modelcontextprotocol/protocolVersion"]
            assert "text/event-stream" in self.headers["Accept"] and "application/json" in self.headers["Accept"]
            if method == "tools/call":
                assert self.headers.get("Mcp-Name") == "sample"
            if case in ("timeout", "cancel"):
                time.sleep(3)
                return
            if case == "auth":
                self.send_error(401, token)
                return
            if case == "redirect":
                self.send_response(307)
                self.send_header("Location", "/redirected")
                self.end_headers()
                return
            if case == "drop" and method == "tools/call":
                self.close_connection = True
                return
            stream = method == "tools/call"
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream; charset=utf-8" if stream else "application/json")
            self.end_headers()
            if case == "bad":
                self.wfile.write(b'{"id":1,"id":2}')
                return
            for value in packets(request, case):
                body = json.dumps(value).encode()
                if stream:
                    body = b": ignored\r\nevent: message\r\ndata: " + body.replace(b", ", b",\r\ndata: ", 1) + b"\r\n\r\n"
                self.wfile.write(body[:9])
                self.wfile.flush()
                self.wfile.write(body[9:])
                self.wfile.flush()
            if stream:
                time.sleep(3)
        except Exception as exc:
            errors.append((type(exc).__name__, exc.__traceback__.tb_lineno))


with tempfile.TemporaryDirectory() as temp, ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
    worker = threading.Thread(target=server.serve_forever, daemon=True)
    worker.start()
    audit = Path(temp, "events")
    env = dict(os.environ, ARIAMIST_TEST_MODE="mcp", ARIAMIST_TEST_TOKEN=token,
               ARIAMIST_TEST_URL=f"http://127.0.0.1:{server.server_port}", ARIAMIST_MCP_PYTHON=sys.executable,
               ARIAMIST_MCP_FIXTURE=str(Path(__file__).resolve()), ARIAMIST_MCP_AUDIT=str(audit),
               ARIAMIST_MODEL="", ARIAMIST_BASE_URL="", ARIAMIST_API_KEY="", XDG_DATA_HOME=temp,
               no_proxy="127.0.0.1", NO_PROXY="127.0.0.1")
    proc = subprocess.run([sys.argv[1], "protocols"], env=env, capture_output=True, timeout=25)
    output = proc.stdout + proc.stderr
    assert token.encode() not in output
    if proc.returncode or errors:
        print(output[-900:].decode(errors="replace"))
        raise RuntimeError(f"status={proc.returncode}, errors={errors}, requests={observed}")
    rows = [tuple(line.split()) for line in audit.read_text().splitlines()]
    assert sum(key == "pid" for key, pid in rows) == 11
    assert not any(Path("/proc", pid).exists() for key, pid in rows if key == "pid")
    for results in (rows, observed):
        assert Counter(case for case, method in results if method == "tools/call") == {"ok": 1, "drop": 1}
        assert Counter(case for case, method in results if method == "tools/list" and case in ("ok", "drop", "probe")) == {
            "ok": 2, "drop": 2, "probe": 2}
    assert ("cancel", "notifications/cancelled") in rows
    assert ("timeout", "notifications/cancelled") in rows
    assert not any(case == "redirected" for case, method in observed)
    server.shutdown()
    worker.join()
