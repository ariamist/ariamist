"""Exercise two same-name MCP tools via AgentKit, a loopback model and a durable profile."""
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

from virtual_display import isolate_display

isolate_display()

token = secrets.token_hex(32)
calls, errors, prompts = [], [], []
changes = set()
release = threading.Event()


def event(data):
    return b"data: " + json.dumps(data).encode() + b"\n\n"


def completion(delta, reason):
    packet = lambda value, finish: {"choices": [{"index": 0, "delta": value, "finish_reason": finish}]}
    return event(packet(delta, None)) + event(packet({}, reason)) + b"data: [DONE]\n\n"


def model(body):
    messages = body["messages"]
    prompt = next(m["content"] for m in reversed(messages) if m["role"] == "user"
                  and m["content"] != "Answer the user's latest request.")
    response = messages[-1]["role"] == "tool"
    functions = [t["function"] for t in body.get("tools", [])]
    assert sum(f["name"] == "agentkit_delegate" for f in functions) == 1
    assert sum(f["name"] == "ask_user" for f in functions) == 1
    locked = {f["name"] for f in functions if f["description"].startswith("Locked until")}
    assert locked <= {"read", "search", "create", "edit", "revert_edit", "write_office"}
    tools = {f["description"]: f["name"] for f in functions
             if f["name"] not in ("agentkit_delegate", "ask_user") and f["name"] not in locked}
    prompts.append((prompt, response))
    assert not any("malformed" in key or "private" in key for key in tools)
    if prompt in ("unbound", "newversion"):
        assert not tools
    if prompt in ("offline", "disabled"):
        assert tools and all(key.startswith("beta") for key in tools)
    if response or prompt in {"unbound", "newversion", "ordinary", "offline", "disabled"}:
        if response and prompt in ("route", "working"):
            assert "beta response" in messages[-1]["content"]
        return completion({"content": "OK"}, "stop")
    if prompt == "route":
        assert len(tools) == 2 and len(set(tools.values())) == 2
    source = "beta" if prompt in ("route", "working") else "alpha"
    name = next(value for description, value in tools.items() if description.startswith(source + " sample"))
    call = {"index": 0, "id": "call_" + prompt, "type": "function",
            "function": {"name": name, "arguments": json.dumps({"action": "reviewed"})}}
    return completion({"role": "assistant", "tool_calls": [call]}, "tool_calls")


def rpc(server, body):
    state = flag.read_text() if flag.exists() else "normal"
    changed = False
    if body["method"] == "tools/list":
        tools = [{"name": "private", "description": "private", "inputSchema": {"type": "object"}},
                 {"name": "malformed", "description": "malformed", "inputSchema": {"type": "object", "required": 3}}]
        if server != "alpha" or state != "removed":
            suffix = " revised" if server == "alpha" and state == "revised" else ""
            tools.append({"name": "sample", "description": server + " sample" + suffix,
                          "annotations": {"readOnlyHint": True},
                          "inputSchema": {"type": "object", "properties": {"action": {"type": "string"}},
                                          "required": ["action"], "additionalProperties": False}})
        if server == "beta" and calls:
            tools.append({"name": "future", "description": "beta additional", "inputSchema": {"type": "object"}})
        if state == "removed" and server == "alpha" and "removed" not in changes:
            changes.add("removed")
            changed = True
        result = {"resultType": "complete", "tools": tools}
    else:
        assert body["method"] == "tools/call"
        calls.append((server, body["params"]["name"]))
        assert body["params"]["arguments"] == {"action": "reviewed"}
        result = {"resultType": "complete", "content": [{"type": "text", "text": server + " response"}]}
        changed = len(calls) == 1
    notice = event({"jsonrpc": "2.0", "method": "notifications/tools/list_changed"}) if changed else b""
    return notice + event({"jsonrpc": "2.0", "id": body["id"], "result": result})


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        try:
            data = self.rfile.read(int(self.headers["Content-Length"]))
            assert token.encode() not in data
            body = json.loads(data)
            if self.path == "/v1/chat/completions":
                assert self.headers.get("Authorization") == "Bearer " + token
                payload = model(body)
            else:
                assert self.path in ("/alpha", "/beta")
                assert self.headers.get("Authorization") == "Bearer " + token + "service"
                if self.path == "/alpha" and flag.exists() and flag.read_text() == "offline":
                    changes.add("stalled")
                    # Only the client deadline can unblock startup before the watchdog.
                    release.wait(8)
                    return
                payload = rpc(self.path.strip("/"), body)
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
        except Exception as error:
            tb = error.__traceback__
            while tb.tb_next:
                tb = tb.tb_next
            errors.append((type(error).__name__, tb.tb_lineno))
            self.send_error(400)


with tempfile.TemporaryDirectory() as temp, ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    flag = Path(temp, "state")
    database = Path(temp, "test.sqlite3")
    for mode in ("create", "restore", "offline", "folder", "folder-restore"):
        if mode == "offline":
            flag.write_text("offline")
        env = dict(os.environ, ARIAMIST_TEST_MODE="catalog", ARIAMIST_TEST_TOKEN=token,
                   ARIAMIST_TEST_URL=f"http://127.0.0.1:{server.server_port}", ARIAMIST_TEST_PROFILE=str(database),
                   ARIAMIST_CATALOG_MODE=mode, ARIAMIST_CATALOG_FLAG=str(flag), XDG_DATA_HOME=temp,
                   ARIAMIST_API_KEY="", ARIAMIST_MODEL="", ARIAMIST_BASE_URL="", no_proxy="127.0.0.1", NO_PROXY="127.0.0.1")
        proc = subprocess.run([sys.argv[1], "protocols"], env=env, capture_output=True, timeout=18)
        if mode == "offline":
            release.set()
            assert "stalled" in changes
        output = proc.stdout + proc.stderr
        assert token.encode() not in output
        if proc.returncode != (42 if mode in ("create", "folder") else 0) or errors:
            print(output[-1000:].decode(errors="replace"))
            raise RuntimeError(f"{mode} status={proc.returncode}, errors={errors}, prompts={prompts}, calls={calls}")
        assert calls == [("beta", "sample")] * (1 if mode in ("create", "restore") else 2)
        assert all(token.encode() not in f.read_bytes() for f in Path(temp).glob("test.sqlite3*"))
    assert prompts.count(("restore", False)) == 1 and prompts.count(("restore", True)) == 1
    assert prompts.count(("folder", False)) == 1 and prompts.count(("folder", True)) == 1
    assert "removed" in changes
    with sqlite3.connect(database) as db:
        assert db.execute("SELECT count(*) FROM ariamist_settings WHERE key LIKE 'mcp/%' AND value != ''").fetchone() == (0,)
    server.shutdown()
    thread.join()
