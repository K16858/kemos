#!/usr/bin/env python3
"""Mock of the Anthropic Messages API for testing `ai` (plain HTTP, stdlib only).

usage: mock_claude.py [--port N] [--bind ADDR] [--api-key KEY]

POST /v1/messages is validated (x-api-key, anthropic-version, content-type,
JSON body with model, max_tokens and one user message) and answered with a
canned reply that echoes the prompt. A prompt starting with "error:" selects a
failure instead: error:overloaded (529), error:auth (401), error:badjson (200,
not JSON), error:noerror (500 without an error object), error:multi (text
blocks around a non-text block). Invalid requests get a 400 error object.
"""
import argparse
import json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

DEFAULT_KEY = "sk-ant-dummy-not-a-real-key"


def error_body(kind, message):
    return {"type": "error", "error": {"type": kind, "message": message}}


def validate(headers, raw, api_key):
    if headers.get("x-api-key") != api_key:
        return 401, error_body("authentication_error", "invalid x-api-key")
    if headers.get("anthropic-version") != "2023-06-01":
        return 400, error_body("invalid_request_error", "bad anthropic-version")
    if headers.get("content-type") != "application/json":
        return 400, error_body("invalid_request_error", "bad content-type")
    try:
        body = json.loads(raw)
    except ValueError:
        return 400, error_body("invalid_request_error", "body is not JSON")
    model = body.get("model")
    tokens = body.get("max_tokens")
    messages = body.get("messages")
    if not isinstance(model, str) or not model:
        return 400, error_body("invalid_request_error", "model missing")
    if not isinstance(tokens, int) or isinstance(tokens, bool) or tokens < 1:
        return 400, error_body("invalid_request_error", "max_tokens invalid")
    if (not isinstance(messages, list) or len(messages) != 1
            or messages[0].get("role") != "user"
            or not isinstance(messages[0].get("content"), str)):
        return 400, error_body("invalid_request_error", "messages invalid")
    return 200, body


def reply(body):
    prompt = body["messages"][0]["content"]
    usage = {"input_tokens": len(prompt), "output_tokens": 7}
    message = {"id": "msg_mock", "type": "message", "role": "assistant",
               "model": body["model"], "stop_reason": "end_turn",
               "stop_sequence": None, "usage": usage}
    if prompt == "error:overloaded":
        return 529, error_body("overloaded_error", "Overloaded"), None
    if prompt == "error:auth":
        return 401, error_body("authentication_error", "invalid x-api-key"), None
    if prompt == "error:badjson":
        return 200, None, b"{not json"
    if prompt == "error:noerror":
        return 500, {"detail": "boom"}, None
    if prompt == "error:multi":
        message["content"] = [{"type": "text", "text": "one "},
                              {"type": "tool_use", "id": "t", "name": "n", "input": {}},
                              {"type": "text", "text": "two"}]
        message["stop_reason"] = "max_tokens"
    else:
        message["content"] = [{"type": "text", "text": "Mock reply to: " + prompt}]
    return 200, message, None


def make_server(port=0, bind="127.0.0.1", api_key=DEFAULT_KEY):
    """Returns a ThreadingHTTPServer; `requests` collects (path, headers, body)."""
    class Handler(BaseHTTPRequestHandler):
        def do_POST(self):
            raw = self.rfile.read(int(self.headers.get("Content-Length", 0)))
            server.requests.append((self.path, dict(self.headers), raw))
            if self.path != "/v1/messages":
                status, body, data = 404, error_body("not_found_error", "no route"), None
            else:
                status, body = validate(self.headers, raw, api_key)
                data = None
                if status == 200:
                    status, body, data = reply(body)
            if data is None:
                data = json.dumps(body).encode()
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def log_message(self, *args):
            pass

    server = ThreadingHTTPServer((bind, port), Handler)
    server.requests = []
    return server


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8780)
    ap.add_argument("--bind", default="127.0.0.1")
    ap.add_argument("--api-key", default=DEFAULT_KEY)
    args = ap.parse_args()
    make_server(args.port, args.bind, args.api_key).serve_forever()
