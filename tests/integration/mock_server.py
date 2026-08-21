#!/usr/bin/env python3
"""RT-Forge 集成测试用 mock OpenAI SSE 服务器。

行为：
- 解析请求体 messages，根据最后一个 user 消息内容决定返回：
  * 含 __READ__  → 返回 read_file 工具调用
  * 含 __WRITE__ → 返回 write_file 工具调用
  * 含 __DELETE__→ 返回 delete_file 工具调用
  * 含 __REPLACE__ → 返回 replace_content 工具调用
- 若请求的 messages 已包含 role=tool 的消息（说明工具已执行）：
  * 返回流式文本 "OK_TOOL_RESULT_RECEIVED:<tool_result>"
- 其他情况返回问候文本。
"""
import json
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import urlparse

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8765


def make_tool_call_chunk(tool_name, args_json, call_id):
    """构造 OpenAI 工具调用流式 chunk 序列（JSON Lines，SSE data 行）。"""
    chunks = []
    # 文本前缀
    chunks.append({"choices": [{"delta": {"content": ""}, "index": 0}]})
    # 工具调用 delta（分两段模拟流式）
    half = len(args_json) // 2
    for part in (args_json[:half], args_json[half:]):
        chunks.append({"choices": [{"delta": {"tool_calls": [{
            "index": 0, "id": call_id, "type": "function",
            "function": {"name": tool_name, "arguments": part},
        }]}, "index": 0}]})
    # 结束标记（finish_reason 位于 choice 内部，符合 OpenAI 协议）
    chunks.append({"choices": [{"delta": {}, "index": 0, "finish_reason": "tool_calls"}]})
    return chunks


def text_chunks(text):
    """构造普通文本流式 chunk 序列。"""
    out = []
    for i in range(0, len(text), 8):
        out.append({"choices": [{"delta": {"content": text[i:i + 8]}, "index": 0}]})
    out.append({"choices": [{"delta": {}, "index": 0}], "finish_reason": "stop"})
    return out


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def do_POST(self):
        path = urlparse(self.path).path
        if not path.endswith("/chat/completions"):
            self.send_response(404)
            self.end_headers()
            return

        length = int(self.headers.get("Content-Length", 0))
        body = self.rfile.read(length)
        try:
            req = json.loads(body)
        except Exception as e:
            with open("/tmp/rtforge_mock_badbody.log", "ab") as f:
                f.write(b"=== parse error: " + str(e).encode() + b"\n")
                f.write(body[:2000])
                f.write(b"\n...TAIL...\n")
                f.write(body[-300:])
                f.write(b"\n===END===\n")
            self.send_response(400)
            self.end_headers()
            return

        messages = req.get("messages", [])
        last_user = ""
        has_tool_result = False
        for m in messages:
            if m.get("role") == "user" and isinstance(m.get("content"), str):
                last_user = m["content"]
            if m.get("role") == "tool":
                has_tool_result = True

        # 记录请求用于调试（可被测试脚本读取）
        roles = [m.get("role") for m in messages]
        with open("/tmp/rtforge_mock_requests.log", "a") as f:
            f.write(json.dumps({"has_tool": has_tool_result, "roles": roles, "last_user": last_user[:50]}) + "\n")

        # 构建 SSE 响应
        if has_tool_result:
            # 提取 tool 结果
            tool_result = ""
            for m in messages:
                if m.get("role") == "tool":
                    tool_result = m.get("content", "")[:80]
            chunks = text_chunks(f"OK_TOOL_RESULT_RECEIVED:{tool_result}")
        elif "__READ__" in last_user:
            chunks = make_tool_call_chunk(
                "read_file", json.dumps({"file_path": "hello.txt"}), "call_read_1")
        elif "__WRITE__" in last_user:
            chunks = make_tool_call_chunk(
                "write_file",
                json.dumps({"file_path": "newfile.txt",
                            "content": "written by mock agent\nline2\n"}),
                "call_write_1")
        elif "__DELETE__" in last_user:
            chunks = make_tool_call_chunk(
                "delete_file", json.dumps({"file_paths": ["todelete.txt"]}), "call_del_1")
        elif "__REPLACE__" in last_user:
            chunks = make_tool_call_chunk(
                "replace_content",
                json.dumps({"file_path": "editme.txt", "old_str": "OLD", "new_str": "NEW"}),
                "call_rep_1")
        else:
            chunks = text_chunks("Hello from mock server")

        # 发送 SSE
        payload = ""
        for chunk in chunks:
            payload += "data: " + json.dumps(chunk) + "\n\n"
        payload += "data: [DONE]\n\n"

        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Content-Length", str(len(payload.encode())))
        self.end_headers()
        self.wfile.write(payload.encode())
        self.wfile.flush()


if __name__ == "__main__":
    server = HTTPServer(("127.0.0.1", PORT), Handler)
    server.serve_forever()
