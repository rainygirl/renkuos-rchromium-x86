# R Chromium (x86)

**English** | [日本語](README.ja.md) | [Italiano](README.it.md) | [한국어](README.ko.md)

A Chromium-based web browser for 32-bit Haiku (i386), built on Haiku's own
window system with no Qt. It renders modern sites with JavaScript (google.com,
news.naver.com, news.google.co.kr), has a native toolbar with icon-only
Back / Forward / Reload buttons and an address field, keeps date-grouped,
searchable bookmarks, and installs on the Desktop with the blue Chromium icon.

This file is the end-user install guide.

![Korean Wikipedia rendered in R Chromium on the VAIO P](docs/screenshots/x86-wikipedia.png)

![The Bookmarks window, grouped by date](docs/screenshots/x86-bookmarks.png)

## Requirements

- Haiku on 32-bit x86 (tested on a Sony VAIO P: Intel Atom Z520, 2 GB RAM).
- The standard Haiku fonts (`NotoSans*` and `NotoSansCJKjp-VF.otf` under
  `/boot/system/data/fonts`). Hangul renders through the CJK face.
- A built R Chromium (the `content_shell` binary with `content_shell.pak`,
  `icudtl.dat` and `locales/` beside it). If you have this repository's build
  tree it is already there.

## Install with pkgman

The built browser is published in the `pkgman.rainygirl.com` package
repository, so nothing has to be built or checked out. On an `x86_gcc2`
hybrid (the usual 32-bit install, and what the VAIO P runs) the package is
`rchromium_x86`, built against the x86 secondary toolchain:

```sh
pkgman add-repo https://pkgman.rainygirl.com/x86_gcc2
pkgman install rchromium_x86
```

About 200 MB; keep that much free on `/boot`. It installs into
`/boot/system/apps/RChromium/` with the fontconfig file beside it, adds
**R Chromium** to **Deskbar -> Applications** and an `rchromium` command.
Remove it with `pkgman uninstall rchromium_x86`.

If `pkgman add-repo` fails with `Operation not supported`, pkgman's network
kit on that build cannot do TLS; use the HTTP address instead:

```sh
yes | pkgman add-repo http://pkgman.rainygirl.com/x86_gcc2
pkgman install rchromium_x86
```

## Install from a checkout

On the Haiku machine, from a checkout of this repository, run the one-shot
installer:

```sh
sh install.sh
```

That is all. It provisions the fontconfig file Haiku lacks, verifies the
browser binary (repairing it if this machine's linker damaged it), copies
R Chromium into `/boot/home/RChromium/`, and puts the **R Chromium** launcher
with the blue Chromium icon on your Desktop.

If your build is somewhere other than the default, pass its directory:

```sh
sh install.sh /path/to/dir/with/content_shell
```

(Producing that build from source is a separate, much longer job. The
installer installs an already-built binary.)

To build from source, see [BUILDING.md](BUILDING.md).

## Run

Double-click **R Chromium** on the Desktop. It opens Google; type an address
in the field at the top and press Enter -- a bare host like `news.naver.com`
becomes `https://news.naver.com/`.

From a shell:

```sh
"/boot/home/Desktop/R Chromium" https://news.naver.com/
```

## Using it

- **Back / Forward / Reload** are the three icon buttons on the left. The
  Reload button turns into Stop while a page is loading.
- **Bookmarks**: the star (★) bookmarks the current page; the list (≡) opens
  the Bookmarks window, grouped by date (Today, Yesterday, then dates) with a
  search field that filters by title and URL as you type. Double-click an
  entry to open it. On a bookmarked page the star stays pressed in (gold);
  pressing it again removes the bookmark. They are stored in the plain text file
  `~/config/settings/RChromium/bookmarks`, one `<unix seconds> <url> <title>`
  line per bookmark (tab-separated), so they survive reinstalls and can be
  edited or backed up by hand.
- **Downloads** are saved to `~/Downloads` (an existing name gets ` (1)`).
  A Downloads window shows each one's progress, speed and time left, with
  Cancel, Show in folder and Clear finished; when a download completes, the
  folder opens in Tracker.
- **Windows**: drag the resize corner and the page re-lays out to the new
  size. A link that opens a new window gets its own R Chromium window, offset
  from the current one. Closing a window closes that page; closing the last
  window quits R Chromium.

## Default browser

R Chromium never makes itself the default browser. To have links you open in
other applications (Mail, Terminal's `open https://...`, R oca, a link in a
document) and HTML files open in R Chromium, click the list button (≡), choose
**Default browser...** and **Make default**, or run
`rchromium --default-browser on`. Choose it again and **Stop using R
Chromium** (or run `rchromium --default-browser off`) to give them back: to
the application that had them before, or to WebPositive.
`rchromium --default-browser status` prints `on` or `off`.

It sets the preferred application of `application/x-vnd.Be.URL.http`,
`application/x-vnd.Be.URL.https` and `text/html` to R Chromium, the way
FileTypes would: links go to the launcher
(`application/x-vnd.rainygirl-RChromium`), HTML files to **Open in R
Chromium** next to it (`application/x-vnd.rainygirl-RChromium-open`), a small
application that takes the files Tracker and `open` send and hands them to
the launcher. It keeps
the ones it replaced in `~/config/settings/rchromium/default-browser`. When R
Chromium is already running, a link opens in a new window of it; otherwise
it starts with the link.

## Memory profiles

The launcher reads the RAM (`sysinfo -mem`) and picks a profile:

| profile | RAM | what the launcher turns on |
| --- | --- | --- |
| small | below 1536 MB (1 GB machines) | low-memory mode with one renderer process, low-end mode, memory saver |
| moderate | below 2560 MB (2 GB machines; the VAIO P shows 2037 MB) | low-memory mode with two renderer processes, memory saver |
| full | 2560 MB or more, or RAM unknown | nothing: Chromium's defaults |

The sections below say what each mode does. One renderer process saves the
memory of a second copy of V8 and Blink, but a page that crashes or hangs
then takes every other page with it. The JavaScript heap is not lowered
further with `--js-flags=--max-old-space-size`: low-end device mode already
sizes V8 for 512 MB of RAM (128 MB of old generation per renderer), and with
one renderer for every page a smaller heap would make large pages fail.

`memory_profile=small`, `moderate`, `full` or `auto` (the default) in
`~/config/settings/rchromium/launcher.conf`, or `RCH_MEMORY_PROFILE`, picks a
profile by hand. `low_memory`, `low_end` and `memory_saver` set to `on` or
`off` override what the profile would choose, and a switch given on the
command line overrides the launcher's: the launcher then leaves its own out
(and `--disable-low-end-device-mode` takes out `--enable-low-end-device-mode`,
which Chromium would otherwise let win). Every setting is listed, with
comments, in `launcher.conf.example` next to the launcher
(`/boot/system/apps/RChromium/launcher.conf.example`); copy it to
`launcher.conf` and remove the `#` of the lines you want.

To see what the launcher chooses and why, without starting the browser:

```
$ RCH_DRY_RUN=1 rchromium
# profile: moderate (RAM 2037 MB, below 2560 MB)
# low_memory: on (profile moderate)
# low_end: on (CPU: 2 Intel Atom™ Z520, revision 106c2 running at 1333MHz)
# memory_saver: on (profile moderate)
# memory_pressure: 30,20 (memory saver)
# discard_after_min: 2 (memory saver)
--enable-features=NetworkServiceInProcess2
...
```

`sh tests/launcher-test.sh` in this repository runs the launcher's choices
against a fake `sysinfo` (1 GB, 2 GB, 4 GB, unknown RAM; settings and
command-line overrides) on any machine with `bash`.

## Low-memory mode

In the small and moderate profiles (less than 2.5 GB of RAM; the VAIO P has
2 GB), the launcher adds these Chromium 114 switches:

| switch | what it saves |
| --- | --- |
| `--enable-low-end-device-mode` | Chromium's low-end device mode: smaller caches and tile memory, V8 optimised for size, a 139 MB JavaScript heap limit per renderer instead of 537 MB. Pages see `navigator.deviceMemory` as 0.5 |
| `--disable-site-isolation-trials` | cross-site frames (ads, embeds) stay in their page's renderer instead of getting a process each |
| `--renderer-process-limit=2` | at most two renderer processes (one in the small profile); more pages share them |
| `--enable-features=NetworkServiceInProcess2` | the network service runs in the browser process, not its own |
| `--disable-features=SpareRendererForSitePerProcess,BackForwardCache` | no spare renderer kept warm, no pages kept alive for Back |

Measured on the VAIO P with the same three pages open (Wikipedia, Hacker
News, BBC News), two runs each: the system's used memory grew by 433 and
471 MB without the mode, and by 371 and 327 MB with it, with 4 R Chromium
processes instead of 9 to 11.

The cost: without site isolation a compromised renderer can read the data
of cross-site frames on its page, and with two renderers a page that hangs
or crashes can take other pages with it. A very large web app may run out of
the smaller JavaScript heap.

To choose, put one line in `~/config/settings/rchromium/launcher.conf`:

```
low_memory=on      # always
low_memory=off     # never
low_memory=auto    # small and moderate profiles (the default)
```

or set `RCH_LOW_MEMORY=1` / `RCH_LOW_MEMORY=0` for one launch. Flags given on
the command line come after the launcher's and win. A `--disable-features` or
`--enable-features` of your own is merged with the launcher's lists (Chromium
itself would keep only the last one); a feature you name in either list is
taken out of the launcher's, so `--enable-features=BackForwardCache` turns the
back-forward cache back on.

## Low-end mode

In the small profile, on an Atom, or on a machine with at most two logical
CPUs below 2 GHz (the VAIO P: Atom Z520, 1.33 GHz, one core with
Hyper-Threading), the launcher also adds two switches that save CPU time:

| switch | what it saves |
| --- | --- |
| `--disable-smooth-scrolling` | a wheel step or Page Down jumps instead of animating a dozen frames |
| `--force-prefers-reduced-motion` | pages see `prefers-reduced-motion: reduce`; many sites then switch off CSS animations, carousels and parallax effects |

Measured on the VAIO P (R Chromium 114, two logical CPUs, the departures
screen saver running), on a test page with a canvas animation and 60
CSS-animated boxes that are switched off under `prefers-reduced-motion`:
without the mode 9.3 animation frames per second, a longest frame gap of
1.2 s and 179% CPU (of 200%); with it 29.3 frames per second (the 30 Hz frame
clock), 67 ms and 133%. A page that does not ask for reduced motion is not
changed: a timer page ran at 30 frames per second and 38-40% CPU either way.

The cost: animations that sites tie to reduced motion are gone, and scrolling
jumps. To choose, put `low_end=on`, `low_end=off` or `low_end=auto` (the
default) in `~/config/settings/rchromium/launcher.conf`, or set
`RCH_LOW_END=1` / `RCH_LOW_END=0` for one launch. `--enable-smooth-scrolling`
on the command line turns smooth scrolling back on alone.

`single_process=on` (or `RCH_SINGLE_PROCESS=1`) runs the browser and the
renderers in one process. On the same page without reduced motion that gave
11.1 frames per second instead of 9.1, but a page that crashes then takes
every window with it, so it is off by default.

## Update notice

When R Chromium starts, the launcher checks in the background, at most once a
day, whether the package repository has a newer `rchromium_x86`. If it does, a
notification says so; update in R AppMarket, or with
`pkgman update rchromium_x86`. Startup never waits for it: the check starts
30 seconds after launch, and it is silent when there is no network. It uses
`curl`, `wget` or `python3`, whichever is there. To switch it off, put
`update_check=off` in `~/config/settings/rchromium/launcher.conf`, or set
`RCH_UPDATE_CHECK=0`. The time of the last check is kept in
`~/config/settings/rchromium/last-update-check`.

The launcher is `packaging/rchromium.sh` in this repository (installed as
`/boot/system/apps/RChromium/rchromium.sh`), and the check is
`packaging/update-check.sh`.

## Low-memory warning

While R Chromium runs, the launcher checks the free memory every 20 seconds
(`sysinfo -mem`). When less than 256 MB is free, a notification says so, so
that you can close windows before the system runs out. It warns once, and
again only after free memory has come back above one and a half times the
limit. The watcher ends with the browser and takes under 1 MB.

```
memory_warning=off       # in ~/config/settings/rchromium/launcher.conf: no warning
memory_warning_mb=400    # warn below 400 MB instead of 256
```

`RCH_MEMORY_WARNING=0` and `RCH_MEMORY_WARNING_MB=<MB>` do the same for one
launch. The watcher is `packaging/memory-watch.sh`.

## Low memory

When free memory runs short, R Chromium frees memory by itself, as Chrome
does:

- Below 25 % of RAM free (about 510 MB of the VAIO P's 2 GB), the pages drop what
  they can rebuild: cached images and fonts, JavaScript garbage.
- Below 12 % free (about 245 MB on the VAIO P), it also unloads the window that
  has been in the background for the longest, if that has been at least
  5 minutes: the page is closed to free its memory, the window stays, its
  title says "(unloaded to free memory)", and a notification names the
  page. Switch to the window and the page loads again (form contents and the
  scroll position are lost, as in Chrome). It never unloads the window you
  are using, a page playing sound or one still loading, and it unloads at
  most one window every 30 seconds.

```
memory_pressure=30,15    # in launcher.conf: percent of RAM free (default 25,12)
memory_pressure=off      # no memory pressure handling at all
discard_after_min=10     # unload only windows unused for 10 minutes (default 5)
discard_after_min=off    # free caches, but never unload a window
```

`RCH_MEMORY_PRESSURE` and `RCH_DISCARD_AFTER_MIN` do the same for one launch.
Installed web apps use the defaults. These are the same settings as the 154
build for arm64 and x86_64.

**Memory saver** unloads idle windows sooner. It is on by itself in the
small and moderate profiles: caches are freed below 30 % of RAM free (about
610 MB on the VAIO P) and a window that has been in the background for
2 minutes may be unloaded below 20 % (about 405 MB), instead of 25 %, 12 %
and 5 minutes. `memory_pressure` and `discard_after_min`, when you set them,
win over it.

```
memory_saver=on          # in launcher.conf: also with 2.5 GB of RAM or more
memory_saver=off         # 25,12 and 5 minutes
memory_saver=auto        # on in the small and moderate profiles (the default)
```

`RCH_MEMORY_SAVER=1` / `0` does the same for one launch. Chrome's own memory
saver (`HighEfficiencyMode`, with its `performance_tuning.high_efficiency_mode`
settings in `Local State`) is a policy in Chrome's `chrome/` layer, which this
browser, built on `content_shell`, does not have: nothing here would read
those settings, so the launcher does not edit the profile.

## Disk use

The browser's caches are kept to a limit that suits the disk: 64 MB when the
volume holding the profile has less than 4 GB free, and 256 MB otherwise.
When the page, script and GPU caches together have grown past twice that,
the launcher empties them before the browser starts (Chromium 114 does not
take a cache size of its own, so this is how the limit is kept; the check
takes under a second on the VAIO P).

```
disk_cache_mb=128        # in launcher.conf: a fixed limit in MB
disk_cache_mb=auto       # 64 or 256 MB from the free space (the default)
disk_cache_mb=off        # no limit
```

`RCH_DISK_CACHE_MB=<MB>` does the same for one launch.

To free the space now, close every R Chromium window (and any installed web
app) and run

```sh
rchromium --clean-profile
```

It deletes the caches of the profile in `~/config/settings/RChromium` (or of
the directory given after it) -- the page, script and GPU caches, service
worker caches and leftover blob files -- and says how much space that freed:

```
Cleaned the caches in /boot/home/config/settings/RChromium:
  Cache: 7 MB
  Code Cache: 194 KB
  GPUCache: 562 KB
  DawnCache: 562 KB
  blob_storage: 12 KB
Freed 8 MB. Cookies, history, bookmarks, site data and settings are untouched.
```

Extensions are not touched either. While R Chromium is running it does
nothing and says so.

## Known limits

- **Web storage does not persist between launches.** Cookies, localStorage
  and site logins last for one session only. This is deliberate (the browser
  runs its storage in memory); bookmarks are unaffected.
- **Heavy pages are slow on the Atom.** news.naver.com loads in 1.5-2.5 s;
  news.google.co.kr takes 6-8 s because its JavaScript is CPU-bound on the
  1.33 GHz core. That is the hardware, not a bug.
- Pages are software-rendered (Haiku has no GL for Chromium to use), which is
  why the launcher passes `--disable-gpu`.
- **Video on the Sony VAIO P** is decoded in hardware: H.264 runs on the
  GMA500 chipset's video decoder, which lets YouTube play at 360p. The package
  pulls in `msvdx_firmware`, Intel's firmware for that decoder, redistributed
  unmodified under Intel's licence (its `COPYING` is in
  `/boot/system/documentation/packages/msvdx_firmware`). On other machines,
  and for VP9 or AV1, video is decoded in software. `RCH_MSVDX=0` turns the
  hardware path off.
- This is an unofficial port of Chromium 87. It does not receive upstream
  security updates on Chromium's schedule; do not use it for sensitive
  accounts.

## Troubleshooting

- **The installer says "embedded blob verification FAILED -- not installing".**
  The binary you pointed it at is a broken link output. GNU ld corrupts part
  of V8 on every link of this target, and the repair that follows is not
  enough on its own -- a repaired binary still crashed seven runs of ten on
  x.com. Link with lld instead (`pkgman install llvm19_x86_lld`, then
  `RCHROMIUM_LLD=1`; see `docs/history/2026-08-chromium87-setup-and-status.md`), or install from
  `/boot/home/content_shell.last-good`, which is always a verified build.
- **Text does not appear / the browser exits as soon as a page shows text.**
  `/boot/home/rchromium-fonts.conf` is missing or unreadable. Re-run the
  installer, or copy `assets/rchromium-fonts.conf` there by hand.
- **The page stays blank right after launch.** Make sure you started it via
  the Desktop launcher or with the launcher's flags; `--disable-gpu-compositing`
  in particular is required on this backend.
- **Confirm it is Qt-free:** `readelf -d /boot/home/RChromium/content_shell | grep NEEDED`
  lists `libbe.so` and friends and no `libQt5*`.

## Extensions

Chrome extensions (Manifest V3) load from the `Extensions` folder of the
profile, `~/config/settings/RChromium/Extensions`, one unpacked extension per
folder; `--load-extension=<dir>` loads one for a single run. Each one with an
action gets a toolbar button with its badge; a click opens its popup in a small
window. `tabs`, `action`, `webNavigation`, `declarativeNetRequest`, `storage`,
`scripting`, content scripts and `chrome.cookies` (from revision -26) work. Arabic and colour emoji fonts come with the package.

Pages render in their own processes, and those drop root before they touch web
content, so a compromised page cannot write your files; it is not a full
sandbox.

## Contributors

- [idumych](https://github.com/idumych) -- extensions, the renderer sandbox,
  multi-process, Arabic and colour emoji fonts (written for the arm64 and
  x86_64 ports, Chromium 154, and brought to this one)

## AI disclosure

This program was written with Claude.
