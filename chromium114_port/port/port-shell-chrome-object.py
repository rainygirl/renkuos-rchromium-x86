#!/usr/bin/env python3
"""chrome.loadTimes(), chrome.csi() and chrome.app, as Chrome has them.

Google's sign-in refused R Chromium with "Couldn't sign you in -- This
browser or app may not be secure" right after the e-mail address, whatever
the user agent said (Chromium 154 on Haiku, Chrome on Windows, even Firefox).
What it keys on is the `chrome` object: in Chrome every page has
chrome.loadTimes() and chrome.csi() (chrome/renderer/loadtimes_bindings.cc)
and chrome.app (the extension system's app bindings), and content_shell has
none of them. Measured 2026-12-25 on arm64, driving the identifier page over
DevTools with an address that does not exist: with all three added at the
start of each document Google answers "Couldn't find this account", the
answer a supported browser gets (every run); without them, or with any one
or two of the three, "Couldn't sign you in" (every run). A stock Chromium
driven the same way from the same network is accepted, so DevTools itself
is not what Google objects to.

This adds them in the page's own script world each time a document gets
its window object, before any of the page's scripts run (where DevTools'
Page.addScriptToEvaluateOnNewDocument runs its scripts, and where the
measurement above added them), from the numbers the Navigation Timing and
Paint Timing APIs give, in the shape Chrome returns. A page that already has
one of them (an extension, a later Chromium) keeps its own. Nothing else is
changed: the user agent and the client hints are left as they are.

It goes in ShellRenderFrameObserver::DidClearWindowObject(), which every
frame's observer has and no other port script touches.
DidCreateDocumentElement() would be too early: scripts cannot run there yet,
and ExecuteJavaScript() does nothing (tried). RunScriptsAtDocumentStart()
works, but port-shell-extensions.py writes it and recognises its own block by
its exact text, so an edit there would make a second run add it again. The same
script is in renkuos-rchromium-arm64 for Chromium 154 (the files are alike).
On 114 the user agent stays as it is (port-shell-ua-switch.py says why);
Google accepts it, Chrome/114 included, once these three are there.

Usage: port-shell-chrome-object.py <chromium src>. Idempotent.
"""
import sys

src = sys.argv[1]
base = "%s/content/shell/renderer/shell_render_frame_observer" % src

JS = r'''(() => {
  let chrome = window.chrome;
  if (typeof chrome !== 'object' || chrome === null) {
    chrome = {};
    Object.defineProperty(window, 'chrome', {
      value: chrome, writable: true, enumerable: true, configurable: true});
  }
  const perf = window.performance;
  const origin = perf.timeOrigin;
  const nav = () => (perf.getEntriesByType('navigation') || [])[0] || null;
  const at = (t) => (t > 0 ? origin + t : 0);
  const paint = () => {
    const p = perf.getEntriesByName('first-paint')[0];
    return p ? at(p.startTime) : 0;
  };
  const proto = () => { const n = nav(); return (n && n.nextHopProtocol) || ''; };
  const type = () => { const n = nav(); return n ? n.type : 'navigate'; };
  const define = (name, value) => {
    if (!(name in chrome)) {
      Object.defineProperty(chrome, name, {
        value: value, writable: true, enumerable: true, configurable: true});
    }
  };
  define('loadTimes', function loadTimes() {
    const n = nav();
    const p = proto();
    const spdy = /^(h2|h3|spdy|quic)/.test(p);
    return {
      requestTime: origin / 1000,
      startLoadTime: origin / 1000,
      commitLoadTime: at(n ? n.responseStart : 0) / 1000,
      finishDocumentLoadTime: at(n ? n.domContentLoadedEventEnd : 0) / 1000,
      finishLoadTime: at(n ? n.loadEventEnd : 0) / 1000,
      firstPaintTime: paint() / 1000,
      firstPaintAfterLoadTime: 0,
      navigationType: {reload: 'Reload', back_forward: 'BackForward'}[type()] || 'Other',
      wasFetchedViaSpdy: spdy,
      wasNpnNegotiated: spdy,
      npnNegotiatedProtocol: spdy ? p : 'unknown',
      wasAlternateProtocolAvailable: false,
      connectionInfo: p || 'http/1.1',
    };
  });
  define('csi', function csi() {
    const n = nav();
    return {
      startE: Math.round(origin),
      onloadT: Math.round(at(n ? n.domContentLoadedEventEnd : 0)),
      pageT: perf.now(),
      tran: {reload: 16, back_forward: 6}[type()] || 15,
    };
  });
  const InstallState = {DISABLED: 'disabled', INSTALLED: 'installed',
                        NOT_INSTALLED: 'not_installed'};
  const RunningState = {CANNOT_RUN: 'cannot_run', READY_TO_RUN: 'ready_to_run',
                        RUNNING: 'running'};
  define('app', {
    isInstalled: false,
    InstallState: InstallState,
    RunningState: RunningState,
    getDetails: function getDetails() { return null; },
    getIsInstalled: function getIsInstalled() { return false; },
    installState: function installState(callback) {
      if (typeof callback === 'function') {
        setTimeout(() => callback(InstallState.NOT_INSTALLED), 0);
      }
    },
    runningState: function runningState() { return RunningState.CANNOT_RUN; },
  });
})();'''

cc = open(base + ".cc").read()
if "kChromeObject" in cc:
    print("  shell_render_frame_observer.cc: already applied")
    raise SystemExit

old = '#include "base/command_line.h"\n'
assert cc.count(old) == 1, cc.count(old)
cc = cc.replace(old, old + '#include "build/build_config.h"\n', 1)

old = ("void ShellRenderFrameObserver::DidClearWindowObject() {\n"
       "  auto& cmd = *base::CommandLine::ForCurrentProcess();\n")
assert cc.count(old) == 1, cc.count(old)
cc = cc.replace(old, (
    "#if BUILDFLAG(IS_HAIKU)\n"
    "namespace {\n"
    "// R Chromium: Chrome's chrome.loadTimes(), chrome.csi() and chrome.app,\n"
    "// which Google's sign-in requires. See port-shell-chrome-object.py.\n"
    "const char16_t kChromeObject[] = uR\"JS(" + JS + ")JS\";\n"
    "}  // namespace\n"
    "#endif\n"
    "\n"
    "void ShellRenderFrameObserver::DidClearWindowObject() {\n"
    "#if BUILDFLAG(IS_HAIKU)\n"
    "  render_frame()->ExecuteJavaScript(kChromeObject);\n"
    "#endif\n"
    "  auto& cmd = *base::CommandLine::ForCurrentProcess();\n"), 1)

open(base + ".cc", "w").write(cc)
print("  shell_render_frame_observer.cc: chrome.loadTimes, chrome.csi, chrome.app")
