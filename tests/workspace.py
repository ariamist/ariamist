"""Verify file access through the actual tool loop and inspect what reaches the model."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import secrets
import socket
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
from contextlib import closing

from virtual_display import isolate_display

isolate_display()

token = secrets.token_hex(32)
paths = {"valid": "docs/example.txt", "outside": "../outside.txt", "symlink": "escape.txt"}
calls = {name: ("read", {"path": path}) for name, path in paths.items()}
calls["office-new"] = calls["office-deny"] = ("write_office", {
    "mode": "create", "path": "docs/test.docx", "changes": [{"text": "项目报告", "heading": 1}]})
calls["office-read"] = calls["office-check"] = ("read", {"path": "docs/test.docx"})
calls["office-edit"] = ("write_office", {
    "mode": "edit", "path": "docs/test.docx", "changes": [{"block": 1, "text": "Updated"}]})
calls["office-sheet"] = ("write_office", {
    "mode": "create", "path": "docs/test.xlsx", "changes": [
        {"row": 1, "column": 1, "input": "12"}, {"row": 2, "column": 1, "input": "=A1*2"}]})
calls["office-grid"] = ("read", {"path": "docs/test.xlsx"})
calls["office-deck"] = ("write_office", {
    "mode": "create", "path": "docs/test.pptx", "changes": [
        {"title": "Opening", "body": "Body", "notes": "Presenter"}, {"title": "Closing"}]})
calls["office-slides"] = ("read", {"path": "docs/test.pptx"})
calls["search"] = ("search", {"query": "green"})
for action in ("deny", "cancel", "approve", "conflict", "crash"):
    calls[action] = ("edit", {"path": "docs/edit.txt", "old_text": "green", "new_text": "violet"})
calls["code"] = ("edit", {"path": "docs/source.cpp", "old_text": "red", "new_text": "blue"})
calls["report"] = ("edit", {"path": "docs/report.csv", "old_text": "red", "new_text": "blue"})
calls["undo"] = ("revert_edit", {"path": "docs/edit.txt"})
calls["unknown-command"] = ("run_command", {"command": "unknown", "path": "marker"})
calls["outside-command"] = ("run_command", {"command": "mkdir", "path": "../marker"})
calls["deny-command"] = calls["make"] = ("run_command", {"command": "mkdir", "path": "marker"})
calls["count"] = ("run_command", {"command": "wc_lines", "path": "docs/lines.txt"})
calls["shell"] = ("shell", {"command": "printf shell-ok"})
calls["shell-fail"] = ("shell", {"command": "printf shell-fail; exit 7"})
calls["deny-sudo"] = ("shell", {"command": "sudo --version"})
calls["deny-pkexec"] = ("shell", {"command": "/usr/bin/pkexec --version"})
calls["deny-shell"] = ("shell", {"command": "printf denied"})
server_command = (
    """node -e 'const s=require("http").createServer((q,r)=>r.end("ok"));s.listen(0,"127.0.0.1",()=>console.log(s.address().port))'"""
    if shutil.which("node") else
    """python3 -u -c 'import http.server as h;s=h.HTTPServer(("127.0.0.1",0),h.SimpleHTTPRequestHandler);print(s.server_port);s.serve_forever()'"""
)
calls["serve"] = ("shell", {"command": server_command, "background": True})
calls["logs"] = ("shell", {"action": "logs"})
calls["stop-job"] = ("shell", {"action": "stop"})
calls["watch"] = ("shell", {"command": "printf watching >&2; sleep 60", "background": True})
calls["deny-job"] = ("shell", {"command": "sleep 60", "background": True})
ports = []
# Put the first byte of a three-byte character at the old approval preview boundary.
created_text = "a" * 4095 + "中" + "b" * (65536 - 4098)
calls["create"] = ("create", {"path": "docs/created.txt", "content": created_text})
edited_text = "界" * 21845 + "!"
calls["big-edit"] = ("edit", {"path": "docs/created.txt", "old_text": created_text, "new_text": edited_text})
calls["dot-read"] = ("read", {"path": ".env.example", "include_hidden": True})
calls["dot-edit"] = ("edit", {"path": ".gitignore", "old_text": "temp/", "new_text": "build/", "include_hidden": True})
calls["dot-create"] = ("create", {"path": ".github/workflows/build.yml", "content": "name: check\n", "include_hidden": True})
calls["multi-hunk"] = ("edit", {"path": "docs/multi.txt", "edits": [
    {"old_text": "one", "new_text": "ONE"},
    {"old_text": "three", "new_text": "THREE"},
]})
calls["before"] = calls["after"] = ("read", {"path": "docs/edit.txt"})
calls["external"] = ("", {"action": "reviewed"})
calls["only-app @app/docs/edit.txt"] = calls["both @app/docs/edit.txt @kit/docs/edit.txt"] = calls["search"]
calls["only-kit @kit/docs/edit.txt"] = calls["search"]
calls["discover @app/docs/edit.txt"] = ("read", {"folder": "kit", "path": "docs/edit.txt"})
calls["ambiguous"] = calls["approve"]
for action, alias in [("approve", "app"), ("deny", "kit"), ("undo", "app")]:
    name, arguments = calls[action]
    calls[f"{action} @{alias}/docs/edit.txt"] = (name, dict(arguments, folder=alias))
calls["rule-change @app/docs/edit.txt"] = calls["approve @app/docs/edit.txt"]
external_methods = []
calls["use-skill"] = ("agentkit_read_skill", {})
calls["locked-tools"] = ("read", {"path": "docs/example.txt"})
calls["personal-skill"] = ("agentkit_read_skill", {})
prompts = set(calls) | {"ordinary", "revoked", "unsupported", "stale-skill", "revoked-skill"}
turns = []
errors = []


def event(delta, finish=None):
    data = {"choices": [{"index": 0, "delta": delta, "finish_reason": finish}]}
    return ("data: " + json.dumps(data) + "\n\n").encode()


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        try:
            if self.path == "/v1/external":
                assert not self.headers.get("Authorization")
                body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                external_methods.append(body["method"])
                assert body["method"] == "tools/list"
                tool = {"name": "sample", "description": "external operation", "inputSchema": {"type": "object"}}
                response = json.dumps({"jsonrpc": "2.0", "id": body["id"],
                                       "result": {"resultType": "complete", "tools": [tool]}}).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(response)))
                self.end_headers()
                self.wfile.write(response)
                return
            assert self.path == "/v1/chat/completions"
            assert self.headers.get("Authorization") == "Bearer " + token
            data = self.rfile.read(int(self.headers["Content-Length"]))
            body = json.loads(data)
            messages = body["messages"]
            prompt = next(m["content"] for m in reversed(messages)
                          if m["role"] == "user" and m["content"] in prompts)
            result = messages[-1]["role"] == "tool"
            tools = [item["function"]["name"] for item in body.get("tools", [])]
            turns.append((prompt, result, tools))
            assert b"workspace-outside" not in data
            if prompt.startswith("both "):
                assert all(m.get("content") != "only-app @app/docs/edit.txt" for m in messages)
            if "@" in prompt or prompt == "ambiguous":
                system = "\n".join(m["content"] for m in messages if m["role"] == "system")
                assert system.index("user-guidance") < system.index("project-guidance")
                if not result or prompt.startswith("discover"):
                    roots = [alias for alias in ("app", "kit") if "@" + alias in prompt]
                    if result:
                        roots = ["kit"]
                    for alias in ("app", "kit"):
                        for level in ("root", "docs"):
                            assert system.count(alias + "-" + level + "-guidance") == int(alias in roots)
                        if alias in roots:
                            assert system.index(alias + "-root-guidance") < system.index(alias + "-docs-guidance")
                if result and calls[prompt][0] == "search":
                    content = messages[-1]["content"]
                    if prompt.startswith("both"):
                        assert "[kit]" in content and "[app]" in content
                    assert ("kit-only.txt" in content) == (not prompt.startswith("only-app"))
                    assert ("app-only.txt" in content) == (not prompt.startswith("only-kit"))
                if result and prompt.startswith("approve"):
                    calls["undo @app/docs/edit.txt"][1]["call_id"] = json.loads(messages[-1]["content"])["call_id"]
            if prompt not in calls:
                assert b"workspace-alpha" not in data
            assert b"unselected-guidance" not in data
            expected = ["read", "search", "shell", "edit", "revert_edit", "create", "run_command", "write_office"] if prompt in calls else []
            if prompt in ("personal-skill", "locked-tools"):
                assert "添加工作目录" in str(messages)
                for item in body["tools"]:
                    if item["function"]["name"] in expected:
                        assert item["function"]["description"].startswith("Locked until")
                assert b"workspace-alpha" not in data
            if prompt == "personal-skill":
                expected.append("agentkit_read_skill")
                assert b"selected-markdown" not in data
                line = next(line for m in messages if m["role"] == "system"
                            for line in m["content"].splitlines() if "personal-instructions" in line)
                ref = json.loads(line)["ref"]
                assert ref["id"] == "personal/format" and int(ref["version"])
                calls[prompt][1].update(ref, path="references/sample.md")
                assert (b"personal-reference" in data) == result
            elif prompt == "use-skill":
                expected.append("agentkit_read_skill")
                line = next(line for m in messages if m["role"] == "system"
                            for line in m["content"].splitlines() if "selected-markdown" in line)
                ref = json.loads(line)["ref"]
                assert ref["source"] == "workspace.skills" and ref["id"] == "format" and int(ref["version"])
                calls[prompt][1].update(ref, path="references/sample.md")
                assert (b"skill-reference" in data) == result
            else:
                assert b"selected-markdown" not in data
            if prompt == "external":
                alias = next(item["function"]["name"] for item in body["tools"]
                             if item["function"]["description"] == "external operation")
                calls[prompt] = (alias, calls[prompt][1])
                expected.append(alias)
            assert sorted(tools) == sorted(expected + ["agentkit_delegate", "ask_user"])
            if prompt == "shell":
                system = "\n".join(m["content"] for m in messages if m["role"] == "system")
                assert "Workspace OS: Linux." in system and "Shell: /bin/sh -c" in system
                functions = {item["function"]["name"]: item["function"] for item in body["tools"]}
                assert "create/edit" in functions["shell"]["description"]
                for name in ("read", "create", "edit"):
                    assert functions[name]["parameters"]["properties"]["include_hidden"]["type"] == "boolean"
                assert "include_hidden" not in functions["search"]["parameters"]["properties"]
            for message in messages:
                for call in message.get("tool_calls", []):
                    assert call["function"]["name"] not in {"read_file", "search_files", "edit_file", "create_file"}
            if prompt in calls and not result:
                name, arguments = calls[prompt]
                call = {"index": 0, "id": "call_" + prompt, "type": "function",
                        "function": {"name": name, "arguments": json.dumps(arguments)}}
                response = event({"role": "assistant", "tool_calls": [call]}) + event({}, "tool_calls")
            elif prompt == "shell" and messages[-1]["tool_call_id"] == "call_shell":
                # A compatible endpoint can return several indexed calls after
                # a command. Argument fragments need not arrive in index order.
                shell = json.loads(messages[-1]["content"])
                assert shell["exit_code"] == 0 and shell["output"] == "shell-ok" and not shell["truncated"]
                response = event({"role": "assistant", "tool_calls": [
                    {"index": 0, "id": "first", "type": "function", "function": {"name": "read", "arguments": '{"path":'}},
                    {"index": 1, "id": "second", "type": "function", "function": {"name": "search", "arguments": '{"query":'}},
                ]})
                response += event({"tool_calls": [{"index": 1, "function": {"arguments": '"external"}'}}]})
                response += event({"tool_calls": [{"index": 0, "function": {"arguments": '"docs/edit.txt"}'}}]})
                response += event({}, "tool_calls")
            else:
                if result and prompt == "shell":
                    assert [m["tool_call_id"] for m in messages[-2:]] == ["first", "second"]
                    assert json.loads(messages[-2]["content"])["text"] == "external"
                    assert "docs/edit.txt:1" in json.loads(messages[-1]["content"])["matches"]
                elif result:
                    assert messages[-1]["tool_call_id"] == "call_" + prompt
                    assert ("workspace-alpha" in messages[-1]["content"]) == (prompt == "valid")
                    if prompt in ("office-read", "office-check", "office-grid", "office-slides"):
                        text = json.loads(messages[-1]["content"])["text"]
                        assert text.startswith("Office version "), text
                        if prompt == "office-read":
                            assert "Block 1 项目报告" in text, text
                            calls["office-edit"][1]["version"] = text.splitlines()[0].split()[-1]
                        elif prompt == "office-check":
                            assert "Block 1 Updated" in text and "项目报告" not in text, text
                        elif prompt == "office-grid":
                            assert "A1 12" in text and "A2 =A1*2" in text, text
                        else:
                            assert all(t in text for t in ("Opening", "Body", "Presenter", "Closing")), text
                    if prompt in ("before", "after"):
                        expected_color = "green" if prompt == "before" else "violet"
                        assert "color: " + expected_color in messages[-1]["content"]
                    if prompt == "search":
                        assert "docs/edit.txt:1" in messages[-1]["content"] and "escape.txt" not in messages[-1]["content"]
                    if prompt == "count":
                        assert json.loads(messages[-1]["content"])["output"] == "2"
                    if prompt == "serve":
                        job = json.loads(messages[-1]["content"])
                        assert job["status"] == "started" and job["job_id"]
                        for name in ("logs", "stop-job"):
                            calls[name][1]["job_id"] = job["job_id"]
                    if prompt == "logs":
                        log = json.loads(messages[-1]["content"])
                        assert log["status"] == "running" and log["job_id"] == calls["logs"][1]["job_id"]
                        ports.append(int(log["output"].splitlines()[0]))
                        with socket.create_connection(("127.0.0.1", ports[0]), timeout=2) as client:
                            client.sendall(b"GET / HTTP/1.0\r\nHost: localhost\r\n\r\n")
                            assert b"200 OK" in client.recv(1024)
                    if prompt == "shell-fail":
                        shell = json.loads(messages[-1]["content"])
                        assert shell["exit_code"] == 7 and "shell-fail" in shell["output"]
                    if prompt == "dot-read":
                        assert json.loads(messages[-1]["content"])["text"] == "MODE=example"
                    if prompt == "approve":
                        calls["undo"][1]["call_id"] = json.loads(messages[-1]["content"])["call_id"]
                response = event({"content": "OK"}) + event({}, "stop")
            response += b"data: [DONE]\n\n"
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
    root = Path(temp, "A")
    (root / "docs").mkdir(parents=True)
    (root / "docs/example.txt").write_text("workspace-alpha")
    (root / "docs/edit.txt").write_text("color: green")
    (root / "docs/lines.txt").write_text("a\nb\n")
    (root / "docs/multi.txt").write_text("one\ntwo\nthree\n")
    outside = Path(temp, "outside.txt")
    outside.write_text("workspace-outside")
    refs = root / "skills/format/references"
    refs.mkdir(parents=True)
    (refs.parent / "SKILL.md").write_text("# selected-markdown")
    (refs / "sample.md").write_text("old reference")
    (refs / "escape.md").symlink_to(outside)
    (root / "skills/unselected").mkdir()
    (root / "skills/unselected/SKILL.md").write_text("unselected-guidance")
    (root / "skills/link").symlink_to(refs.parent)
    (root / "escape.txt").symlink_to(outside)
    (root / "link").symlink_to(temp)
    (root / "hard.txt").hardlink_to(outside)
    (root / ".env").write_text("hidden")
    (root / ".env.example").write_text("MODE=example")
    (root / ".gitignore").write_text("temp/")
    (root / ".github/workflows").mkdir(parents=True)
    (root / "invalid").write_bytes(b"\xff")
    (root / "binary").write_bytes(b"abc\0")
    (root / "limit").write_bytes(b"a" * 65536)
    (root / "oversize").write_bytes(b"a" * 65537)
    os.mkfifo(root / "pipe")

    original = Path(temp, "test.sqlite3")
    crash = Path(temp, "crash.sqlite3")
    unknown = Path(temp, "unknown.sqlite3")

    def run(mode, folder, profile=original):
        env = dict(os.environ, ARIAMIST_TEST_TOKEN=token, ARIAMIST_TEST_MODE=mode,
                   ARIAMIST_TEST_URL=f"http://127.0.0.1:{server.server_port}/v1",
                   ARIAMIST_TEST_FOLDER=str(folder), ARIAMIST_TEST_PROFILE=str(profile),
                   ARIAMIST_MODEL="", ARIAMIST_BASE_URL="", ARIAMIST_API_KEY="",
                   no_proxy="127.0.0.1", NO_PROXY="127.0.0.1", XDG_DATA_HOME=temp)
        if mode == "crash":
            with subprocess.Popen([sys.argv[1], "protocols"], env=env, stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL) as proc:
                try:
                    deadline = time.monotonic() + 10
                    with closing(sqlite3.connect(profile)) as observer:
                        while observer.execute("SELECT count(*) FROM ariamist_file_receipts WHERE operation='edit'").fetchone() != (next_edit,):
                            if proc.poll() is not None or time.monotonic() > deadline:
                                raise RuntimeError(f"Missed receipt, turns={turns}, errors={errors}")
                            time.sleep(0.01)
                finally:
                    if proc.poll() is None:
                        proc.kill()
                assert proc.wait(timeout=5) != 0
            return
        proc = subprocess.run([sys.argv[1], "protocols"], env=env, capture_output=True, timeout=20)
        output = proc.stdout + proc.stderr
        assert token.encode() not in output
        if proc.returncode or errors:
            print(output[-1200:].decode(errors="replace"))
            raise RuntimeError(f"{mode}, status={proc.returncode}, turns={turns}, errors={errors}")

    if sys.argv[2:] == ["projects"]:
        legacy = Path(temp, "legacy.sqlite3")
        Path(temp, "A-other/A").mkdir(parents=True)
        run("legacy-tree", root, legacy)
        with closing(sqlite3.connect(legacy)) as db, db:
            db.execute("DELETE FROM ariamist_settings WHERE key='project_tree/v1'")
            last = db.execute("SELECT value FROM ariamist_settings WHERE key='last_session'").fetchone()[0]
        upgraded = []
        for _ in range(2):
            run("legacy-upgraded", root, legacy)
            with closing(sqlite3.connect(legacy)) as db:
                settings = dict(db.execute("SELECT key,value FROM ariamist_settings"))
                assert settings["last_session"] == last
                upgraded.append(json.loads(settings["project_tree/v1"]))
        assert upgraded[0] == upgraded[1]
        Path(temp, "A-extra").mkdir()
        kit = Path(temp, "A-kit")
        (kit / "docs").mkdir(parents=True)
        for alias, directory in [("app", root), ("kit", kit)]:
            (directory / "docs/edit.txt").write_text("color: green")
            (directory / f"{alias}-only.txt").write_text("green")
            (directory / "AGENTS.md").write_text(alias + "-root-guidance")
            (directory / "docs/AGENTS.md").write_text(alias + "-docs-guidance")
        run("projects", root)
        run("projects-restored", root)
        for directory in (root, kit):
            assert (directory / "docs/edit.txt").read_text() == "color: green"
        with closing(sqlite3.connect(original)) as db:
            settings = dict(db.execute("SELECT key,value FROM ariamist_settings"))
            projects = json.loads(settings["project_tree/v1"])["nodes"]
            edited = next(node for node in projects if node["name"] == "Edited")
            folders = [item["folder"] for item in edited["roots"]]
            assert [settings["workspace/" + key].split("\n", 1)[1] for key in folders] == [str(kit), str(root)]
            assert [settings["folder_trust/" + key] for key in folders] == ["trusted", "untrusted"]
            assert not any(value.endswith("\n" + str(Path(temp, "A-other/A")))
                           for key, value in settings.items() if key.startswith("workspace/"))
            for marker in (b"app-docs-guidance", b"kit-root-guidance", b"project-guidance"):
                assert not db.execute("SELECT 1 FROM agentkit_store_records WHERE instr(data, ?)", (marker,)).fetchone()
            assert db.execute("SELECT COUNT(*) FROM ariamist_file_receipts").fetchone() == (2,)
            assert db.execute("SELECT COUNT(DISTINCT workspace) FROM ariamist_file_receipts").fetchone() == (1,)
        server.shutdown()
        thread.join()
        sys.exit(0)

    if sys.argv[2:] == ["review"]:
        (root / "docs/source.cpp").write_text('auto color = "red";')
        (root / "docs/report.csv").write_text("color,count\nred,2")
        run("review", root)
        assert (root / "docs/edit.txt").read_text() == "color: blue"
        run("review-restored", root)
        assert (root / "docs/edit.txt").read_text() == "external"
        assert (root / "docs/source.cpp").read_text() == 'auto color = "blue";'
        assert (root / "docs/report.csv").read_text() == "color,count\nblue,2"
        assert [(prompt, result) for prompt, result, _ in turns] == [
            (prompt, result) for prompt in ("approve", "code", "report") for result in (False, True)]
        server.shutdown()
        thread.join()
        sys.exit(0)

    if sys.argv[2:] == ["office"]:
        run("office", root)
        assert [(prompt, result) for prompt, result, _ in turns] == [
            ("office-" + action, result) for action in
            ("deny", "new", "read", "edit", "check", "sheet", "grid", "deck", "slides") for result in (False, True)]
        assert not (root / "docs/revoked.docx").exists()
        with closing(sqlite3.connect(original)) as db:
            assert db.execute("SELECT count(*) FROM ariamist_file_receipts WHERE operation='office'").fetchone() == (4,)
        server.shutdown()
        thread.join()
        sys.exit(0)

    personal = Path(temp, "personal")
    personal.mkdir()
    run("personal", root, personal / "test.sqlite3")
    assert (personal / "skills").is_dir()
    run("deepseek", root, Path(temp, "deepseek.sqlite3"))
    run("deepseek-restored", root, Path(temp, "deepseek.sqlite3"))
    run("folder", root)
    assert Path(temp, "skills").is_dir()
    assert len(ports) == 1
    with socket.socket() as client:
        client.settimeout(1)
        assert client.connect_ex(("127.0.0.1", ports[0])) != 0, "orphaned background server"
    ui_profile = Path(temp, "shell-ui.sqlite3")
    with closing(sqlite3.connect(original)) as db, closing(sqlite3.connect(ui_profile)) as copy:
        db.backup(copy)
        call, = db.execute("SELECT call FROM ariamist_file_receipts WHERE operation='shell' AND after='7'").fetchone()
    subprocess.run([sys.argv[1], "shell-log-ui", str(ui_profile), call],
                   env=dict(os.environ, XDG_DATA_HOME=temp), check=True, timeout=25)
    # The chat UI restores access automatically for trusted folders. Exercise explicit consent.
    with closing(sqlite3.connect(ui_profile)) as db, db:
        db.execute("""INSERT OR REPLACE INTO ariamist_settings (key, value)
                      SELECT 'folder_trust/' || substr(key, 11), 'untrusted'
                      FROM ariamist_settings WHERE key GLOB 'workspace/*'""")
    preview = ui_profile.parent / "skills/format/SKILL.md"
    preview.parent.mkdir(parents=True)
    preview.write_text("personal-preview")
    subprocess.run([sys.argv[1], "skills-ui", str(ui_profile)],
                   env=dict(os.environ, XDG_DATA_HOME=temp), check=True, timeout=25)
    preview.unlink()
    with sqlite3.connect(Path(temp, "test.sqlite3")) as db:
        assert db.execute("SELECT removed,inserted FROM ariamist_file_receipts WHERE operation='edit' ORDER BY rowid").fetchall() == [
            ("green", "violet"), ("violet", "green"), (created_text, edited_text), ("temp/", "build/"), ("one\ntwo\nthree", "ONE\ntwo\nTHREE")]
    assert (root / "docs/edit.txt").read_text() == "external"
    assert (root / "docs/created.txt").read_text() == edited_text
    assert (root / ".gitignore").read_text() == "build/"
    assert (root / ".github/workflows/build.yml").read_text() == "name: check\n"
    assert (root / "docs/multi.txt").read_text() == "ONE\ntwo\nTHREE\n"
    assert not list(root.rglob(".ariamist-*"))
    assert (root / "marker").is_dir() and not Path(temp, "marker").exists()
    # Hold the AgentKit commit after the host has durably recorded the replacement.
    with closing(sqlite3.connect(original)) as db, closing(sqlite3.connect(crash)) as copy:
        db.backup(copy)
        next_edit = 1 + copy.execute("SELECT count(*) FROM ariamist_file_receipts WHERE operation='edit'").fetchone()[0]
        copy.executescript(f"""
            CREATE TRIGGER pause_result BEFORE INSERT ON agentkit_store_commits
            WHEN (SELECT count(*) FROM ariamist_file_receipts WHERE operation='edit') = {next_edit} BEGIN
                SELECT (WITH RECURSIVE delay(n) AS (
                    VALUES(0) UNION ALL SELECT n+1 FROM delay WHERE n<100000000
                ) SELECT max(n) FROM delay);
            END;
        """)
    target = root / "docs/edit.txt"
    target.write_text("color: green")
    run("crash", root, crash)
    assert target.read_text() == "color: violet"
    modified = target.stat()
    with closing(sqlite3.connect(crash)) as db, closing(sqlite3.connect(unknown)) as copy:
        db.execute("DROP TRIGGER pause_result")
        db.backup(copy)
        copy.execute("DELETE FROM ariamist_file_receipts WHERE rowid=(SELECT max(rowid) FROM ariamist_file_receipts)")
        copy.commit()
    run("verified", root, crash)
    run("unknown", root, unknown)
    assert target.stat().st_ino == modified.st_ino and target.stat().st_ctime_ns == modified.st_ctime_ns
    # Upgrade a real legacy folder chat without changing the AgentKit history or receipts.
    with closing(sqlite3.connect(original)) as db, db:
        db.execute("DELETE FROM ariamist_settings WHERE key='project_tree/v1'")
        last = db.execute("SELECT value FROM ariamist_settings WHERE key='last_session'").fetchone()[0]
    run("unsupported", root)
    with closing(sqlite3.connect(original)) as db:
        tree = json.loads(db.execute("SELECT value FROM ariamist_settings WHERE key='project_tree/v1'").fetchone()[0])
        assert len(tree["nodes"]) == 1 and tree["chats"][last]["current"] == tree["nodes"][0]["roots"][0]["folder"]
        assert len(tree["chats"]) == 1
    moved = root.rename(Path(temp, "moved"))
    root.mkdir()
    run("moved", moved)
    with closing(sqlite3.connect(original)) as db:
        assert db.execute("SELECT count(*) FROM ariamist_file_receipts").fetchone() == (15,)
    run("forgotten", moved)
    with closing(sqlite3.connect(original)) as db:
        assert db.execute("SELECT count(*) FROM ariamist_file_receipts").fetchone() == (0,)
    assert "tools/list" in external_methods and "tools/call" not in external_methods
    assert [(prompt, result) for prompt, result, _ in turns] == [
        ("personal-skill", False), ("personal-skill", True),
        ("ordinary", False), ("use-skill", False), ("use-skill", True), ("valid", False), ("valid", True),
        ("outside", False), ("outside", True), ("symlink", False), ("symlink", True),
        ("search", False), ("search", True), ("deny", False), ("deny", True), ("cancel", False),
        ("before", False), ("before", True), ("approve", False), ("approve", True),
        ("after", False), ("after", True), ("external", False), ("external", True), ("undo", False), ("undo", True),
        ("conflict", False), ("conflict", True), ("unknown-command", False), ("unknown-command", True),
        ("outside-command", False), ("outside-command", True), ("deny-command", False), ("deny-command", True),
        ("make", False), ("make", True), ("count", False), ("count", True),
        ("deny-sudo", False), ("deny-sudo", True), ("deny-pkexec", False), ("deny-pkexec", True),
        ("shell", False), ("shell", True), ("shell", True), ("shell-fail", False), ("shell-fail", True),
        ("deny-shell", False), ("deny-shell", True),
        ("deny-job", False), ("deny-job", True), ("serve", False), ("serve", True),
        ("logs", False), ("logs", True), ("stop-job", False), ("stop-job", True),
        ("watch", False), ("watch", True), ("create", False), ("create", True),
        ("big-edit", False), ("big-edit", True), ("dot-read", False), ("dot-read", True),
        ("dot-edit", False), ("dot-edit", True), ("dot-create", False), ("dot-create", True),
        ("multi-hunk", False), ("multi-hunk", True), ("revoked", False), ("crash", False), ("unsupported", False)]
    server.shutdown()
    thread.join()
