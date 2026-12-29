"""Local A2A 1.0 text demo for Ariamist. No dependencies or external calls."""

import json
import time
import uuid
from http.server import BaseHTTPRequestHandler, HTTPServer


class Handler(BaseHTTPRequestHandler):
    tasks = {}

    def reply(self, value):
        body = json.dumps(value).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path != "/.well-known/agent-card.json":
            return self.send_error(404)
        self.reply({
            "name": "Ariamist Echo",
            "description": "Local text task demo",
            "version": "1.0.0",
            "supportedInterfaces": [{"protocolBinding": "JSONRPC", "protocolVersion": "1.0",
                                     "url": f"http://127.0.0.1:{self.server.server_port}/rpc"}],
            "capabilities": {},
            "defaultInputModes": ["text/plain"],
            "defaultOutputModes": ["text/plain"],
            "skills": [{"id": "echo", "name": "Echo", "description": "Echo text", "tags": ["echo"]}],
        })

    def do_POST(self):
        if self.path != "/rpc":
            return self.send_error(404)
        try:
            size = int(self.headers["Content-Length"])
            if not 0 < size <= 65536:
                return self.send_error(413)
            rpc = json.loads(self.rfile.read(size))
            method, params = rpc["method"], rpc["params"]
            response = {"jsonrpc": "2.0", "id": rpc["id"]}
            if method == "SendMessage":
                task_id = str(uuid.uuid4())
                prompt = params["message"]["parts"][0]["text"]
                if not isinstance(prompt, str):
                    return self.send_error(400)
                self.tasks[task_id] = (time.monotonic(), prompt, False, params["message"].get("contextId") or task_id)
            elif method in ("CancelTask", "GetTask"):
                task_id = params["id"]
            else:
                return self.reply({**response, "error": {"code": -32601, "message": "Unknown method"}})
            if task_id not in self.tasks:
                return self.reply({**response, "error": {"code": -32001, "message": "Unknown task"}})
            start, prompt, canceled, context_id = self.tasks[task_id]
            if method == "CancelTask" and time.monotonic() - start < 6:
                canceled = True
                self.tasks[task_id] = (start, prompt, canceled, context_id)
            state = "CANCELED" if canceled else "COMPLETED" if time.monotonic() - start >= 6 else "WORKING"
            task = {"id": task_id, "contextId": context_id, "status": {"state": "TASK_STATE_" + state}}
            if state == "COMPLETED":
                task["artifacts"] = [{"artifactId": task_id, "parts": [{"text": "Echo: " + prompt}]}]
            self.reply({**response, "result": {"task": task} if method == "SendMessage" else task})
        except (KeyError, IndexError, ValueError, TypeError):
            self.send_error(400)


if __name__ == "__main__":
    with HTTPServer(("127.0.0.1", 8765), Handler) as server:
        print("Ariamist demo at http://127.0.0.1:8765", flush=True)
        server.serve_forever()
