"""Exercise the native HTTP client against isolated, ephemeral loopback endpoints."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import secrets
import sqlite3
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time

from virtual_display import isolate_display

isolate_display()

token = secrets.token_hex(32)
received = set()
turns = []
run_efforts = []
errors = []
routes = {
    "chat-completions": "chat/completions",
    "messages": "messages",
    "responses": "responses",
    "generate-content": "models/fixture-model:streamGenerateContent?alt=sse",
    "interactions": "interactions",
}


def frame(payload, event="", field="type"):
    prefix = ""
    if event:
        payload[field] = event
        prefix = f"event: {event}\n"
    return (prefix + "data: " + json.dumps(payload) + "\n\n").encode()


def stream(protocol, text="OK"):
    if protocol == "chat-completions":
        for letter in text:
            yield frame({"choices": [{"index": 0, "delta": {"content": letter}, "finish_reason": None}]})
        yield frame({"choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}]})
        yield b"data: [DONE]\n\n"
    elif protocol == "messages":
        yield frame({"message": {"role": "assistant", "content": [], "usage": {"input_tokens": 2, "output_tokens": 0}}}, "message_start")
        yield frame({"index": 0, "content_block": {"type": "text", "text": ""}}, "content_block_start")
        for letter in text:
            yield frame({"index": 0, "delta": {"type": "text_delta", "text": letter}}, "content_block_delta")
        yield frame({"index": 0}, "content_block_stop")
        yield frame({"delta": {"stop_reason": "end_turn"}, "usage": {"output_tokens": 2}}, "message_delta")
        yield frame({}, "message_stop")
    elif protocol == "responses":
        yield frame({"output_index": 0, "item": {"id": "msg", "type": "message", "role": "assistant", "content": []}}, "response.output_item.added")
        for letter in text:
            yield frame({"item_id": "msg", "output_index": 0, "content_index": 0, "delta": letter}, "response.output_text.delta")
        message = {"type": "message", "id": "msg", "role": "assistant", "status": "completed",
                   "content": [{"type": "output_text", "text": text}]}
        yield frame({"response": {"status": "completed", "output": [message]}}, "response.completed")
    elif protocol == "generate-content":
        for letter in text:
            yield frame({"candidates": [{"index": 0, "content": {"role": "model", "parts": [{"text": letter}]}}]})
        yield frame({"candidates": [{"index": 0, "finishReason": "STOP"}]})
    elif protocol == "interactions":
        yield frame({"interaction": {"id": "test", "status": "in_progress"}}, "interaction.created", "event_type")
        yield frame({"index": 0, "step": {"type": "model_output"}}, "step.start", "event_type")
        for letter in text:
            yield frame({"index": 0, "delta": {"type": "text", "text": letter}}, "step.delta", "event_type")
        yield frame({"index": 0}, "step.stop", "event_type")
        yield frame({"interaction": {"id": "test", "status": "completed"}}, "interaction.completed", "event_type")


def check_effort_body(protocol, provider, mode, body):
    if not mode.startswith("effort-"):
        assert "reasoning_effort" not in body and "thinking" not in body
        if protocol == "responses":
            assert "effort" not in body.get("reasoning", {})
        if protocol == "messages":
            assert "output_config" not in body
        if protocol == "generate-content":
            assert "thinkingConfig" not in body["generationConfig"]
        if protocol == "interactions":
            assert "thinking_level" not in body.get("generation_config", {})
        return
    if mode not in ("effort-summary", "effort-schema"):
        if protocol == "generate-content":
            assert body["generationConfig"]["maxOutputTokens"] == 2048
        elif protocol == "interactions":
            assert body["generation_config"]["max_output_tokens"] == 2048
        elif protocol == "responses":
            assert body["max_output_tokens"] == 2048
        elif protocol == "chat-completions" and provider == "openai":
            assert body["max_completion_tokens"] == 2048
        else:
            assert body["max_tokens"] == 2048
    level = mode[len("effort-"):]
    if mode == "effort-summary":
        assert protocol == "responses" and body["reasoning"] == {"summary": "auto", "effort": "medium"}
    elif mode == "effort-schema":
        assert protocol == "messages" and body["output_config"]["effort"] == "medium"
        assert body["output_config"]["format"]["type"] == "json_schema" and "thinking" not in body
    elif protocol == "chat-completions":
        if provider == "deepseek":
            assert body["thinking"] == {"type": "disabled" if level == "none" else "enabled"}
            assert body["reasoning_effort"] == level
        elif provider == "zhipu":
            assert body["thinking"] == {"type": "disabled" if level == "none" else "enabled"}
            if level == "none":
                assert "reasoning_effort" not in body
            else:
                assert body["reasoning_effort"] == ("high" if level == "medium" else level)
        else:
            assert "thinking" not in body and body["reasoning_effort"] == level
    elif protocol == "messages":
        if level == "none":
            assert body["thinking"] == {"type": "disabled"} and "output_config" not in body
        else:
            assert body["output_config"]["effort"] == level and "thinking" not in body
    elif protocol == "responses":
        assert body["reasoning"]["effort"] == level
        assert body["include"] == ["reasoning.encrypted_content"]
    elif protocol == "generate-content":
        mapped = {"none": "MINIMAL", "minimal": "MINIMAL", "low": "LOW", "medium": "MEDIUM", "high": "HIGH"}[level]
        assert body["generationConfig"]["thinkingConfig"]["thinkingLevel"] == mapped
        assert body["generationConfig"]["candidateCount"] == 1
    elif protocol == "interactions":
        assert body["generation_config"]["thinking_level"] == ("minimal" if level == "none" else level)


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def workspace_turn(self):
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        if sum(item.get("content") == "unauthorized" for item in body["messages"]) > 1:
            errors.append("duplicated original user input on retry")
        if self.headers["Authorization"] == "Bearer " + token[1:]:
            turns.append((body["model"], "401"))
            self.send_error(401)
            return
        if self.headers["Authorization"] != "Bearer " + token:
            errors.append("incorrect test credential")
            self.send_error(401)
            return
        prompt = body["messages"][-1]["content"]
        if prompt == "unfinished draft":
            if (len(body["messages"]) != 2 or body["messages"][0]["role"] != "system" or
                    body.get("tools") or body.get("max_completion_tokens", body.get("max_tokens")) != 32):
                errors.append("Prediction included history or tools, or missed its output limit")
        turns.append((body["model"], prompt))
        run_efforts.append((body["model"], prompt, body.get("reasoning_effort")))
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.end_headers()
        for chunk in stream("chat-completions"):
            self.wfile.write(chunk)
            self.wfile.flush()
            if prompt == "hold":
                time.sleep(3)
                return

    def payload(self, data):
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.end_headers()
        self.wfile.write(json.dumps(data).encode())

    def do_GET(self):
        if self.path in ("/.well-known/agent-card.json", "/different-origin"):
            assert not self.headers.get("Authorization")
            url = "http://" + self.headers["Host"] + "/agent" if self.path.startswith("/.") else "https://elsewhere.invalid"
            return self.payload({"name": "Fixture", "supportedInterfaces": [
                {"protocolBinding": "JSONRPC", "protocolVersion": "1.0", "url": url}]})
        if self.path == "/custom-models":
            if self.headers.get("x-api-key") == token and self.headers.get("anthropic-version"):
                return self.payload({"models": [{"name": "models/manual"}]})
        elif self.headers.get("Authorization") == "Bearer " + token:
            if self.path == "/catalog/v1/models":
                return self.payload({"data": [
                    {"id": "beta", "capabilities": {"effort": {"max": {"supported": True}, "high": {"supported": False}}}},
                    {"id": "alpha", "supported_reasoning_efforts": [
                        {"reasoning_effort": "low"}, "xhigh", "xhigh", "bad effort", token]},
                    {"id": "alpha"}, {"id": token}]})
            if self.path == "/user/balance":
                return self.payload({"balance_infos": [
                    {"total_balance": "10.50", "currency": "CNY"},
                    {"total_balance": "-1.2345678901234e-2", "currency": "USD"},
                    *({"total_balance": invalid} for invalid in
                      (" 12", "12 ", "+12", "1,2", "1USD", "nan", "inf", "1e999"))]})
            if self.path == "/kimi":
                return self.payload({"usage": {"limit": 20, "remaining": 15}, "usages": {
                    "limit_5h": {"used_ratio": 0.25}, "limit_7d": {"used_ratio": 0.75},
                    "limit_month_code": {"used_ratio": 0.5}, "limit_month_total": {"used_ratio": 2}}})
            if self.path == "/go":
                return self.payload({"usage": {"rolling": {"percent": 15}, "monthly": {"percent": 60}}})
            if self.path == "/plan":
                return self.payload({"data": {"limits": [
                    {"type": "TOKENS_LIMIT", "unit": 6, "percentage": 100},
                    {"type": "TOKENS_LIMIT", "unit": 3, "percentage": 27.5},
                    {"type": "TIME_LIMIT", "unit": 3, "percentage": 98}]}})
            if self.path == "/remains":
                return self.payload({"model_remains": [
                    {"model_name": "video", "current_interval_remaining_percent": 78},
                    {"model_name": "general", "current_interval_remaining_percent": 42,
                     "current_weekly_status": 3, "current_weekly_remaining_percent": 100}]})
            if self.path == "/redirect":
                self.send_response(302)
                self.send_header("Location", "/catalog/v1/models")
                self.end_headers()
                return
        self.send_error(404)

    def do_POST(self):
        if self.path == "/agent":
            assert self.headers.get("A2A-Version") == "1.0"
            assert self.headers.get("Authorization") == "Bearer " + token
            rpc = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            task = {"id": "fixture", "status": {"state": "TASK_STATE_CANCELED"}}
            if rpc["method"] == "SendMessage":
                message = rpc["params"]["message"]
                prompt = message["parts"][0]["text"]
                expected = {"role": "ROLE_USER", "messageId": rpc["id"], "parts": [{"text": prompt}]}
                if prompt != "test":
                    expected["contextId"] = "thread"
                if prompt == "answer":
                    expected["taskId"] = "question"
                assert rpc["params"] == {"configuration": {"returnImmediately": True}, "message": expected}
                if prompt == "test":
                    task = {"task": {"id": "fixture", "contextId": "thread", "status": {"state": "TASK_STATE_WORKING",
                                     "message": {"parts": [{"text": "started"}]}}}}
                elif prompt == "follow up":
                    task = {"task": {"id": "question", "contextId": "thread",
                                     "status": {"state": "TASK_STATE_INPUT_REQUIRED",
                                                "message": {"parts": [{"text": "which?"}]}}}}
                elif prompt == "answer":
                    task = {"task": {"id": "question", "status": {"state": "TASK_STATE_COMPLETED"}}}
                elif prompt == "auth":
                    task = {"task": {"id": "login", "status": {"state": "TASK_STATE_AUTH_REQUIRED"}}}
                else:
                    task = {"message": {"contextId": "other" if prompt == "wrong context" else "thread",
                                        "parts": [{"text": "reply"}]}}
            elif rpc["method"] == "GetTask":
                task["status"]["state"] = "TASK_STATE_COMPLETED"
                task["artifacts"] = [{"parts": [{"text": "done"}]}]
            else:
                assert rpc["method"] == "CancelTask"
            return self.payload({"jsonrpc": "2.0", "id": rpc["id"], "result": task})
        if self.path == "/custom-balance":
            data = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            if data == {} and self.headers.get("Authorization") == "Bearer " + token:
                return self.payload({"wallet": [{"left": 12.25}]})
            return self.send_error(400)
        if self.path == "/workspace/chat/completions":
            self.workspace_turn()
            return
        protocol, provider, mode, route = self.path[1:].split("/", 3)
        identity = (protocol, provider, mode)
        try:
            assert identity not in received
            received.add(identity)
            assert routes[protocol] == route
            assert self.headers.get_content_type() == "application/json"
            assert self.headers["Accept"] == "text/event-stream"
            if protocol == "messages":
                assert self.headers["x-api-key"] == token and self.headers["anthropic-version"]
            elif protocol in ("generate-content", "interactions"):
                assert self.headers["x-goog-api-key"] == token
            else:
                assert self.headers["Authorization"] == "Bearer " + token
            data = self.rfile.read(int(self.headers["Content-Length"]))
            assert token.encode() not in data
            body = json.loads(data)
            if protocol != "generate-content":
                assert body["model"] == "fixture-model" and body["stream"]
            field = {"generate-content": "contents", "responses": "input", "interactions": "input"}.get(protocol, "messages")
            assert "Reply with OK." in json.dumps(body[field])
            check_effort_body(protocol, provider, mode, body)
            if mode in ("auth", "limit"):
                self.send_response(401 if mode == "auth" else 429)
                self.end_headers()
                self.wfile.write(json.dumps({"error": token}).encode())
                return
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.end_headers()
            reply_text = '{"ok":true}' if mode == "effort-schema" else "OK"
            for chunk in stream(protocol, reply_text):
                self.wfile.write(chunk)
                self.wfile.flush()
                if mode == "truncated":
                    return
                if mode == "cancel":
                    time.sleep(1)
                    return
                time.sleep(0.005)
        except (BrokenPipeError, ConnectionResetError):
            if mode not in ("cancel", "auth", "limit"):
                errors.append((identity, "unexpected disconnect"))
        except Exception as error:
            errors.append((identity, type(error).__name__, error.__traceback__.tb_lineno))
            self.send_error(400)


with tempfile.TemporaryDirectory() as temp, ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    env = dict(os.environ, ARIAMIST_TEST_TOKEN=token, ARIAMIST_TEST_URL=f"http://127.0.0.1:{server.server_port}",
               ARIAMIST_MODEL="", ARIAMIST_API_KEY="", ARIAMIST_BASE_URL="", NO_PROXY="127.0.0.1",
               no_proxy="127.0.0.1", XDG_DATA_HOME=temp)
    env.pop("ARIAMIST_TEST_MODE", None)
    env.pop("ARIAMIST_TEST_FOLDER", None)

    def run(mode="", profile=None):
        settings = env.copy()
        if mode:
            settings.update(ARIAMIST_TEST_MODE=mode, ARIAMIST_TEST_PROFILE=str(profile))
        result = subprocess.run([sys.argv[1], "protocols"], env=settings, capture_output=True, timeout=25)
        output = (result.stdout + result.stderr).decode(errors="replace")
        if token in output:
            raise RuntimeError("Test credentials appeared in diagnostic output")
        if result.returncode != 0 or errors:
            print(output[-1500:])
            raise RuntimeError(f"{mode} client={result.returncode}, requests={len(received)}, errors={errors}, turns={turns}")

    run()
    assert len(received) == 77, len(received)
    assert ("chat-completions", "openai", "invalid") not in received
    db = Path(temp, "bindings.sqlite3")
    missing = Path(temp, "missing.sqlite3")
    providers = Path(temp, "providers.sqlite3")
    editor = Path(temp, "provider-ui.sqlite3")
    result = subprocess.run([sys.argv[1], "provider-ui", str(editor)],
                            env=env, capture_output=True, timeout=30)
    assert token.encode() not in result.stdout + result.stderr
    assert result.returncode == 0, result.stderr[-500:]
    with sqlite3.connect(editor) as conn:
        saved = conn.execute(
            "SELECT DISTINCT m.name, l.context_window, l.max_output_tokens, i.model_id IS NOT NULL "
            "FROM ariamist_models m LEFT JOIN ariamist_model_limits l USING(model_id,version) "
            "LEFT JOIN ariamist_image_models i USING(model_id,version) "
            "WHERE m.name IN ('alpha','beta') AND m.version = "
            "(SELECT MAX(version) FROM ariamist_models WHERE model_id=m.model_id) ORDER BY m.name").fetchall()
        assert saved == [("alpha", 65536, 8192, 1), ("beta", 32768, 4096, 0)], saved
        flags = conn.execute(
            "SELECT DISTINCT m.name, s.value FROM ariamist_models m JOIN ariamist_settings s "
            "ON s.key='disabled/' || m.model_id ORDER BY m.name").fetchall()
        assert flags == [("alpha", "0"), ("beta", "1")], flags
    run("provider", providers)
    assert token.encode() not in providers.read_bytes()
    with sqlite3.connect(providers) as conn:
        assert conn.execute("SELECT count(*) FROM ariamist_models WHERE model_id LIKE 'user-%'").fetchone() == (0,)
        assert not conn.execute("SELECT key FROM ariamist_settings WHERE key LIKE 'provider/%'").fetchall()
    run("publish", db)
    assert turns == [("B", "first"), ("B", "unfinished draft"), ("B", "second"), ("A", "third"), ("B", "hold")], turns
    with sqlite3.connect(db) as original, sqlite3.connect(missing) as copy:
        assert original.execute("SELECT value FROM ariamist_settings WHERE key='draft_prediction'").fetchone() == ("off",)
        original.backup(copy)
        assert copy.execute("DELETE FROM ariamist_models WHERE name='B' AND version=1").rowcount == 1
    turns.clear()
    run("missing", missing)
    assert not turns, turns
    with sqlite3.connect(missing) as conn:
        assert conn.execute("SELECT r.effort FROM ariamist_model_reasoning r JOIN ariamist_models m "
                            "ON m.model_id=r.model_id AND m.version=r.version WHERE m.name='B2'").fetchall() == [("low",)]
    run("restart", db)
    assert ("B", "queued") in turns and turns[-1] == ("B2", "fresh"), turns
    assert ("B", "second", "high") in run_efforts, run_efforts
    assert ("A", "third", None) in run_efforts, run_efforts
    assert ("B2", "fresh", "low") in run_efforts, run_efforts
    with sqlite3.connect(db) as conn:
        assert conn.execute("SELECT COUNT(*) FROM ariamist_model_reasoning WHERE model_id NOT IN "
                            "(SELECT model_id FROM ariamist_models)").fetchone() == (0,)
        assert conn.execute("SELECT COUNT(*) FROM ariamist_model_reasoning WHERE effort='low'").fetchone() == (0,)
    assert all(model != "B2" or prompt == "fresh" for model, prompt in turns)
    with sqlite3.connect(db) as conn:
        assert conn.execute("SELECT COUNT(*) FROM ariamist_models WHERE name IN ('B','B2')").fetchone() == (0,)
    turns.clear()
    run("locked", db)
    assert turns == [("A", "recovered")], turns
    turns.clear()
    run("auth", db)
    assert turns == [("C", "401"), ("C", "unauthorized")], turns
    assert all(token.encode() not in path.read_bytes() for path in Path(temp).rglob("*") if path.is_file())
    server.shutdown()
    thread.join()
