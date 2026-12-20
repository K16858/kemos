#!/usr/bin/env python3
"""Mock of the four LLM APIs the KEMOS agent speaks (plain HTTP, stdlib only).

usage: mock_ai.py --flavor claude|openai|gemini|compat [--port N] [--bind ADDR]
                  [--api-key KEY] [--chunked]

Each server speaks one flavor and validates requests strictly: auth header,
required fields, tool definitions, and that every tool call is answered by a
matching tool result. The reply depends on the last user text:

  error:overloaded | error:auth | error:plain | error:badjson | error:empty
                     failure responses
  tool shell <cmd>   asks for the shell tool with <cmd>
  tool read <path>   asks for read_file
  tool write <path> <text>
  tool bigwrite <path>   write_file with 6000 bytes
  tool two           asks for two shell calls in one turn
  tool loop          asks for a shell call again after every result
  tool badargs       asks for the shell tool with arguments that are not JSON
  anything else      "Mock reply to: <text>"

After tool results the reply is "tool result: " followed by the results.
`requests` collects dicts (path, headers, body, conversation).
"""
import argparse
import json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

DEFAULT_KEY = "dummy-not-a-real-key"
TOOLS = {"shell", "read_file", "write_file"}
BIG = "abcdefghij" * 600


class Reject(Exception):
    def __init__(self, status, kind, message):
        super().__init__(message)
        self.status, self.kind, self.message = status, kind, message


def bad(message):
    return Reject(400, "invalid_request_error", message)


def need(cond, message):
    if not cond:
        raise bad(message)


def check_tools(names):
    need(set(names) == TOOLS, "tools: %r" % (names,))


# Each parse_* returns a normalized conversation: a list of
# {"role": "user"|"assistant"|"tool", "text", "calls": [(id, name, args)], "id", "name"}
def parse_claude(path, headers, body, key, compat):
    need(path == "/v1/messages", "bad path " + path)
    if headers.get("x-api-key") != key:
        raise Reject(401, "authentication_error", "invalid x-api-key")
    need(headers.get("anthropic-version") == "2023-06-01", "bad anthropic-version")
    need(headers.get("content-type") == "application/json", "bad content-type")
    need(isinstance(body.get("model"), str) and body["model"], "model missing")
    need(isinstance(body.get("max_tokens"), int) and body["max_tokens"] > 0, "max_tokens invalid")
    need(isinstance(body.get("system"), str) and body["system"], "system missing")
    check_tools([t["name"] for t in body.get("tools", [])])
    for t in body["tools"]:
        need(t.get("description") and t["input_schema"]["type"] == "object", "tool schema")
    conv, pending = [], []
    for m in body.get("messages", []):
        need(m.get("role") in ("user", "assistant"), "bad role")
        content = m["content"]
        if isinstance(content, str):
            need(not pending, "tool_use without tool_result")
            conv.append({"role": m["role"], "text": content, "calls": []})
            continue
        if m["role"] == "assistant":
            need(not pending, "tool_use without tool_result")
            text = "".join(b["text"] for b in content if b["type"] == "text")
            calls = [(b["id"], b["name"], b["input"]) for b in content if b["type"] == "tool_use"]
            need(all(isinstance(c[2], dict) for c in calls), "input must be an object")
            need(text or calls, "empty assistant message")
            pending = [c[0] for c in calls]
            conv.append({"role": "assistant", "text": text, "calls": calls})
        else:
            for b in content:
                need(b["type"] == "tool_result", "user blocks must be tool_result")
                need(b["tool_use_id"] in pending, "unexpected tool_result")
                need(isinstance(b["content"], str) and b["content"], "tool_result content")
                pending.remove(b["tool_use_id"])
                conv.append({"role": "tool", "text": b["content"], "id": b["tool_use_id"],
                             "error": b.get("is_error", False)})
    need(not pending, "tool_use without tool_result")
    return conv


def parse_openai(path, headers, body, key, compat):
    need(path == "/v1/chat/completions", "bad path " + path)
    auth = headers.get("authorization")
    if key == "":
        need(auth is None, "no Authorization header expected")
    elif auth != "Bearer " + key:
        raise Reject(401, "invalid_api_key", "Incorrect API key provided")
    need(isinstance(body.get("model"), str) and body["model"], "model missing")
    field = "max_tokens" if compat else "max_completion_tokens"
    other = "max_completion_tokens" if compat else "max_tokens"
    need(isinstance(body.get(field), int) and body[field] > 0 and other not in body,
         field + " invalid")
    check_tools([t["function"]["name"] for t in body.get("tools", [])])
    for t in body["tools"]:
        need(t["type"] == "function" and t["function"]["description"]
             and t["function"]["parameters"]["type"] == "object", "tool schema")
    msgs = body["messages"]
    need(msgs and msgs[0]["role"] == "system" and msgs[0]["content"], "system missing")
    conv, pending = [], []
    for m in msgs[1:]:
        if m["role"] == "user":
            need(not pending, "tool_calls without tool messages")
            need(isinstance(m["content"], str), "user content")
            conv.append({"role": "user", "text": m["content"], "calls": []})
        elif m["role"] == "assistant":
            need(not pending, "tool_calls without tool messages")
            calls = []
            for c in m.get("tool_calls", []):
                need(c["type"] == "function" and isinstance(c["function"]["arguments"], str),
                     "arguments must be a string")
                calls.append((c["id"], c["function"]["name"], json.loads(c["function"]["arguments"])))
            need(m["content"] or calls, "empty assistant message")
            pending = [c[0] for c in calls]
            conv.append({"role": "assistant", "text": m["content"] or "", "calls": calls})
        else:
            need(m["role"] == "tool" and m["tool_call_id"] in pending, "unexpected tool message")
            need(isinstance(m["content"], str) and m["content"], "tool content")
            pending.remove(m["tool_call_id"])
            conv.append({"role": "tool", "text": m["content"], "id": m["tool_call_id"]})
    need(not pending, "tool_calls without tool messages")
    return conv


def parse_gemini(path, headers, body, key, compat):
    need(path.startswith("/v1beta/models/") and path.endswith(":generateContent"),
         "bad path " + path)
    if headers.get("x-goog-api-key") != key:
        raise Reject(403, "PERMISSION_DENIED", "API key not valid")
    need(body["systemInstruction"]["parts"][0]["text"], "system missing")
    need(body["generationConfig"]["maxOutputTokens"] > 0, "maxOutputTokens invalid")
    decls = body["tools"][0]["functionDeclarations"]
    check_tools([d["name"] for d in decls])
    need(all(d["description"] and d["parameters"]["type"] == "object" for d in decls), "tool schema")
    conv, pending = [], []
    for m in body["contents"]:
        need(m["role"] in ("user", "model"), "bad role")
        parts = m["parts"]
        if m["role"] == "model":
            need(not pending, "functionCall without functionResponse")
            text = "".join(p.get("text", "") for p in parts)
            calls = []
            for p in parts:
                if "functionCall" in p:
                    need(p.get("thoughtSignature", "").startswith("sig-"), "thoughtSignature not echoed")
                    f = p["functionCall"]
                    calls.append((f["name"], f["name"], f["args"]))
            need(text or calls, "empty model message")
            pending = [c[0] for c in calls]
            conv.append({"role": "assistant", "text": text, "calls": calls})
        elif all("text" in p for p in parts):
            need(not pending, "functionCall without functionResponse")
            conv.append({"role": "user", "text": "".join(p["text"] for p in parts), "calls": []})
        else:
            for p in parts:
                r = p["functionResponse"]
                need(r["name"] in pending, "unexpected functionResponse")
                pending.remove(r["name"])
                value = r["response"].get("result", r["response"].get("error"))
                need(isinstance(value, str) and value, "response content")
                conv.append({"role": "tool", "text": value, "id": r["name"]})
    need(not pending, "functionCall without functionResponse")
    return conv


def decide(conv):
    """Returns ("text", str) or ("calls", [(name, args)])."""
    last = conv[-1]
    if last["role"] == "tool":
        results = []
        for m in reversed(conv):
            if m["role"] != "tool":
                break
            results.insert(0, m["text"])
        prompt = [m for m in conv if m["role"] == "user"][-1]["text"]
        if prompt == "tool loop":
            return "calls", [("shell", {"command": "hello"})]
        return "text", "tool result: " + " | ".join(results)[:1500]
    text = last["text"]
    words = text.split(" ")
    if words[0] == "tool":
        kind = words[1]
        if kind == "shell":
            return "calls", [("shell", {"command": " ".join(words[2:])})]
        if kind == "read":
            return "calls", [("read_file", {"path": words[2]})]
        if kind == "write":
            return "calls", [("write_file", {"path": words[2], "content": " ".join(words[3:])})]
        if kind == "bigwrite":
            return "calls", [("write_file", {"path": words[2], "content": BIG})]
        if kind == "two":
            return "calls", [("shell", {"command": "heap"}), ("shell", {"command": "uptime"})]
        if kind == "loop":
            return "calls", [("shell", {"command": "hello"})]
        if kind == "badargs":
            return "calls", [("shell", "{not json")]
    return "text", "Mock reply to: " + text


def error_body(flavor, status, kind, message):
    if flavor == "claude":
        return {"type": "error", "error": {"type": kind, "message": message}}
    if flavor == "gemini":
        return {"error": {"code": status, "message": message, "status": kind}}
    return {"error": {"message": message, "type": kind}}


def render(flavor, kind, payload, serial):
    if kind == "text":
        if flavor == "claude":
            return {"type": "message", "role": "assistant", "stop_reason": "end_turn",
                    "content": [{"type": "text", "text": payload}]}
        if flavor == "gemini":
            return {"candidates": [{"content": {"role": "model", "parts": [{"text": payload}]},
                                    "finishReason": "STOP"}]}
        return {"choices": [{"index": 0, "finish_reason": "stop",
                             "message": {"role": "assistant", "content": payload}}]}
    if flavor == "claude":
        blocks = [{"type": "tool_use", "id": "toolu_%d_%d" % (serial, i), "name": n, "input": a}
                  for i, (n, a) in enumerate(payload)]
        return {"type": "message", "role": "assistant", "stop_reason": "tool_use",
                "content": [{"type": "text", "text": "calling tools"}] + blocks}
    if flavor == "gemini":
        parts = [{"functionCall": {"name": n, "args": a}, "thoughtSignature": "sig-%d" % serial}
                 for n, a in payload]
        return {"candidates": [{"content": {"role": "model", "parts": parts},
                                "finishReason": "STOP"}]}
    calls = [{"id": "call_%d_%d" % (serial, i), "type": "function",
              "function": {"name": n, "arguments": a if isinstance(a, str) else json.dumps(a)}}
             for i, (n, a) in enumerate(payload)]
    return {"choices": [{"index": 0, "finish_reason": "tool_calls",
                         "message": {"role": "assistant", "content": None, "tool_calls": calls}}]}


def make_server(flavor, port=0, bind="127.0.0.1", api_key=DEFAULT_KEY, chunked=False):
    parse = {"claude": parse_claude, "openai": parse_openai, "compat": parse_openai,
             "gemini": parse_gemini}[flavor]

    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def send_body(self, status, data):
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Connection", "close")
            if chunked:
                self.send_header("Transfer-Encoding", "chunked")
                self.end_headers()
                for i in range(0, len(data), 700):
                    piece = data[i:i + 700]
                    self.wfile.write(b"%x\r\n%s\r\n" % (len(piece), piece))
                self.wfile.write(b"0\r\n\r\n")
            else:
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)
            self.close_connection = True

        def do_POST(self):
            raw = self.rfile.read(int(self.headers.get("Content-Length", 0)))
            entry = {"path": self.path, "headers": {k.lower(): v for k, v in self.headers.items()},
                     "raw": raw, "conversation": None}
            server.requests.append(entry)
            try:
                try:
                    body = json.loads(raw)
                except ValueError:
                    raise bad("body is not JSON")
                conv = parse(self.path, entry["headers"], body, api_key, flavor == "compat")
                need(conv and conv[0]["role"] == "user", "first message must be from the user")
                entry["conversation"] = conv
                prompt = conv[-1]["text"] if conv[-1]["role"] == "user" else ""
                if prompt.startswith("error:"):
                    what = prompt[6:]
                    if what == "overloaded":
                        raise Reject(529, "overloaded_error", "Overloaded")
                    if what == "auth":
                        raise Reject(401, "authentication_error", "invalid key")
                    if what == "plain":
                        self.send_body(500, b"boom: not json")
                        return
                    if what == "badjson":
                        self.send_body(200, b"{not json")
                        return
                    if what == "empty":
                        self.send_body(200, json.dumps(render(flavor, "text", "", 0)).encode())
                        return
                kind, payload = decide(conv)
                server.serial += 1
                data = json.dumps(render(flavor, kind, payload, server.serial)).encode()
                self.send_body(200, data)
            except Reject as e:
                self.send_body(e.status, json.dumps(
                    error_body(flavor, e.status, e.kind, e.message)).encode())

        def log_message(self, *args):
            pass

    server = ThreadingHTTPServer((bind, port), Handler)
    server.requests = []
    server.serial = 0
    return server


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--flavor", required=True, choices=["claude", "openai", "gemini", "compat"])
    ap.add_argument("--port", type=int, default=8780)
    ap.add_argument("--bind", default="127.0.0.1")
    ap.add_argument("--api-key", default=DEFAULT_KEY)
    ap.add_argument("--chunked", action="store_true")
    args = ap.parse_args()
    make_server(args.flavor, args.port, args.bind, args.api_key, args.chunked).serve_forever()
