#!/usr/bin/env python3
"""Check one page in a running R Chromium over the DevTools protocol.

    cdp.py PORT URL OUT.png [--timeout SECONDS]

PORT is a host port that reaches the browser's --remote-debugging-port (the
smoke test forwards it over ssh). Waits for a page target, then for
document.readyState == "complete", reads the title and the body text, saves a
PNG from Page.captureScreenshot and prints one JSON line with the results.
Exit status 0 when the page loaded and drew something, 1 otherwise.

Standard library only: the host needs nothing beyond python3.
"""
import base64
import json
import os
import socket
import struct
import sys
import time
import urllib.request


class WebSocket:
    """Just enough of RFC 6455 for DevTools: text frames, client masking."""

    def __init__(self, url, timeout):
        assert url.startswith("ws://")
        rest = url[5:]
        hostport, path = rest.split("/", 1)
        host, port = hostport.rsplit(":", 1)
        self.sock = socket.create_connection((host, int(port)), timeout=timeout)
        key = base64.b64encode(os.urandom(16)).decode()
        req = ("GET /%s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\n"
               "Connection: Upgrade\r\nSec-WebSocket-Key: %s\r\n"
               "Sec-WebSocket-Version: 13\r\n\r\n" % (path, hostport, key))
        self.sock.sendall(req.encode())
        head = b""
        while b"\r\n\r\n" not in head:
            chunk = self.sock.recv(1)
            if not chunk:
                raise ConnectionError("websocket handshake: connection closed")
            head += chunk
        if b" 101 " not in head.split(b"\r\n", 1)[0]:
            raise ConnectionError("websocket handshake failed: %r" % head[:200])

    def _recv_exact(self, n):
        buf = b""
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise ConnectionError("websocket closed")
            buf += chunk
        return buf

    def send(self, text):
        data = text.encode()
        head = bytearray([0x81])
        n = len(data)
        if n < 126:
            head.append(0x80 | n)
        elif n < 65536:
            head.append(0x80 | 126)
            head += struct.pack(">H", n)
        else:
            head.append(0x80 | 127)
            head += struct.pack(">Q", n)
        mask = os.urandom(4)
        head += mask
        self.sock.sendall(bytes(head) + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))

    def recv(self):
        message = b""
        while True:
            b0, b1 = self._recv_exact(2)
            op = b0 & 0x0F
            n = b1 & 0x7F
            if n == 126:
                n = struct.unpack(">H", self._recv_exact(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", self._recv_exact(8))[0]
            payload = self._recv_exact(n)
            if op == 8:
                raise ConnectionError("websocket closed by the browser")
            if op == 9:  # ping
                continue
            message += payload
            if b0 & 0x80:
                return message.decode("utf-8", "replace")


class Page:
    def __init__(self, ws_url, timeout):
        self.ws = WebSocket(ws_url, timeout)
        self.next_id = 0
        self.crashed = False

    def call(self, method, **params):
        self.next_id += 1
        mid = self.next_id
        self.ws.send(json.dumps({"id": mid, "method": method, "params": params}))
        while True:
            msg = json.loads(self.ws.recv())
            if msg.get("method") in ("Inspector.targetCrashed", "Inspector.detached"):
                self.crashed = True
                raise RuntimeError("renderer went away (%s)" % msg["method"])
            if msg.get("id") == mid:
                if "error" in msg:
                    raise RuntimeError("%s: %s" % (method, msg["error"]))
                return msg.get("result", {})

    def eval(self, expr):
        r = self.call("Runtime.evaluate", expression=expr, returnByValue=True)
        if "exceptionDetails" in r:
            raise RuntimeError("evaluate %s: %s" % (expr, r["exceptionDetails"]))
        return r["result"].get("value")


def page_target(port, deadline):
    last = "no answer"
    while time.time() < deadline:
        try:
            with urllib.request.urlopen("http://127.0.0.1:%d/json/list" % port, timeout=5) as r:
                targets = json.load(r)
            pages = [t for t in targets if t.get("type") == "page" and t.get("webSocketDebuggerUrl")]
            if pages:
                return pages[0]
            last = "no page target yet"
        except Exception as e:  # not up yet, or the tunnel is still coming up
            last = str(e)
        time.sleep(2)
    raise TimeoutError("DevTools endpoint: %s" % last)


def main():
    args = sys.argv[1:]
    timeout = 90.0
    if "--timeout" in args:
        i = args.index("--timeout")
        timeout = float(args[i + 1])
        del args[i:i + 2]
    port, url, png = int(args[0]), args[1], args[2]
    deadline = time.time() + timeout
    res = {"url": url, "ok": False, "readyState": None, "title": None,
           "href": None, "textLength": 0, "screenshot": None, "error": None}
    try:
        target = page_target(port, deadline)
        page = Page(target["webSocketDebuggerUrl"].replace("localhost", "127.0.0.1")
                    .replace("ws://127.0.0.1:9222", "ws://127.0.0.1:%d" % port), 30)
        page.call("Inspector.enable")
        page.call("Page.enable")
        while True:
            state = page.eval("document.readyState")
            res["readyState"] = state
            if state == "complete" or time.time() > deadline:
                break
            time.sleep(1)
        # Give late layout and web fonts a moment before the picture.
        time.sleep(3)
        res["href"] = page.eval("location.href")
        res["title"] = page.eval("document.title")
        res["textLength"] = page.eval("document.body ? document.body.innerText.trim().length : 0") or 0
        res["textSample"] = (page.eval("document.body ? document.body.innerText.trim().slice(0, 80) : ''") or "").replace("\n", " ")
        shot = page.call("Page.captureScreenshot", format="png")
        data = base64.b64decode(shot["data"])
        with open(png, "wb") as f:
            f.write(data)
        res["screenshot"] = png
        res["screenshotBytes"] = len(data)
        problems = []
        if res["readyState"] != "complete":
            problems.append("readyState=%s" % res["readyState"])
        if not res["title"]:
            problems.append("empty title")
        if res["textLength"] <= 0:
            problems.append("empty body text")
        if res["href"].startswith("chrome-error:"):
            problems.append("error page (%s)" % res["href"])
        res["error"] = "; ".join(problems) or None
        res["ok"] = not problems
    except Exception as e:
        res["error"] = "%s: %s" % (type(e).__name__, e)
    print(json.dumps(res, ensure_ascii=False))
    return 0 if res["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
