# Chromium 114 port (x86, Qt-free)

A continuation of `chromium108_port/`, not a restart. The scripts and the
Haiku source files carry over; what does not carry over is where every patch
anchors, because 114 moved the code around.

## Why 114 and not 110

108 runs on this machine -- it builds, it links, Haiku's loader accepts it, a
window opens, text renders, TLS works, and **top-level await runs**, which is
what the whole port was for. What it does not do is render x.com, and the
reason is that x.com now asks for JavaScript newer than 108:

	TypeError: n.filter(...).map(...).toSorted is not a function
	  at abs.twimg.com/x-web/x-web/assets/locale-SttZuWL1.js

`Array.prototype.toSorted` is ES2023 and shipped in Chrome 110. V8 10.8
already has it, behind `--harmony-change-array-by-copy`, and turning that on
made `[].toSorted` appear -- and the page still did not mount, so there is
more behind it.

110 would buy exactly that one feature. The cost of moving is the same
whatever the target, because the work is re-anchoring ~242 patches, so the
target should be the highest version the constraints allow:

| constraint | where it bites |
| --- | --- |
| Atom Z520 is 32-bit only | not a problem: V8 keeps its ia32 backend |
| built with gcc, not clang | gets worse with every milestone |
| no Rust toolchain for Haiku x86 | `enable_rust = false` is the default **through 114**; from 119 skia's `bridge_rust_side` makes Rust impossible to switch off |

So 114 is the last milestone where Rust is off by default, and that is the
line this port stops at while it is still a gcc build.

## What carries over

| | |
| --- | --- |
| `port/port-target-guards.py` | 66 gn edits |
| `port/port-haiku-platform.py` | 163 source edits |
| `port/port-compile-fixes.py` | 8 edits |
| `port/port-os-detection.py` | 6 edits |
| `port/port-fd0-workaround.py` | the close(0) workaround, written after 114 |
| `port/port-datapipe-size.py` | 2 MB data pipes are too big for a 32-bit process |
| `port/port-hid-haiku.py` | a HidService, because there being none is fatal |
| `port/port-shell-chrome.py` | the native toolbar's caller, and the install button |
| `port/port-video.py` | no AV1, VP9 opt-in, nearest-neighbour video frames |
| `port/port-msvdx.py` | hardware H.264 on the GMA500 (with `files/media/gpu/haiku/`) |
| `port/port-shell-external-protocol.py` | slack:, mailto: and other schemes go to Haiku's handler through /bin/open |
| `port/port-shell-load-first.py` | `--rch-load-first=<https URL>`: load a page out of sight before the window opens (R Slack's sign-in) |
| `port/port-shell-ua-switch.py` | `--user-agent=<string>` is honoured, as in Chrome (R Slack says a newer Chrome than 114) |
| `port/port-recaptcha-time.py` | reCAPTCHA's own 10-15 s timers run six times as long, so it starts on a slow CPU (the VAIO P's Atom) |
| `port/port-shell-chrome-object.py` | `chrome.loadTimes()`, `chrome.csi()` and `chrome.app` on every page, as in Chrome; without them Google's sign-in says "This browser or app may not be secure" |
| `port/port-shell-downloads.py` | downloads save to `~/Downloads` (content_shell cancels them off Windows) and feed the native Downloads window in `haiku_beapi_views.cc` (with `files/content/shell/browser/haiku_download_ui.*`) |
| `port/port-shell-passkeys.py` | passkeys: a platform authenticator in the browser process, keys in Haiku's KeyStore under an R Chromium PIN (with `files/content/shell/browser/haiku_passkeys.*` and `files/haiku_port/ozone/haiku_passkeys_*`) |
| `files/` | 39 whole files this port adds |

`port-fd0-workaround.py` is new and is not a carry-over: the block it installs
was applied by hand during the fd-0 hunt on 108 and never written down, so a
fresh tree did not get it. Run it after `port-haiku-platform.py`; it replaces
its own block rather than editing around one, so it is safe on a tree that
already has a hand-applied version.

Every edit carries its own "already applied" test and prints
`PATTERN NOT FOUND` when its anchor is gone, so the first run against 114 is
itself the worklist.

## What is already known to need looking at

- the gn args: some were renamed or removed between 108 and 114
- `v8_snapshot_toolchain` still needs a 32-bit mksnapshot; the i686 Linux
  cross toolchain and qemu arrangement should carry over unchanged
- the Ozone/BeAPI backend, which moved once already from 87 to 108
- `K0002` (Haiku's libnetwork closing fd 0) is a system bug, not a Chromium
  one, and applies here too

## It builds, it links, it runs (2026-09-27)

	content_shell   275 MB, ELF32 i386
	ninja exit=0, failed edges 0

And on renku, first try:

	[RCH] OzonePlatformHaiku::InitializeUI
	[RCH] CreatePlatformWindow called
	[RCH] HaikuWindow ctor bounds=800x600
	[RCH] HaikuWindow::Show inactive=0
	DevTools listening on ws://127.0.0.1:47956/...

	title    = top-level await works
	body     = top-level await works | toSorted: 1,2,3
	UA       = Mozilla/5.0 (Haiku; Haiku BePC) ... Chrome/114.0.5735.199
	toSorted = present

## It runs x.com, and R Twitter runs on it (2026-09-28)

Three changes turned the 114 build from an engine that renders x.com into one
an installed web app can be built on.

**The window's name.** Stock content_shell with `toolkit_views = false` has no
browser chrome and never pushes a page title down to the platform window, so
the name a `BWindow` is born with is the name it keeps -- "R Chromium", for
every app. `haiku_beapi_views.cc` now reads `RCH_APP_NAME` in the constructor,
and `HaikuWindow::SetTitle()` honours it as well for whatever path might call
it later. `RCH_NO_TOOLBAR` needs nothing: `AttachBrowserChrome()` is compiled
but nothing calls it, because its caller lived in the 87 overlay's
`shell_platform_delegate_aura.cc`.

**A profile on disk.** content_shell leaves the network context entirely in
memory -- no `file_paths`, no `http_cache_directory` -- so a sign-in lasts
exactly as long as the window and every launch refetches the bundle. The port
now fills both from `--data-path`, the way the 87 port filled 87's flatter
`cookie_path` and `http_cache_path`. In 114 the file names moved into a
`NetworkContextFilePaths` struct, which has to be created before it can be
filled, and `restore_old_session_cookies`/`persist_session_cookies` are still
required or the file exists and session cookies are still dropped on exit.

Verified on renku: set a cookie, wait for the store's ~30 s commit timer, kill
the browser, start it again -- the cookie is back. (The first attempt killed
it after 5 s and came back negative, which was the timer, not the store.)
114 does not force the off-the-record context 87 needs, so `Local Storage`,
`Session Storage` and `Code Cache` land on disk too, and an 11.9 MB `Cache`
directory did not crash anything.

**The fd-0 workaround, quietly.** Haiku's `res_ndestroy()` closing fd 0 (see
`haiku_kernel_patches/K0002`) reaches 114 as it reached 108. It no longer
breaks a page load: `scoped_file.cc` stops a close of fd 0, 1 or 2 being
fatal, and with the *stock* system libnetwork 24 of 25 x.com loads finished
inside 90 s. The one that did not showed zero fd-0 events and no crash, so it
was not that bug. The probe that found the bug now needs `RCH_FD0_PROBE=1`;
it used to print several ERROR lines per page load.

The four things that each took days on 108 -- the loader refusing the
image over DF_STATIC_TLS, the renderer dying on a snapshot built by a
64-bit mksnapshot, the window never being shown, and Haiku's libnetwork
closing standard input -- all passed on the first run here, because
their answers came along in the port scripts. That is what the 108 work
bought.

`Array.prototype.toSorted` is present without a flag, which is what 110
shipped and what 108 could not do.

## x.com gets further and still does not render

![x.com stopped at the loading spinner](x-com-loading.png)

	ready     = complete
	URL       = https://x.com/i/jf/onboarding/web?...&mode=login
	title     = X - The Everything App / X
	nodes     = 74
	exceptions = 0
	resources = 250, none with a 4xx or 5xx

250 resources arrive -- entry-client, rolldown-runtime, i18n,
sentry-filter, authorize, react -- and nothing throws. The body is

	SCRIPT[0]  DIV[0, sr-only]  DIV[4 children]

and that last div is `id="loading-x-anim-0"`, the X logo spinner. So the
app boots, renders its loading state, and stops there. 108 never got
past the server-sent shell; this is further in and a different failure.

The window stays white, so the spinner in the DOM is not reaching the
screen either. Whether the app is waiting on something or the compositor
is not presenting is the next thing to find out, and those are different
problems.

## Three walls on the way to x.com (2026-09-28)

None of them was in this port's own code. All three were Chromium doing
the right thing everywhere except here, because Haiku was missing from a
list or getting a default that does not fit.

### 424 requests against a limit of 256

x.com's app fetches a module per route -- 424 of them at once. 247 came
back `net::ERR_INSUFFICIENT_RESOURCES` and the app sat on its loading
spinner waiting for code that was never going to arrive. No exception,
no failed HTTP status: silence.

Haiku starts a team with `RLIMIT_NOFILE` at 256 and allows 8192. Every
socket is a descriptor. Chromium already raises this, in
`BrowserMainLoop::PostCreateThreads`, and the comment above the call
could have been written for this machine -- "the default limit on Apple
is low (256), so bump it up". The call sits inside
`#if IS_APPLE || IS_LINUX || IS_CHROMEOS || IS_ANDROID`.

### A null video capture factory

With the modules arriving, the app ran its fingerprinting script and
asked `navigator.mediaDevices.enumerateDevices()` what cameras exist.
`CreatePlatformSpecificVideoCaptureDeviceFactory()` ends in

	#else
	  NOTIMPLEMENTED();
	  return nullptr;

and `VideoCaptureSystemImpl::GetDeviceInfosAsync()` calls through it
without checking. iOS answers the same question with the fake factory,
which reports no devices; "no camera" is true here anyway. Haiku has a
media_kit with video input, so this is a stub with a real answer behind
it, not a permanent one.

### A stack that was never big enough

Then the renderer died in `Builtins_IncHandler`, which looks like a V8
bug and is not one. From the crash report:

	pthread_19057_stack   0x70401000..0x70446000   276 KB
	faulting esp          0x70405040               16 KB above the bottom

Haiku gives a pthread 256 KB. V8 assumes about 984 KB and lets
JavaScript recurse until it reaches that. x.com's code is deep enough to
find the difference. `GetDefaultThreadStackSize()` in this port returned
0 -- "whatever pthreads gives you" -- under a comment claiming Haiku
grows it to 16 MB on demand. That is true of the main thread's stack and
not of a pthread's. It returns 4 MB now.

![x.com renders its login modal](x-com-modal.png)

DOM nodes went 74 -> 290, the crash is gone, and the window shows the
rounded white card and the spinner instead of nothing.

## x.com renders (2026-09-28)

![x.com's sign-in screen on Haiku](x-com-login.png)

The X mark, "See what's happening", the phone, Google and Apple buttons,
the email field with its focus ring, Continue, and the terms links. The
whole sign-in screen.

The spinner was not a fourth wall. DOM nodes went 290 -> 461 while I was
looking at it, 168 of them inside the dialog, and IndexedDB opened when
asked. Nothing was stuck: a 1.33 GHz Atom was working through x.com's
JavaScript, and it needed a few more minutes than I had given it. Worth
recording, because three real walls in a row makes the fourth pause look
like another one.

This is what the port was for. The app that Chromium 87 answers with

	SyntaxError: Unexpected reserved word

runs on Haiku x86.

## Four days' worth of walls in one afternoon (2026-09-28)

R Twitter on the 114 build failed four different ways on the same page. They
looked alike from the outside -- a white window, or a window that vanished --
and none of them was the same bug.

**The white window: 2 MB data pipes.** `network::URLLoader` creates one mojo
data pipe per response, sized by
`GetDataPipeDefaultAllocationSize(kLargerSizeIfPossible)`, which is 2 MB on
any machine reporting more than 512 MB of RAM. A data pipe is a shared memory
region: a descriptor pair and a Haiku area in a 32-bit address space that
already holds a 275 MB binary. x.com's Vite build fetches on the order of a
hundred ES modules at once, so the burst asks for 200 MB, and on a 2 GB machine
the allocations start failing. `CreateDataPipe()` failing is reported as
`ERR_INSUFFICIENT_RESOURCES` and nothing else -- the request had already
succeeded, so a net log has no failed request in it, and upstream logs nothing
at the failure. Haiku joins ChromeOS on the 512 KB default, and the failure now
says so in the log.

**The machine going down: a kernel bug the smaller pipes found.** See
`haiku_kernel_patches/K0003`. An ordinary `mmap()` panicked the kernel through
an unsigned underflow in `VMUserAddressSpace::_InsertAreaSlot()`. Worth saying
plainly: the 512 KB change is what exposed it. At 2 MB the allocation failed
earlier and more cleanly; at 512 KB more mappings succeed, the address space
fragments, and the reserved-area fallback that holds the bug gets reached.

**`udp_socket_posix.cc` FATAL: a stale library, not a bug.** K0002's fd-0
problem was fixed in Haiku on 2026-09-03 -- and the test machine's
`lib/x86/libnetwork.so` was built on 2026-08-15. The primary-architecture
`lib/libnetwork.so` had the fix; only the secondary did not, and the secondary
is the one a gcc13 Chromium loads. Rebuilding `haiku_x86` was the whole fix.
**K0002's patch is obsolete**: upstream put `kq`/`resfd` and the closes that
use them inside `#ifndef __HAIKU__`, so the members no longer exist to
initialise.

**The crash on sign-in: no HidService.** `HidService::Create()` returns
nullptr on a platform it does not know, and `HidManagerImpl`'s constructor
follows a `DCHECK` -- compiled out of a release build -- with
`AddObserver()` on that null pointer. x.com asks for the HID device list
because a passkey is a HID device. The fault address moved between runs
(0x30, then 0x2208000), which is what an offset into a null `this` looks
like. Fuchsia answers this with a stub that finds nothing; so does Haiku now.

The trace came from Haiku's own `debug_server`, not from Chromium: there is no
`backtrace()` here, so Chromium's handler prints `[end of stack trace]` and
nothing else. `--disable-in-process-stack-traces` hands the signal to
`debug_server`, which with `default_action report` writes a full report to the
Desktop.

With all four fixed, entering a handle and pressing Continue reaches the
password or passkey step, and the machine stays up.

## The toolbar, and installing a web app (2026-09-28)

Everything the native toolbar is made of was already here --
`haiku_port/ozone/haiku_beapi_views.cc` has back, forward, reload, the address
field, bookmarks, the install button and the icon scaling that gives an
installed app the site's own icon. Nothing called any of it. The caller lived
in the 87 overlay's `shell_platform_delegate_aura.cc`, and this port started
from the stock one, so 114 came up as a window with no chrome at all.

`files/content/shell/browser/shell_platform_delegate_aura.cc` is that caller,
ported. What changed between 87 and 114:

| 87 | 114 |
| --- | --- |
| `WebContents::GetManifest()` | gone; `ManifestManagerHost::GetOrCreateForPage()` |
| `blink::Manifest` | `blink::mojom::Manifest`, with `blink::IsEmptyManifest()` |
| `manifest.icons[i]` is a struct | still a struct -- typemapped, so `.src` and not `->src` |
| `base::ThreadTaskRunnerHandle::Get()` | `base::SingleThreadTaskRunner::GetCurrentDefault()` |
| `base::TimeDelta::FromSeconds(n)` | `base::Seconds(n)` |
| delegate made the `display::Screen` | `ShellPlatformDataAura` makes it, through `ScopedScreenOzone` |
| `RenderViewReady()` | `MainFrameCreated()` |

The Screen is the one that cost a run: 87's `ShellPlatformDataAura` did not
make one and the delegate had to, 114's does, and constructing a second bare
`ScreenOzone` -- which never gets its `Initialize()` called -- SEGVs at 0x0
before the first window appears.

`ManifestManagerHost` is a layer violation and a deliberate one.
`content/shell/DEPS` allows `+content/public` only, because the shell is meant
to be the canonical embedder. 87 did not need the exception; the API it used
was public and was removed. The port adds `+content/browser/manifest` with
that reason written next to it.

Measured on renku, x.com:

    [RCH] AttachBrowserChrome widget=1 inset=30
    [RCH] manifest page=https://x.com/ url=https://x.com/manifest.json
          installable=1 name="X" display=3 icons=4
    [RCH] installed "X" -> /boot/home/config/non-packaged/apps/X/X (deskbar: listed)
    [RCH] icon 512x512 -> /boot/home/config/non-packaged/apps/X/X: set

`RCH_INSTALL_AFTER=<seconds>` presses the button on a timer, which is how that
was tested: the machine is a laptop reached over ssh and a feature that can
only be tested by a person standing at it will not be tested.

## YouTube decodes nothing, because it is offered AV1 (2026-09-30)

On the installed package, `https://www.youtube.com/watch?v=aqz-KE-bpKQ`
sits on its poster and play button. Sampled on the VAIO through DevTools:

	t= 60 s   av01.0.04M.08 (397)   frames 0   state 3 (buffering)
	t= 90 s   av01.0.00M.08 (395)   frames 0   state 3
	t=150 s   av01.0.00M.08 (394)   frames 0   state 3

No media error is logged -- the player simply never gets a frame. The site
picks the best codec the browser claims, and 114 claims AV1. The same video
page with a local H.264 file plays: 5 of 2446 frames dropped at 980x540,
with VizCompositorThread at 46% of the core doing the bilinear upscale.

`port/port-video.py` stops advertising AV1 and makes VP9 opt-in
(`RCH_VP9=1`), so sites send H.264. Built on the Mac mini (`b114`, three
edges), packaged as `rchromium_x86-114.0.5735.199-3` with `package create -0`
and installed with `pkgman install`. The same video on the installed package:

	t= 60 s   avc1.4d4015 426x240   44 s played    525 / 1235 dropped
	t= 90 s   avc1.4d400c 256x144   70 s played    859 / 2089 dropped
	t=120 s   stalled buffering at 72 s

It plays, from the first minute, at about 60% of frames; before, nothing.
A Haiku kernel build (`jam -q kernel_x86`) was taking a quarter of the core
throughout, and the DevTools polling that took the numbers another quarter,
so this is a floor rather than a figure. The stall at 72 s is not explained.

Nearest-neighbour scaling of video frames was tried as well and dropped. On
Chromium 87 it had taken drops from a third of all frames to none; on 114 a
320x176 video at 980x540 dropped 28 of 2296 frames nearest against 29 of
2484 bilinear, VizCompositorThread 43.6% against 45.1%. Whatever 114's
compositor spends its time on, it is not the resample.

What the VAIO P's GMA500 driver cannot do, so nobody goes looking again: its
3D engine (PowerVR SGX535) has no public documentation and so no GL; its 2D
blit hooks are never called because app_server composes into a main-memory
back buffer; its sprite plane is RGB-only and 1:1. Nothing there decodes,
converts or scales a video frame. The details are in the VAIO P patch set's
own notes, under "GMA500".

The chip does have a hardware video decoder, which that list leaves out, so
it was looked into as well (2026-09-30). It cannot be used here either:

- **What it is.** An Imagination VXD370 ("MSVDX"). The SCH US15W datasheet
  (319537, section 9.2, table 22) lists H.264 up to High L4.1, MPEG-2,
  MPEG-4 SP/ASP, VC-1 and WMV9. No VP8, VP9 or AV1. Decode only.
- **No documentation.** The datasheet describes the pipeline and documents
  PCI config registers only -- no MMIO registers, no command format, no
  firmware interface. Nothing public from Imagination.
- **Closed firmware.** It runs microcode, `msvdx_fw.bin` (15,564 bytes),
  shipped in Ubuntu's `psb-firmware` package. That package's
  `debian/copyright` says only "INTEL CONFIDENTIAL, All rights reserved", and
  this section first read that as no right to redistribute. Its `COPYING` is
  the actual licence, and it is a grant: the unmodified binary may be
  redistributed with the notice and licence, used only with the Intel
  hardware it is for, and not reverse engineered. (Corrected 2026-10-01; the
  firmware now ships in the `msvdx_firmware` package.)
- **No open userspace for this chip.** Intel's psb kernel driver
  (`psb_msvdx.c`, MIT-style header) loads the firmware and submits command
  buffers, but the layer that turns a bitstream into those commands was a
  closed `psb_drv_video.so` ("INTEL CONFIDENTIAL", no reverse engineering).
  The later open `intel/psb_video` covers Moorestown, Medfield and
  Merrifield; Poulsbo's device ID 0x8108 does not appear in it. Mainline
  Linux dropped the decoder entirely: "no support for the parts without open
  source userspace (video accelerators, 3D)" (lwn.net/Articles/429205).
- **Little left to win.** Its output is NV12 and no display plane takes YUV,
  so colour conversion and scaling stay on the CPU, plus a Chromium
  `media::VideoDecoder` for it. On Windows with Intel's own DXVA driver, a
  VAIO P still spent 40-50% of the core on playback.

(Superseded the same day -- see "Hardware H.264 on the GMA500, in the browser" below: an MIT-licensed command encoder was found, and the firmware licence turned out to allow shipping it too.)

So the CPU decodes. That path is already as fast as it goes: this build's
ffmpeg has its x86 assembly in (`HAVE_X86ASM 1`, SSSE3, 297 objects in
`ffmpeg_nasm`), and the lever that mattered was the codec, above.

Two measurement notes. While video plays the single core is saturated and
sshd resets new connections, so sample on the machine and write to a file;
a page can put its numbers in `document.title` for `hey ... get Title of
Window 0` to read. And the Tailscale path to the VAIO is often relay-only
and times out where the LAN address answers.

## Hardware H.264 on the GMA500, in the browser (2026-09-30)

The section above concluded the GMA500's decoder could not be used. That was
wrong about what is possible and right only about what had been tried: the
decoder block (an Imagination VXD370, "MSVDX") is powered and answers, Intel's
firmware runs on it, and the command format it wants is in the first commit
of psb_video's Android history -- the 2010 Moorestown code Wind River
published under the MIT licence. `gma500-driver/tools/msvdx` has the
userland driver and the evidence: every picture of Baseline CAVLC, Main
CABAC and 848x480 Main CABAC test streams decodes bit-exact with ffmpeg, the
480p one at 2.4 ms a frame.

`files/media/gpu/haiku/` puts it under Chromium's own `H264Decoder` (parsing
and DPB) as an accelerator, and `port/port-msvdx.py` wires it into the
renderer. Packaged as `rchromium_x86-114.0.5735.199-4`. On the VAIO, same
video as above:

	before (software, -3)   240p then 144p, 60-70% of frames dropped,
	                        stalled buffering at 72 s
	after  (MSVDX, -4)      YouTube climbs from 144p to 360p by itself;
	                        12 of 1879 frames dropped over the 360p stretch,
	                        no stall, no crash; surfaces reallocated on the
	                        resolution change (23 at 144p, 15 at 360p)

A local 320x176 H.264 page shows the decoder engaged
(`[RCH] msvdx: hardware H.264 decoding 320x176`), the two ffmpeg decode
threads gone, and VizCompositorThread still the largest cost at 40-48% --
at 360p and above the compositor, not the decoder, is now the limit.

What it needs and does:

- Intel's `msvdx_fw.bin`, from the `msvdx_firmware` package
  (`/boot/system/data/firmware/`), which `rchromium_x86` requires since -8.
  A copy in `~/config/non-packaged/data/firmware/` or `RCH_MSVDX_FIRMWARE`
  takes precedence. It is not in this repository. Without it the creator
  returns nothing and FFmpeg decodes, as before.
- `/dev/misc/poke`, for the registers and physical addresses.
- One video at a time; a second one falls back to FFmpeg.
- `RCH_MSVDX=0` turns it off.
- H.264 only (the chip has no VP9/AV1), progressive only, one slice group.
- Output is copied into an I420 VideoFrame; the software compositor does the
  colour conversion and scaling, as it did for FFmpeg's frames.

The decoder types it reports is `kUnknown`; nothing in 114 needed a
dedicated value.


### Three things that made it fail after the first hour (2026-09-30)

- **No contiguous memory left.** Every decoder buffer was a `B_CONTIGUOUS`
  area. Fifty-one minutes after boot, with 1.5 GB nominally free (almost all
  of it file cache), the largest contiguous run `create_area()` would give
  was 512 kB; RENDEC alone wants 2 MB and a 720p surface 1.4 MB. So the
  hardware path quietly stopped engaging once the machine had been up a
  while. The decoder only ever sees memory through its own MMU, so
  `msvdx_alloc()` now takes an ordinary `B_FULL_LOCK` area and maps it page
  by page. The page directory and page tables are single pages and stay
  contiguous.
- **A fork panicked the kernel.** `fork()` copies every area that is not
  `B_SHARED_AREA` copy-on-write, which write-protects the parent's pages.
  For the register mapping that is fatal: the next register write faults
  on a present, read-only device page and the kernel asserts in KDL,
  `ASSERT FAILED X86VMTranslationMapPAE.cpp:423 (*entry & present) == 0`.
  libVLC forks for every HTTP stream (posix_spawn of the libproxy helper),
  so R Television took the VAIO down twice on its first HLS channel. It was
  first blamed on unmapping and remapping the registers; mapping them once
  per team did not help, and the second panic had the same trace. Userland
  cannot set `B_SHARED_AREA`, but `vm_clone_area()` sets it on the source
  and keeps it, so `share_area()` clones each area once and deletes the
  clone. Verified by opening the decoder, forking, and writing registers.
  This browser is single-process and never forked, which is why it never
  hit it.
- **Two applications could program the block at once.** Opening resets it,
  so a second user would wipe the first one's decode mid-frame. A named
  port, `msvdx owner`, is now the lock; the kernel deletes it with its team.

## NetworkService spun on dead descriptors, again (2026-09-30)

The 87 port's patch 0091 never came across. On 114, with YouTube's home page
idle, NetworkService took 48% of the VAIO, 95% of it in the kernel: strace
showed thousands of `poll()` calls a second, each returning immediately with
thirteen descriptors `POLLNVAL`. `port/port-libevent.py` now carries the same
fix -- drop poll slots nothing watches, and deliver POLLNVAL to a slot's
owner like POLLHUP. Measured on YouTube, warm cache:

	                         NetworkService   home page items   watch page title
	before (-5)              35-48 %          58-63 s           ~125 s
	after  (-6)              ~5 %             47 s              ~90 s

What is left is YouTube's JavaScript on the renderer's main thread, one
logical CPU at 35-45% of the machine for the whole load. The V8 code cache
is on disk (16 MB) and in use, so this is execution, not compilation.

## Skia drew one pixel at a time, because GCC built it (2026-10-01)

On YouTube's ABC News Australia live stream the GMA500 decoded fine and
playback still stuttered: 30% of frames dropped, and YouTube stepped down to
144p. Haiku's `profile` put a third of VizCompositorThread in libroot's
`fminf` and `fmaxf`.

`SkRasterPipeline_opts.h` opens with

	#if !defined(__clang__)
	    #define JUMPER_IS_SCALAR

so under GCC every pipeline stage handles one pixel per call, `min`/`max` are
calls into libm rather than `minps`/`maxps`, and the 8-bit "lowp" pipeline,
which is what most blits use, is not compiled at all. The SIMD code needs
clang: `ext_vector_type`, and scalar-to-vector conversions GCC vectors do not
allow (277 errors when it was tried with `vector_size`).

So `SkOpts.cpp` alone is compiled by clang. `port/setup-wrappers.sh` makes
`g++-x86` a script that sends `-o obj/skia/skia_core_and_effects/SkOpts.o` to
`port/clang-x86` (Debian's clang 14, `--target=i586-pc-haiku`, the same
libstdc++ and Haiku headers, `-mstackrealign`) and everything else to g++. The
command lines ninja hashes do not change, so nothing else rebuilds.

With that, the bilinear resample of the video frame became the visible cost,
and `port-video.py` now draws video frames nearest-neighbour
(`RCH_VIDEO_BILINEAR=1` to undo). Measured on the live stream:

| build | VizCompositorThread | dropped | YouTube picked |
|---|---|---|---|
| -8 | 28% | 30% (18% steady) | 144p@15 |
| SIMD, bilinear | 21-31% | ~12% | 144p@15 |
| SIMD, nearest (-9) | 5.4% | 20% at 240p | 240p@30 |

What is left is the renderer's main thread at ~36%: YouTube's own script and
the live chat.

Do not `kill` a program Haiku's `profile` is sampling: on the VAIO that
panicked the kernel (General Protection Exception in kernel mode, thread
"profile", in `timer_interrupt`).

### 30 frames a second, not 60 (2026-10-01)

`HaikuCanvas::CreateVSyncProvider()` returned null, so viz ticked at 60 Hz and
every tick was a BeginFrame the renderer answered with requestAnimationFrame
callbacks, style and layout for whatever moves -- on YouTube, the player's
controls and the live chat, on the one core the video needs. It returns a
`gfx::FixedVSyncProvider` at 30 Hz now; `RCH_FPS=<n>` picks another rate.
Same live stream, same binary, one run each:

| rate | renderer main thread | YouTube settled on |
|---|---|---|
| 60 Hz | 21.6% | 144p-240p |
| 30 Hz | 14.2% | 360p for two minutes, 18-22% dropped |

(The 87 port measured "capping the frame rate does nothing" on a page load,
which is work that does not repeat per frame; an animating page does.)
