#!/usr/bin/env python3
"""The input-method and chrome.cookies checks of the smoke test.

    checks.py cookies PORT [--timeout S]
        Waits for the cookieext extension (cookieext/) to open its
        done.html tab, reads the results from that tab's URL fragment in the
        DevTools target list and compares them with what Chrome returns.

    checks.py ime-page PORT [--timeout S]
        Waits for the input-method test page (ime.html), focuses its
        textarea and prints one JSON line: the textarea's box in CSS pixels
        and the window's inner size and device pixel ratio.

    checks.py ime-verdict PAGE.json PROBE.txt [PORT]
        Judges imeprobe's output (PROBE.txt) against the page geometry
        (PAGE.json from ime-page). With PORT, also reads the textarea's value
        to see that the confirmed text arrived.

Each command prints "PASS ..." or "FAIL ..." lines (ime-page: JSON) and exits
0 only when everything passed. PORT is a host port that reaches the browser's
--remote-debugging-port. Standard library only; the DevTools client is
cdp.py's, next to this file.
"""
import json
import os
import re
import sys
import time
import urllib.parse
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cdp import Page  # noqa: E402

# chrome.cookies: what Chrome itself returns for the calls in cookieext/bg.js.
COOKIES_EXPECTED = [
    ("start", "object"),
    ("set", "rch=v1 domain=example.com"),
    ("get", "v1"),
    ("getAll", "rch"),
    ("stores", "0:1"),
    ("remove", "rch"),
    ("afterRemove", "null"),
    ("events", "set:rch:explicit|removed:rch:overwrite|set:rch:explicit|removed:rch:explicit"),
    ("done", "ok"),
]

IME_CONFIRMED = "言語"  # 言語, what imeprobe confirms at the end
SLACK = 2  # pixels of rounding allowed in geometry comparisons


def targets(port):
    with urllib.request.urlopen("http://127.0.0.1:%d/json/list" % port, timeout=5) as r:
        return json.load(r)


def connect(port, timeout, match):
    """DevTools session with the first page target that match(target) accepts."""
    deadline = time.time() + timeout
    last = "no answer"
    while time.time() < deadline:
        try:
            for t in targets(port):
                if t.get("type") == "page" and t.get("webSocketDebuggerUrl") and match(t):
                    ws = (t["webSocketDebuggerUrl"].replace("localhost", "127.0.0.1")
                          .replace("ws://127.0.0.1:9222", "ws://127.0.0.1:%d" % port))
                    return Page(ws, 30)
            last = "no matching page target yet"
        except Exception as e:  # browser not up yet, or the tunnel is coming up
            last = "%s: %s" % (type(e).__name__, e)
        time.sleep(2)
    raise TimeoutError("DevTools endpoint: %s" % last)


def cmd_cookies(port, timeout):
    deadline = time.time() + timeout
    results, last = None, "no answer"
    while time.time() < deadline:
        try:
            for t in targets(port):
                url = t.get("url", "")
                if "/done.html#" in url:
                    results = json.loads(urllib.parse.unquote(url.split("#", 1)[1]))
                    break
            if results is not None:
                break
            last = "no done.html tab yet (%d targets)" % len(targets(port))
        except Exception as e:
            last = "%s: %s" % (type(e).__name__, e)
        time.sleep(2)
    if results is None:
        print("FAIL  cookies: the extension reported nothing in %ds (%s)" % (timeout, last))
        return 1
    print("cookies results: %s" % json.dumps(results, ensure_ascii=False))
    fails = 0
    if "error" in results:
        print("FAIL  cookies: exception in the extension: %s" % results["error"])
        fails += 1
    for key, want in COOKIES_EXPECTED:
        got = results.get(key)
        if key == "getAll":
            ok = got is not None and want in got.split(",")
        else:
            ok = got == want
        if ok:
            print("PASS  cookies %s=%s" % (key, got))
        else:
            print("FAIL  cookies %s=%r, expected %r" % (key, got, want))
            fails += 1
    return 1 if fails else 0


def cmd_ime_page(port, timeout):
    res = {"ok": False, "error": None}
    try:
        page = connect(port, timeout, lambda t: "ime.html" in t.get("url", ""))
        page.call("Page.enable")
        deadline = time.time() + timeout
        while page.eval("document.readyState") != "complete":
            if time.time() > deadline:
                raise TimeoutError("ime.html did not finish loading")
            time.sleep(1)
        page.call("Page.bringToFront")
        res.update(page.eval("""(() => {
            const t = document.getElementById('t');
            t.focus();
            const r = t.getBoundingClientRect();
            return {left: r.left, top: r.top, right: r.right, bottom: r.bottom,
                    innerWidth: innerWidth, innerHeight: innerHeight,
                    outerWidth: outerWidth, outerHeight: outerHeight,
                    dpr: devicePixelRatio,
                    focused: document.activeElement === t};
        })()"""))
        res["ok"] = bool(res.get("focused"))
        if not res["ok"]:
            res["error"] = "the textarea did not take focus"
    except Exception as e:
        res["error"] = "%s: %s" % (type(e).__name__, e)
    print(json.dumps(res))
    return 0 if res["ok"] else 1


def parse_probe(text):
    num = r"(-?\d+)"
    frame = re.compile(r"window frame %s,%s - %s,%s" % (num, num, num, num))
    reply = re.compile(r"location_reply %s,%s height %s" % (num, num, num))
    p = {"frame": None, "moved": None, "replies": [], "moved_replies": []}
    after_move = False
    for line in text.splitlines():
        m = frame.search(line)
        if m:
            box = tuple(int(v) for v in m.groups())
            if line.startswith("moved"):
                p["moved"] = box
                after_move = True
            else:
                p["frame"] = box
            continue
        m = reply.search(line)
        if m:
            (p["moved_replies"] if after_move else p["replies"]).append(
                tuple(int(v) for v in m.groups()))
    return p


def cmd_ime_verdict(page_json, probe_txt, port=None):
    with open(page_json) as f:
        geo = json.load(f)
    with open(probe_txt, errors="replace") as f:
        probe = parse_probe(f.read())
    fails = 0

    def verdict(ok, text):
        nonlocal fails
        print(("PASS  " if ok else "FAIL  ") + text)
        if not ok:
            fails += 1

    if not geo.get("ok"):
        verdict(False, "ime: test page not ready: %s" % geo.get("error"))
        return 1
    if probe["frame"] is None:
        verdict(False, "ime: imeprobe found no R Chromium window")
        return 1
    l, t, r, b = probe["frame"]
    if not probe["replies"]:
        verdict(False, "ime: no location_reply to LOCATION_REQUEST (window frame %d,%d - %d,%d)"
                % (l, t, r, b))
        return 1
    x, y, h = probe["replies"][-1]
    # The page's viewport fills the bottom of the window; the textarea's top
    # on screen follows from the window frame and the CSS geometry.
    dpr = geo.get("dpr") or 1
    view_top = b + 1 - geo["innerHeight"] * dpr
    ta_left = l + geo["left"] * dpr
    ta_right = l + geo["right"] * dpr
    ta_top = view_top + geo["top"] * dpr
    ta_bottom = view_top + geo["bottom"] * dpr
    where = ("reply %d,%d height %d; window %d,%d - %d,%d; textarea on screen %.0f,%.0f - %.0f,%.0f"
             % (x, y, h, l, t, r, b, ta_left, ta_top, ta_right, ta_bottom))
    verdict(l <= x <= r and t <= y <= b, "ime: reply inside the window (%s)" % where)
    verdict(ta_top - SLACK <= y <= ta_bottom + SLACK,
            "ime: reply at the textarea's height, not above it (y %d, textarea %.0f..%.0f)"
            % (y, ta_top, ta_bottom))
    verdict(ta_left - SLACK <= x <= ta_right + SLACK,
            "ime: reply within the textarea's width (x %d, textarea %.0f..%.0f)"
            % (x, ta_left, ta_right))
    verdict(h > 0, "ime: height_reply %d" % h)
    if probe["moved"] is None:
        verdict(False, "ime: window could not be moved")
    elif not probe["moved_replies"]:
        verdict(False, "ime: no location_reply after moving the window")
    else:
        dx, dy = probe["moved"][0] - l, probe["moved"][1] - t
        mx, my, _ = probe["moved_replies"][-1]
        verdict(abs(mx - x - dx) <= SLACK and abs(my - y - dy) <= SLACK,
                "ime: reply follows the window (moved by %d,%d, reply %d,%d -> %d,%d)"
                % (dx, dy, x, y, mx, my))
    if port is not None:
        try:
            page = connect(port, 30, lambda t: "ime.html" in t.get("url", ""))
            value = page.eval("document.getElementById('t').value")
            verdict(value == IME_CONFIRMED,
                    "ime: confirmed text in the textarea (%r)" % value)
        except Exception as e:
            verdict(False, "ime: could not read the textarea: %s: %s" % (type(e).__name__, e))
    return 1 if fails else 0


def main():
    args = sys.argv[1:]
    timeout = 60.0
    if "--timeout" in args:
        i = args.index("--timeout")
        timeout = float(args[i + 1])
        del args[i:i + 2]
    if not args:
        print(__doc__, file=sys.stderr)
        return 2
    what = args[0]
    if what == "cookies" and len(args) == 2:
        return cmd_cookies(int(args[1]), timeout)
    if what == "ime-page" and len(args) == 2:
        return cmd_ime_page(int(args[1]), timeout)
    if what == "ime-verdict" and len(args) in (3, 4):
        return cmd_ime_verdict(args[1], args[2], int(args[3]) if len(args) == 4 else None)
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main())
