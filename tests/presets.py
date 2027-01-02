"""Drive the actual AgentKit delegation tool against a loopback Chat Completions adapter."""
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
import time

from virtual_display import isolate_display

isolate_display()

token = secrets.token_hex(32)
turns, errors = [], []


def event(delta, finish=None):
    data = {"choices": [{"index": 0, "delta": delta, "finish_reason": finish}]}
    return ("data: " + json.dumps(data) + "\n\n").encode()


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        try:
            assert self.path == "/v1/chat/completions"
            assert self.headers.get("Authorization") == "Bearer " + token
            size = int(self.headers["Content-Length"])
            payload = self.rfile.read(size)
            # Parent cancellation may close the child connection before its body arrives.
            if len(payload) < size and turns and turns[-1][:2] == ("cancel", False):
                return
            body = json.loads(payload)
            messages = body["messages"]
            functions = {f["function"]["name"]: f["function"] for f in body.get("tools", [])}
            prompt = next(m["content"] for m in reversed(messages) if m["role"] == "user")
            result = messages[-1]["role"] == "tool"
            turns.append((prompt, result, sorted(functions)))
            child = prompt.startswith("child-")
            tool = None
            reply = "reviewed" if child else "OK"
            if prompt in ("Analyze sample", "Review sample"):
                assert not functions and "independent tasks" not in str(messages)
                reply = prompt + " complete"
            elif prompt == "independent tasks":
                assert set(functions) == {"ask_user", "agentkit_delegate", "read", "search", "create",
                                          "edit", "revert_edit", "write_office"}
                assert functions["read"]["description"].startswith("Locked until")
                if result:
                    children = json.loads(messages[-1]["content"])
                    assert [c["summary"] for c in children] == ["Analyze sample complete", "Review sample complete"]
                else:
                    tool = "agentkit_delegate"
                    targets = functions[tool]["parameters"]["properties"]["requests"]["items"]["properties"]["agent"]["enum"]
                    assert targets == ["ariamist.analyst", "ariamist.reviewer"]
                    args = {"requests": [{"agent": targets[0], "text": "Analyze sample"},
                                         {"agent": targets[1], "text": "Review sample"}]}
            elif child:
                assert set(functions) == {"ask_user", "read", "search"}
                assert "Read only." in str(messages) and "Revised instructions." not in str(messages)
                assert "Delegate a review." not in str(messages)
                if prompt == "child-cancel":
                    # Hold the response until cancellation propagates through the parent.
                    time.sleep(3)
                elif not result:
                    tool, args = "read", {"path": "note.txt"}
                else:
                    assert "color: green" in messages[-1]["content"]
            elif not result:
                expected = {"agentkit_delegate", "read", "search", "create", "edit", "revert_edit", "write_office"}
                if prompt != "budget":
                    expected.add("ask_user")
                assert set(functions) == expected
                tool = "agentkit_delegate"
                schema = functions[tool]["parameters"]["properties"]["requests"]["items"]
                targets = schema["properties"]["agent"]["enum"]
                assert len(targets) == 1 and targets[0].endswith("-v1")
                args = {"requests": [{"agent": targets[0], "text": "child-" + prompt}]}
            elif prompt in ("pending", "published") and messages[-1]["tool_call_id"] == "call_agentkit_delegate":
                tool, args = "edit", {"path": "note.txt", "old_text": "green", "new_text": "violet"}
            if tool:
                call = {"index": 0, "id": "call_" + tool, "type": "function",
                        "function": {"name": tool, "arguments": json.dumps(args)}}
                response = event({"role": "assistant", "tool_calls": [call]}) + event({}, "tool_calls")
            else:
                response = event({"content": reply}) + event({}, "stop")
            response += b"data: [DONE]\n\n"
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Content-Length", str(len(response)))
            self.end_headers()
            self.wfile.write(response)
        except (BrokenPipeError, ConnectionResetError):
            pass
        except Exception as error:
            errors.append((type(error).__name__, error.__traceback__.tb_lineno))
            self.send_error(400)


with tempfile.TemporaryDirectory() as temp, ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    folder = Path(temp, "sample")
    folder.mkdir()
    note = folder / "note.txt"
    note.write_text("color: green")
    database = Path(temp, "profile.sqlite3")

    def run(scenario):
        env = dict(os.environ, ARIAMIST_TEST_MODE="presets", ARIAMIST_PRESET_SCENARIO=scenario,
                   ARIAMIST_TEST_TOKEN=token, ARIAMIST_TEST_PROFILE=str(database), ARIAMIST_TEST_FOLDER=str(folder),
                   ARIAMIST_TEST_URL=f"http://127.0.0.1:{server.server_port}/v1",
                   ARIAMIST_MODEL="", ARIAMIST_BASE_URL="", ARIAMIST_API_KEY="",
                   NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", XDG_DATA_HOME=temp)
        proc = subprocess.run([sys.argv[1], "protocols"], env=env, capture_output=True, timeout=15)
        output = proc.stdout + proc.stderr
        assert token.encode() not in output
        if proc.returncode or errors:
            print(output[-1500:].decode(errors="replace"))
            raise RuntimeError((scenario, proc.returncode, turns, errors))
        assert note.read_text() == ("color: violet" if scenario == "published" else "color: green")
        return [line for line in proc.stdout.splitlines() if line.startswith(b"identity ")]

    run("save")
    run("review")
    assert len(turns) == 4
    run("budget")
    assert len(turns) == 5
    run("cancel")
    pending = run("pending")
    restored = run("restore")
    assert pending and pending == restored
    assert sum(prompt == "child-pending" and not result for prompt, result, _ in turns) == 1
    again = run("pending")
    assert again and again == run("restore-stale")
    assert sum(prompt == "child-pending" and not result for prompt, result, _ in turns) == 2
    run("published")
    assert sum(prompt == "child-published" and not result for prompt, result, _ in turns) == 1
    note.write_text("color: green")
    run("ordinary")
    subprocess.run([sys.argv[1], "subagent-history", str(database)], check=True, timeout=20,
                   env=dict(os.environ, XDG_DATA_HOME=temp, ARIAMIST_API_KEY="", ARIAMIST_MODEL="", ARIAMIST_BASE_URL=""))
    with sqlite3.connect(database) as db:
        stored = db.execute("SELECT key,value FROM ariamist_settings WHERE key LIKE 'preset/%'").fetchall()
        assert len(stored) == 4
        key, value = next(pair for pair in stored if json.loads(pair[1])["name"] == "Execute")
        bad = dict(json.loads(value), delegates=["missing"])
        db.execute("UPDATE ariamist_settings SET value=? WHERE key=?", (json.dumps(bad), key))
    run("invalid")
    server.shutdown()
