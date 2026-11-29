#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ajie
# SPDX-License-Identifier: Apache-2.0
"""在线更新来源回退的本地模拟服务（主机测试用）：/ok 返回 200 和固定内容，/err500 返回 500，/hang 接住连接后不回应，
/html 返回 200 但不是 JSON。第一行打印监听端口，之后一直运行直到被杀。
Local mock for the update source-fallback host test: /ok gives 200 and fixed content, /err500 gives 500, /hang accepts and
never answers, /html gives 200 that is not JSON. Prints the port on its first line and runs until killed."""
import http.server
import socketserver
import sys
import time

BODY = b'{"version": "9.9.9", "ok": true}'


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        if self.path.startswith("/ok"):
            self.send_response(200); self.send_header("Content-Length", str(len(BODY))); self.end_headers(); self.wfile.write(BODY)
        elif self.path.startswith("/err500"):
            self.send_response(500); self.send_header("Content-Length", "0"); self.end_headers()
        elif self.path.startswith("/html"):
            b = b"<html>blocked</html>"
            self.send_response(200); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
        elif self.path.startswith("/hang"):
            time.sleep(30)
        else:
            self.send_response(404); self.send_header("Content-Length", "0"); self.end_headers()


class S(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True


srv = S(("127.0.0.1", 0), H)
print(srv.server_address[1], flush=True)
srv.serve_forever()
