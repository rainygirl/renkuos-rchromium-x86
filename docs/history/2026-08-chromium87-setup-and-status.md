# Chromium 87 on the VAIO P: provenance, status, machine setup and build recipe

Moved verbatim from AGENTS.md on 2026-12-14. These sections describe the Chromium 87 build that was produced on the VAIO P itself (August-September 2026). The shipping build is now Chromium 114, cross-compiled in a container; see AGENTS.md for the current state.

## Source provenance and Qt boundary

The current bootstrap source is the Chromium 87 snapshot distributed by the
QtWebEngine project because the existing HaikuPorts Chromium OS patchset is
based on that exact snapshot. This is source provenance only: R Chromium is
built directly as Chromium `content_shell` with `use_qt=false`, a custom
`OzonePlatformHaiku`, and no Qt headers or libraries.

Pinned inputs:

- qtwebengine-chromium base commit:
  `4d8433e345aa23bfb55be66f0aa13656ee92fa38`
- HaikuPorts commit:
  `3fb92032fd276268f38665ddfff1eddc670419fa`
- HaikuPorts patch SHA-256:
  `8ddfb1575779a8cd3162eb5a571764d414a01b1a042ae16f4d96e8a6177803bb`
- transferred patched source archive SHA-256:
  `605551dde5cc3eb96c5a18c6ee3fc0a8fe23eac9a409332900b38f0d5160315f`
- exact Chromium engine revision: `38a74c624ca48a6acb2a6f427998be599b504eed`
  (`87.0.4280.144`)
- official Content Shell supplement archive SHA-256:
  `cc10261322147315393991af1940e93af4a01999b0f8687772c3e9c0bc52e710`

Run `make -C /boot/home/rchromium-native verify-no-qt` on Haiku after every
overlay update. At final handoff, also inspect the executable with Haiku's
runtime dependency tool and reject any Qt dependency.

## Status (2026-09-14)

The x86 port is a working browser: Chromium 87 `content_shell` on a native
Haiku Ozone backend (no Qt) with a BeAPI toolbar. Verified on the VAIO P
(Atom Z520, 2 GB): google.com, news.naver.com and news.google.co.kr render
with JavaScript, including via address-bar re-navigation; icon-only
Back/Forward/Reload; address field (bare hosts default to https://);
date-grouped, searchable bookmarks; Desktop launcher with the blue Chromium
icon; `readelf -d` lists libbe and friends, no libQt5*. 2026-09-15: window
resize relayouts the page, links that open a new window get their own BWindow
(one WindowTreeHost per Shell; viz gets the real widget via patch 0089), and
closing a window closes its Shell. Details, root causes
and every fix are in `docs/browser-ui-plan.md`. Known limits: web storage is
session-only (off-the-record, by design -- see the docs), and Google News
takes 6-8 s on the Atom (renderer CPU-bound; naver loads in 1.5-2.5 s).

2026-09-20: `https://x.com/i/flow/login` renders too -- the X logo, the
phone/Google/Apple buttons and the email field, from the binary installed by
`install.sh` (`docs/screenshots/x86-x-com-login.png`). Getting there took a
thread-stack fix (patch 0090), a relink through
`scripts/linkretry-verified.sh`, and restoring
`/boot/home/rchromium-fonts.conf`; the section below has the whole story.
2026-09-22: **text form controls work.** `https://x.com/i/flow/login` renders
the whole login card and takes typed text into "Email or username", caret,
floating label and all. What had looked like a keyboard bug was one line in
patch 0079: the mojo font service was left unbound on Haiku, so every font
family lookup in the renderer was a call into nothing, every line box was
zero-height, and an `<input>` was padding and border around nothing. See
"Every font family lookup fails" below for the whole chain and for how the
probe that settled it did so by printing nothing at all.

## Physical Haiku machine

- SSH: `user@haiku`. **Never issue `shutdown` or `reboot` from an attached SSH
  session** — it panics the machine in sshd teardown instead of stopping
  cleanly, which endangers the build output. See the 2026-08-18 checkpoint.
- System observed: Haiku R1 beta6, `BePC x86`, `x86_gcc2` hybrid
- CPU observed: one Intel Atom Z520 core at 1.33 GHz. `sysinfo -cpu` reported a
  single CPU until 2026-08-18 and now reports two, with `HTT` in the feature
  list: this is still one physical core, exposed as two logical CPUs. Chromium
  Ninja runs at `-j2` since that change; the earlier blanket `-j1` rule and its
  SSH-unresponsiveness rationale were measured again and reversed, see the
  2026-08-18 checkpoint.
- Chromium source: `/boot/home/rchromium-chromium87-fast`
- Chromium root: `/boot/home/rchromium-chromium87-fast/chromium`
- Overlay: `/boot/home/rchromium-native`
- Generated output: `chromium/out/rchromium_native`
- Native GN bootstrap: `/boot/home/rchromium-gn-build/gn/out/gn`
- Copied GN used by Chromium: `/boot/home/rchromium-chromium87-fast/gn/out/gn`

Do not use an output directory containing the word `haiku`; Chromium 87 has a
source-assignment assertion that rejects platform names in output paths.

Installed build prerequisites added during bring-up:

- `nss_x86_devel-3.126-1`
- `nspr_x86_devel-4.39-1`
- `/boot/home/config/non-packaged/bin/python` symlink to
  `/boot/system/bin/python3`

For x86 pkg-config discovery export:

```sh
PKG_CONFIG_PATH=/boot/system/develop/lib/x86/pkgconfig
export PKG_CONFIG_PATH
```

## Where the build stands

`content_shell` for Haiku x86_gcc2, `use_qt=false`, building on the VAIO P
itself. Ask the machine rather than this file -- anything written here about
progress is stale by the time it is read:

```sh
ssh user@haiku 'sh /boot/home/rchromium-native/memcheck.sh'
```

That prints liveness, supervision and pressure in that order. The only authority
on progress is `.ninja_log` in the output directory: its **line count** (edges
ever recorded, monotonic) and its **mtime**. The `[n/m]` counter in the text log
restarts from 1 on every invocation and the text log is truncated on every
watchdog restart, so neither is comparable across runs.

The build is supervised by `scripts/watchdog_native_content_shell87.sh`, which
restarts the pipeline on its own. Read `watchdog.state` and `watchdog.log`
before touching anything; if the watchdog is alive, let it do the restarting.

## Build configuration

- Output directory `out/rchromium_native`; the pinned Chromium 87 tree lives in
  `/boot/home/rchromium-chromium87-fast/chromium`.
- Key GN arguments: `use_qt = false`, `use_jumbo_build = true`,
  `toolkit_views = false`, `use_kerberos = false`,
  `rchromium_target = "//content/shell:content_shell"`.
- The Haiku x86 toolchain must be the **secondary** ABI -- `gcc-x86`, `g++-x86`,
  `ar-x86`, `nm-x86`, `readelf-x86`. Plain `gcc` is the GCC2 primary ABI and
  fails with "cannot specify -o with -c or -S and multiple compilations".
- `scripts/lowmem-toolchain/{gcc,g++}-x86` wrap those with GCC garbage-collector
  parameters; without them `-j2` cannot be sustained.
- Patches live in `chromium87_overlay/patches/` -- 67 of them, plus 8 in
  `chromium87_overlay/patches-upstream/` against the vendored Content Shell
  sources, applied by
  `scripts/attach_chromium87_overlay.sh`. The directory is the inventory; do not
  duplicate the list here.
- `gperf` is a build prerequisite and is not installed by default.
- `enable_plugins = false` and `enable_pdf = false` (added 2026-08-30, together
  -- setting the first alone fails `gn gen` with `//chrome/common/BUILD.gn:22:
  assert(enable_plugins, "PDF support requires plugins be enabled.")`, because
  `gn gen` evaluates the whole `//` graph regardless of which target ninja is
  later asked to build, and `chrome/` is part of that graph here). PPAPI's font
  matcher pulls in `//third_party/fontconfig`, which is not installed and
  irrelevant to rendering a page -- PPAPI is the Pepper plugin API (Flash-era),
  not needed here, and neither is PDF viewing. `args.gn` itself is not tracked
  in this repo; it lives only at `out/rchromium_native/args.gn` on the machine,
  so this line is the record of it. Appending to `args.gn` after it already
  exists changes ninja's build graph the same way any GN arg change does --
  `gn gen` reruns and every target gated on the new value's default is added or
  dropped -- but it does not touch compiler command strings for targets
  unaffected by the flags, so the objects already built for those stay valid.
- `content_shell_version = "87.0.4280.144"` and
  `content_shell_major_version = "87"` (added 2026-09-24). content_shell
  declares these as GN args and defaults them to **999.77.34.5**, so that web
  test expectations do not move when Chromium's version does. The user agent
  is built from them, so an untouched build tells every site it is Chrome 999
  while the engine is 87 -- a version that does not exist, paired with the
  capabilities of one five years older. That is what an automated or spoofed
  client looks like, and sites that fingerprint the browser can act on it:
  x.com's integrity script probes for `crypto.randomUUID` (Chrome 92) and
  `navigator.userAgentData` (Chrome 90), neither of which this engine has.
  No source patch is needed, only the two args.

  **This did not fix the bug it was chased for.** x.com's login was failing
  with "Something went wrong" and the mismatch looked like a good explanation;
  it was not. The real answer was on the page the whole time, under the
  heading: "We've temporarily limited your login. Please try again later."
  The account had been rate-limited -- in part by this project's own automated
  login attempts with a deliberately wrong password, which is not a thing to
  do to a real account. The argument for honest version numbers stands on its
  own; it just was not the cause.

## Building and linking on the VAIO

The end-user README only installs a finished build. Producing that build on
the machine itself:

### One-time machine setup

```sh
# helper scripts the link pipeline and the installer call by absolute path
cp scripts/verify_embedded_blob.py scripts/repair_embedded_blob.py \
   scripts/linkretry-verified.sh scripts/install_to_desktop.sh /boot/home/
# fontconfig has no /etc/fonts on Haiku; Blink needs this or it aborts on the
# first text it lays out (font_cache.cc). The installer also copies it if absent.
cp assets/rchromium-fonts.conf /boot/home/rchromium-fonts.conf
# the low-memory g++ wrapper the link goes through (see the file's comments)
mkdir -p /boot/home/config/non-packaged/bin-lowmem
cp scripts/lowmem-toolchain/g++-x86 /boot/home/config/non-packaged/bin-lowmem/
```

Fonts: the system `NotoSans*` and `NotoSansCJKjp-VF.otf` under
`/boot/system/data/fonts/{ttfonts,otfonts}` are what `rchromium-fonts.conf`
lists; Hangul renders through the CJK face.

### Link (with lld)

```sh
pkgman install llvm19_x86_lld              # once; lands at /boot/system/bin/ld.lld
cd /boot/home/rchromium-chromium87-fast/chromium/out/rchromium_native
PKG_CONFIG_PATH=/boot/system/develop/lib/x86/pkgconfig \
PATH=/boot/home/config/non-packaged/bin-lowmem:$PATH \
RCHROMIUM_LINK_LOWMEM=1 RCHROMIUM_LLD=1 RCHROMIUM_LINK_NICE=10 \
    nice -n 10 ninja -C . -j1 content_shell
```

Use lld. It links on the first attempt where BFD ld was killed eight times
running on 2026-09-22, it peaks at 1.05 GB against BFD's 1.9 GB, and it does
not need `--no-keep-memory`, `--reduce-memory-overheads` or the embedded-blob
repair -- the blob comes out byte-correct.

That last part is not a convenience. Every BFD link of this target corrupts
V8's 1 MB embedded-builtins blob -- 804,412 bytes wrong on one measured that
afternoon -- and `repair_embedded_blob.py` patches it back from `embedded.o`.
That repair was believed sufficient because the two gates pass afterwards. It
is not: ten runs of x.com per binary, same page, same day, came out

	BFD, blob repaired, 188 MB   ..X...XXXX   7 of 10 crashed
	lld + --icf=all, 219 MB      ..........   0 of 10

So a BFD-linked binary is wrong in ways the blob comparison and the zero-page
scan do not look for, and the crash it produces looks like a bug in whatever
code happens to run -- in this case a null dereference inside ICU's case
mapper, which cost an afternoon of walking Unicode looking for a bad
character. There was no bad character.

`scripts/linkretry-verified.sh` and its ladder stay for a machine without the
package. Both gates stay on principle. The wrapper takes `RCHROMIUM_LLD=1`.


Then install with `install_to_desktop.sh` as described in `README.md`. The
overlay attach / Chromium 87 bootstrap / bring-up order that produce the
objects the link consumes are the sections below.

## Attaching to a synced Chromium checkout

```sh
./scripts/attach_overlay.sh /absolute/path/to/chromium/src
gn gen out/haiku --args='use_ozone=true ozone_platform="haiku" ozone_auto_platforms=false ozone_extra_path="//haiku_port/ozone_extra.gni"'
```

The attachment is an untracked symbolic link. Updating Chromium remains a
normal `gclient sync`; no change is made to Haiku itself and no upstream push
is performed.

## Chromium 87 bootstrap

The first engine bring-up uses the Chromium 87 source already ported by
HaikuPorts. Both inputs are pinned and checksum-verified; this avoids silently
following a moving patch URL:

- qtwebengine-chromium commit `4d8433e345aa23bfb55be66f0aa13656ee92fa38`
- HaikuPorts commit `3fb92032fd276268f38665ddfff1eddc670419fa`

QtWebEngine's archive omits the Content Shell implementation directories even
though its `BUILD.gn` still references them. The overlay therefore vendors the
82 unmodified files from Chromium `87.0.4280.144` revision
`38a74c624ca48a6acb2a6f427998be599b504eed` under
`chromium87_overlay/upstream/content_shell`. The original archive checksum and
URL are recorded in `chromium87_overlay/upstream/README.md`; the attach script
links the missing directories into the checkout without copying them into the
upstream source tree.

`scripts/prepare_chromium87.sh` applies the existing OS, process, threading,
V8, networking and toolchain work. `scripts/build_content_shell87.sh` first
builds a Qt-free, headless `content_shell`. That target isolates engine/build
failures from the new native window backend. It is an intermediate diagnostic
binary, not the final browser.

After the headless engine succeeds, `scripts/attach_chromium87_overlay.sh`
attaches the native backend and `scripts/build_native_content_shell87.sh`
builds it. The initial native compositor is intentionally software-only and
must be launched with `--single-process --disable-gpu --in-process-gpu
--disable-gpu-compositing` (the run script and the Desktop launcher carry
them); Skia raster pixels are copied directly into a Haiku `BBitmap` and
presented by `BView`.

After the binary exists, launch the first Google render with:

```sh
./scripts/run_native_content_shell87.sh \
  /boot/home/rchromium-chromium87-fast https://www.google.com/
```

## Bring-up order

1. Port Chromium `base` process, thread, file, time and message-pump primitives
   to `OS_HAIKU` for both Haiku ABIs.
2. Implement `PlatformWindow` with `BWindow`, translating mouse, keyboard,
   focus, move and resize events.
3. Implement `SurfaceOzoneCanvas` with a software `BBitmap` swap path.
4. Add screen, clipboard, cursor and IME implementations.
5. Start `content_shell`, then enable the minimal R Chromium browser UI.
6. Add Mesa/EGL acceleration only after the software path is stable.

The overlay intentionally does not pretend to be complete: Chromium `main`
does not currently recognize Haiku as a target OS, so Ozone alone cannot be
linked until the `base` and build-config port in step 1 exists.

## Relationship to the arm64 port

This is the x86 (Chromium 87) port. There is a sibling arm64 (Chromium 154)
port at `../rchromium-native-arm64/`. Each platform carries its **own** native
BeAPI toolbar implementation -- they cannot share source verbatim because
content_shell's Shell/aura APIs differ between 87 and 154. What they share is
the design: a widget-keyed bridge so content_shell never names a BeAPI type
(all BeAPI-derived classes live in an RTTI-compiled `beapi_views` target),
an explicit `platform_->aura->ShowWindow()` from the shell delegate, and the
same delegate-hook mapping (address bar, load state, title, bookmarks).

Both toolbars deliver the same feature set: icon-only Back/Forward/Reload, an
address field, date-grouped searchable bookmarks, and a Desktop launcher with
the blue Chromium icon. If you are about to add a toolbar here, it already
exists (`chromium87_overlay/ozone/haiku_beapi_views.cc`,
`haiku_browser_chrome.h`) -- do not duplicate it.

The x86-specific rendering-reliability work (fixes and diagnosis) is in
`docs/browser-ui-plan.md`.

The shipping x86 build is now Chromium 114 (`chromium114_port/`), and the
64-bit siblings are both built from rainygirl/renkuos-rchromium-arm64
(arm64 and x86_64, Chromium 154). Patches still cannot be shared between 114
and 154, so features are kept in step by hand: its `docs/PARITY.md` lists
each user-visible feature and fix with its status in both trees. When one
lands here, add it there with the 154 status (or why 154 does not need it).
