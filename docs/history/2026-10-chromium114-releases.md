# Chromium 114 package revisions -16 to -19

Moved verbatim from AGENTS.md on 2026-12-14. Release notes for rchromium_x86 114.0.5735.199-16 to -19 (2026-10-31 to 2026-11-08). The earlier 114 work is in chromium114_port/README.md.

## 2026-10-31: R Slack on 114 -- user agent, reCAPTCHA, a kernel double lock

rchromium_x86 114.0.5735.199-16 and -17, for R Slack on the VAIO P.

- `port-shell-ua-switch.py` (-16): content_shell honours `--user-agent`.
  Slack refuses Chrome < 138 ("Please update your browser", and "This
  browser is no longer supported" at ssb/signin); R Slack passes a Chrome/154
  user agent to its own windows only.
- `port-recaptcha-time.py` (-17): reCAPTCHA's worker needs about 20 s for its
  first answer on the Atom, while its frames give each other 10-15 s
  ("reCAPTCHA Timeout", the checkbox spins for ever). At document start the
  renderer wraps setTimeout so that timers of 10-15 s set by reCAPTCHA's own
  scripts run six times as long. Checked on the reCAPTCHA demo page: the
  image challenge appears. An extension would have been the place for it,
  but any content script crashes this build's renderer (SIGSEGV, even a
  one-line isolated-world script; an extension without content scripts
  loads fine). That crash is still open.
- With Slack loaded, the VAIO panicked in KDL: `_mutex_lock(): double lock`
  from `munmap()` on Chrome_IOThread. Kernel, not Chromium: see
  `haiku_kernel_patches/K0004-*.patch`. The VAIO runs a kernel with K0004
  (built natively in `~/dragtest/haiku`, repacked into the haiku package;
  the previous package is in `~/kpkg/backup`). It is *not* in
  `renkuos-fixes/`: that package is a different build from the VAIO's own,
  and K0004 only logs the leak, it does not fix it. Read the syslog for
  `asks again for mutex` to find the caller that leaks the cache lock.

## 2026-11-08: input method composition (-18)

rchromium_x86 114.0.5735.199-18. Korean input (renkuos-koreanime) and any
other RenkuOS input method compose inside pages.

- `InputMethodMinimal` had no composition at all. `haiku_input_method.*`
  (`InputMethodHaiku : InputMethodBase`) turns B_INPUT_METHOD_EVENT into a
  composition on the focused TextInputClient: SetCompositionText /
  InsertText / ClearCompositionText. Pages get compositionstart / update /
  end, and a keydown with key "Process" (keyCode 229, `isComposing`) per key
  the method consumed -- one per CHANGED marked `koreanime:key = true`, or
  per unconfirmed change from methods that do not mark them.
- The content view is B_INPUT_METHOD_AWARE; `HaikuContentView` forwards the
  events to the UI thread (`haiku_ime_event.h`, `SetImeSink`). A click or a
  focus change ends the composition and sends B_INPUT_METHOD_STOPPED to the
  method's `be:reply_to`.
- Events marked `koreanime:direct` are skipped: they carry key presses for
  views that are not input method aware (see renkuos-koreanime AGENTS.md).

## 2026-11-08: downloads, and a star that shows the page is bookmarked

content_shell cancelled every download: `ChooseDownloadPath()` opens a save
dialog only on Windows and passes an empty path everywhere else.
`chromium114_port/port/port-shell-downloads.py` saves to `~/Downloads`
(through `.crdownload`, `name (1).ext` when taken) and gives the delegate a
`HaikuDownloadUI` (`files/content/shell/browser/haiku_download_ui.*`) that
pushes progress to a native Downloads window in `haiku_beapi_views.cc`
(`HaikuDownloadsUpdate`/`HaikuDownloadsSetCancelCallback` in
`haiku_browser_chrome.h`). On completion the file gets `update_mime_info()`
and its folder opens in Tracker. Same design as the arm64 port's, whose
AGENTS.md has the detail; only the 114 `DownloadTargetCallback` (eight
positional arguments instead of a `DownloadTargetInfo`) differs.

The star is drawn pressed in, gold, while the current URL is bookmarked, and
pressing it then removes the bookmark (`BookmarkStore::Contains/Remove`,
`ChromeButton::SetLatched`).

Built in the M4 `rch114` container (`out/haiku-x86`, 15 edges, links); not
yet run on the VAIO P. The arm64 build of the same design was verified on a
VM.
