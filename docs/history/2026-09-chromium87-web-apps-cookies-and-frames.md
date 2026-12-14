# Chromium 87: web apps, injected keystrokes, cookies, frame presentation, and x.com

Moved verbatim from AGENTS.md on 2026-12-14. Work on the 87 build, 2026-09-20 to 2026-09-24.

## Installing a web app as a Haiku application (2026-09-23)

The toolbar grows an install button on a page that carries a usable web app
manifest, and pressing it writes a Haiku application.

Chrome's version of this lives in `chrome/browser/web_applications`, which
content_shell does not have. It did not need it: the content layer already
exposes everything the answer requires.

	content/public/browser/web_contents.h:979  GetManifest(GetManifestCallback)
	content/public/browser/web_contents.h:941  DownloadImage(...)

So the whole feature is about 250 lines in
`shell_platform_delegate_aura.cc` plus a button in `haiku_beapi_views.cc`.

**What an install produces.**

	~/config/non-packaged/apps/<Name>/<Name>          the launcher, +x
	~/config/settings/deskbar/menu/Applications/<Name>  a symlink to it

The launcher is a shell script that runs *this* content_shell at the
manifest's `start_url` with `RCH_NO_TOOLBAR=1`, `RCH_APP_NAME=<Name>` and its
own `--user-data-dir`. A script and not a copied binary: content_shell is
219 MB and an installed app is not a second browser, it is the same browser
pointed at one URL. Tracker runs an executable script on double-click and
Deskbar lists it, so a script is a first-class application here. Deleting the
directory and the link uninstalls it.

**Deskbar does not scan `~/config/non-packaged/apps`.** It lists the symlinks
in `~/config/settings/deskbar/menu/Applications`, which is how every
non-packaged app on this machine is registered. The first version of this
code assumed otherwise and produced apps that existed and could not be found.

**The installability test** is Chrome's minus the service worker: a manifest,
a valid `start_url`, a `name` or `short_name`, a `display` of
standalone/fullscreen/minimal-ui, and at least one icon with purpose `any` or
`maskable`. Chrome also requires a fetch handler, because an installed app
there is expected to work offline; here it is a Deskbar entry that opens a
URL, which is useful either way, and requiring one would rule out most of
what anyone would want to install on this machine. Measured:

	x.com             installable=1  name="X"        standalone  4 icons
	squoosh.app       installable=1  name="Squoosh"  standalone  2 icons
	news.naver.com    installable=0  no manifest
	www.google.com    installable=0  no manifest
	ko.wikipedia.org  installable=0  no manifest

**The icon** is the largest square one the manifest declares (a vector beats
any raster), fetched with `DownloadImage()` and written into the launcher's
Haiku icon attributes at 32x32 and 16x16. Squoosh's is 512x512; the downscale
is a box filter, because at that ratio a nearest neighbour keeps one pixel in
a thousand and looks like noise, and alpha weights the average so a
transparent edge does not drag the colour toward what sits behind it. It is
fetched *after* the launcher is written, so a failed download leaves a working
app rather than no app.

**The window title.** `ShellPlatformDelegate::SetTitle()` only ever told the
toolbar, so with the toolbar off nothing set the BWindow's title and every
installed app was called "R Chromium". `SetNativeWindowTitle()` does it now. A
browser window follows the page; an installed app keeps `RCH_APP_NAME`,
because it is one application and a window that renames itself as the user
moves around inside it does not look like one.

**Testing it without a person at the machine.** `RCH_INSTALL_AFTER=<seconds>`
presses the button on a timer, the same way `RCH_NAV_AFTER` drives the address
bar. This machine is a laptop reached over ssh with no way to click anything,
and a feature that can only be tested by someone standing at it will not be
tested.

The content/BeAPI boundary holds: icon pixels cross it as plain `uint32`
`0xAARRGGBB`, which is `SkColor`'s layout, so content/shell never names a
BeAPI type and the ozone side never names a Skia one.

## Injecting keystrokes for a real test (2026-09-20)

Verifying "can you type into the page" needs the keys to travel the road a
real keyboard's do: input_server -> app_server -> the focused BWindow -> its
focus view. Posting a BMessage straight at the window skips most of that and
never reaches the page, which is why an earlier attempt proved nothing.

An input_server *device* add-on enqueues events at the top of that road, so
the browser cannot tell them from typing. Build it against
`<add-ons/input_server/InputServerDevice.h>`, install into
`~/config/non-packaged/add-ons/input_server/devices/`, restart input_server,
and have a watcher thread read a file and `EnqueueMessage()` a `B_KEY_DOWN`
and `B_KEY_UP` per character. The message needs `when`, `key` (the raw US
keymap code), `modifiers`, `raw_char`, `byte`, `bytes` and `states`.
Confirmed by typing `abc.x_9@y` into StyledEdit -- dots, underscores and `@`
included.

Killing input_server to reload the add-on also takes Deskbar and Tracker's
window decorations with it; a reboot restores them.

**Correction (2026-09-23): a posted BMessage does reach the page -- if it is
posted to the view.** The claim above is half right. `BWindow::DispatchMessage`
only turns a `B_KEY_DOWN` into `BView::KeyDown` when the message is dispatched
*to a view*; sent to the window's own handler it falls through to
`MessageReceived` and the page never sees it, which is what the earlier
attempt measured. Ask the window for its view first and the keys arrive:

    BMessenger app(NULL, team);
    BMessage get(B_GET_PROPERTY), reply;
    get.AddSpecifier("Messenger");
    get.AddSpecifier("Window", 0);
    app.SendMessage(&get, &reply);          // -> the window
    // then the same again on that messenger with AddSpecifier("View", 0)

`scripts/sendkeys.cpp` does this. Confirmed by typing into a page whose
keydown listener logged `key="a" code=KeyA`, and the input's value became
`"abc"`. It needs no add-on, no input_server restart, and cannot take the
keyboard away from whoever is using the machine -- which makes it the right
tool for driving a login flow unattended. Haiku's `ps` prints the team id four
columns from the end, not second: the command column is padded and contains
spaces, so `$2` is part of the command.

## content_shell keeps no cookies, so a login cannot survive (fixed 2026-09-23)

`ShellContentBrowserClient::ConfigureNetworkContextParamsForShell` sets
neither `http_cache_path` nor `cookie_path`. For a test binary that is right.
For a browser somebody uses it means:

  - **A login cannot survive a restart.** Session cookies are all there are.
    So "log in to x.com" was not achievable at all before this, however well
    the login page itself worked.
  - **Every launch is a cold one.** Running x.com twice in a row left the
    profile directory at 16 kB both times and the second launch was no faster.
    The 1.3 MB `main.js` is fetched and compiled from scratch each time, which
    on a 1.33 GHz Atom is most of the two minutes before the page appears.

The profile did exist -- `/boot/home/config/settings/content_shell`, 60 kB,
holding `DevToolsActivePort` and `databases-off-the-record` and nothing else.
That emptiness is the symptom to look for.

**Only the cookies were moved to disk, and the HTTP cache deliberately was
not.** `InitializeBrowserContexts()` makes this port's context off-the-record
on purpose, and its comment names `disk_cache` as one of the subsystems whose
on-disk form corrupts the renderer's V8 heap in `--single-process`. Cookies do
not go through `disk_cache`; they are sqlite on the network service's own
sequence. So the fix sets `cookie_path` from `context->GetPath()` plus
`restore_old_session_cookies` and `persist_session_cookies` -- without those
two the file exists but a session cookie, which is what a login is until it is
renewed, is still dropped on exit. Measured after: a 20 kB `Cookies` file that
survives exit, no crash, page renders as before. The cold-start cost stays.

**The first version of this patch did nothing at all**, because it was guarded
on `!context->IsOffTheRecord()` -- which on this port is always false. The
symptom was that no `Cookies` file appeared. Check for the file, not for the
code being present.

Note also that `--user-data-dir` is Chrome's switch and content_shell does not
read it. content_shell's is `--data-path` (`shell_browser_context.cc:125`).
R Twitter had been passing the former, so it silently shared R Chromium's
profile.

## Presenting a frame threw the damage rect away (fixed 2026-09-24)

`HaikuCanvas::PresentCanvas(const gfx::Rect& damage)` had the region viz
repainted and ignored it. Every frame was a full-window `memcpy` into the
BBitmap plus a bare `Invalidate()`, so app_server then drew the whole bitmap
again -- twice the window in memory traffic per frame, for a blinking text
caret as readily as for a page load. There is no GPU here, so that is all CPU.

Fixed by passing `damage` through to `HaikuContentView::Present` and copying
and invalidating only that rectangle. An empty rect, a resize and a first
paint still mean "all of it".

Measured on x.com/home at 1000x700, the same harness alternating between the
old package binary and the new one, four runs each:

	before  50, 51, 46, 50 s   (mean 49)
	after   45, 39, 45, 39 s   (mean 42)

Consistent but smaller than predicted. The prediction of ~20 s came from
400x300 loading in 27 s against 1000x700's 43 s, read as a cost proportional
to pixels; the screenshots say otherwise -- 64450 b against 98962 b, so x.com
renders a **different, lighter layout** in a narrow window and most of that
gap was never ours to win.

Removed with it: the per-frame `fprintf`s in `Present`, `Draw` and
`GetCanvas`. Those ran unconditionally, not behind any logging flag, so a
Deskbar launch paid for the formatting and an unbuffered `write` several times
per frame. They also made the load *measurably* slower when stderr pointed at
a file on the VAIO's disk, which is how several timings in this file came to
be overstated -- see the `--log-net-log` warning below.

### Capping the frame rate does nothing (measured 2026-09-24)

`HaikuCanvas::CreateVSyncProvider()` returns nullptr, which leaves viz on its
default 60 Hz timer, and compositing plus raster is about 40% of the CPU of a
load -- all software, there being no GPU. The obvious inference is that the
machine is being asked for frames it cannot deliver, so returning a
`gfx::FixedVSyncProvider` with a longer interval should cut that work
proportionally. `SoftwareOutputSurface::SwapBuffers` does read it and feed the
display scheduler, so the mechanism is real.

It makes no difference. x.com/home at 1000x700, three runs of each, alternated:

	default (60 Hz)   44, 39, 40 s
	33 ms   (30 Hz)   39, 41, 39 s
	50 ms   (20 Hz)   39, 39, 39 s

All inside the measurement's own granularity (each `top -d -n 1` sample takes
five seconds). The reason is that 60 Hz is the rate at which frames are
*offered*: the compositor already draws only when there is damage and already
skips what it cannot keep up with, so lowering the ceiling changes nothing
about how many frames are actually produced. The change was reverted; only
this note is kept.

### Where the time actually goes

Per-thread CPU, sampled through a load:

	Chrome_InProcRen (JS, style, layout)   ~33%
	ThreadPoolForeground (raster, decode)  ~10-20% across several
	VizCompositorThread (software compose) ~7-10%
	NetworkService                         2-9%
	Compositor                             2-6%

Half of it is x.com's JavaScript on the renderer's main thread, on a 1.33 GHz
in-order Atom. That half is not ours to fix. Caching does not touch it either:
with an on-disk profile the HTTP cache reached 12 MB and the V8 code cache
3.2 MB, and four consecutive launches still took the same time, because the
cost is execution rather than fetching or compiling.

## x.com serves two web apps, and only the older one runs here (2026-09-23)

`https://x.com/` and `https://x.com/home` are different applications.

  - `/` (logged out) is a Vite/rolldown build under
    `abs.twimg.com/x-web/x-web/`. Its entry module uses **top-level await**,
    which ES modules got in Chrome 89. On 87 V8 stops at `SyntaxError:
    Unexpected reserved word`, the app never starts, and the browser shows
    x.com's no-JavaScript fallback -- a plain page whose login form leads
    nowhere. Deterministic, and the user agent makes no difference: spoofing
    Chrome 87 gets the same bundle as the Chrome 999 this port claims.
  - `/home` is the older `abs.twimg.com/responsive-web/client-web/` React app.
    It parses and runs, logged out as well as in, and its login flow works end
    to end -- driven with `scripts/sendkeys.cpp`, a wrong password came back
    "The password you entered is incorrect" from the server.

So R Twitter opens `/home`. This is also the reason the browser's own
address-bar start page should avoid bare `x.com`.

A warning about diagnosing this one: `--log-net-log` is not free here. With it
on, x.com stayed on its splash screen for seventeen minutes; with it off the
same build reached the login form in two. The instrument changed the symptom.
