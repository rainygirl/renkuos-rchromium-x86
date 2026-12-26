# Building R Chromium (x86)

**English** | [한국어](BUILDING.ko.md)

The shipping build is **Chromium 114.0.5735.199** for 32-bit Haiku (`x86_gcc2`
hybrid). The port lives in `chromium114_port/`. `chromium87_overlay/`,
`chromium108_port/` and `scripts/` are older steps, kept for reference.
Nothing new is built from them, with one exception noted below.

Why 114: it is the last Chromium milestone where Rust is off by default, and
Rust has no Haiku x86 toolchain (`chromium114_port/README.md`, "Why 114 and
not 110"). 114 gets no upstream security fixes.

This is a long cross-compiled build, and parts of it were done by hand. Where
this guide could not be checked against a script in this repository, it says
**(unverified)**.

## Overview

- Everything, including the BeAPI code, is compiled with **Haiku's own gcc
  13.3** (`i586-pc-haiku`, the secondary x86 ABI of an `x86_gcc2` hybrid). It
  runs in a Linux container. There is no separate shim library: the
  BeAPI-derived classes are in an RTTI-compiled target inside the build.
- The one exception is Skia's `SkOpts.cpp`, which a wrapper sends to clang so
  that the raster pipeline gets SIMD.
- The port is a set of `port/port-*.py` scripts that edit the Chromium tree.
  It also adds whole files, which are copied in from `files/`. Qt is not used
  anywhere.

## Prerequisites

- **A Linux container on an arm64 host.** The recorded builds ran in
  `debian:bookworm` (arm64) under colima on Apple Silicon, with about 10
  CPUs, 24 GB RAM and 120 GB disk given to the VM
  (`chromium114_port/crosstools/README.md`). The scripts assume an arm64
  host: they build gn natively for arm64 and name
  `//build/toolchain/linux:arm64` as the host toolchain. An x86_64 Linux host
  would need different settings (unverified).
- **binfmt_misc with `qemu-i386`.** `mksnapshot` must be a 32-bit x86
  process, because V8 has no ia32 simulator. It is built with Debian's
  `gcc-i686-linux-gnu` and run through user-mode qemu. Only that one tool is
  emulated; everything else runs natively.
- **A case-sensitive filesystem.** Build inside the container's own
  filesystem, not a macOS bind mount: Haiku's tree has both `Screenshot/` and
  `screenshot/`.
- **A Haiku x86 machine** to take the sysroot from and to test on.
- **Time:** the incremental rebuild for -24 took 17 seconds; one that only
  touches a file in `content/shell` takes about 15. The memory pressure
  change for -29 (a mojom and `render_process_host_impl.h`) rebuilt 1944
  steps in 22 minutes at `-j8` on 6 CPUs; gcc was killed for want of memory
  on four of the largest `content/browser` files, which a second run at
  `-j3` finished in 52 s. A clean build
  takes many hours. Its length was not recorded end to end (unverified).
  `content_shell` comes out at about 275 MB (ELF32 i386).

The scripts hard-code a container layout. The Chromium tree is at
`/build/chromium114`, the cross tools are under `/build/generated.x86only`,
the compiler wrappers are in `/build/xwrappers`, and a bind mount at `/work`
holds the scripts, the sysroot tarball and `ninja.log`. Either use the same
layout or edit the paths in the scripts.

## The build container

The recorded 114 builds since 2026-10-28 ran in one long-lived container,
`rch114`. It was a plain `debian:bookworm` (arm64) started with
`sleep infinity`, plus a named volume `haikubuild` mounted at `/build`. All
work went in through `docker exec` and `docker cp`. Nothing about it was
written down when it was made. What follows was read off the stopped container
on 2026-12-16.

**The container itself holds no build state.** Its only package install was
the list in `port/build114.sh` (787 packages in all, with `nodejs` 18.20.4,
`gcc-i686-linux-gnu` 12.2.0 and `ninja` 1.11.1). It had no clang. Everything
else in its writable layer was scratch:

- copies of `port/port-*.py` scripts, identical to the ones in this repository;
- `args.gn` backups, also identical to what `port/gngen.sh` writes;
- ninja logs and about ten stripped `content_shell` test builds in `/tmp`;
- a TDLib build for the ended R Telegram, with a cmake 3.30.5 aarch64
  tarball. Its scripts are in that repository's history.

**The volume is the build.** Its contents on 2026-12-16 (22 GB):

| Path under `/build` | Size | Made by |
| --- | --- | --- |
| `chromium114/` (`out/haiku-x86` is 3.1 GB of it) | 16 GB | Release tarball, port scripts, `install-files.sh`, `gngen.sh`, `build114.sh` |
| `chromium-114.tar.xz`, `chromium-108.tar.xz` | 3.2 GB | Release tarballs as downloaded |
| `buildtools/` | 1.9 GB | Haiku buildtools checkout, for `build-x86-only.sh` |
| `generated.x86only/` | 834 MB | `crosstools/build-x86-only.sh` and `install-sysroot.sh` (`i586-pc-haiku-gcc` 13.3.0 and the sysroot) |
| `haiku/` | 304 MB | Haiku source checkout, for `build-x86-only.sh` |
| `generated.x86gcc2/` | 87 MB | The abandoned attempt at an `x86_gcc2` cross tool, kept for reference |
| `xwrappers/` | 36 KB | `port/setup-wrappers.sh` |
| `content_shell.stripped`, `rel26/`, `backup-*114/`, `cs114-*.log` | 0.7 GB | Release binaries and the backups and logs from individual feature builds |

The volume was created on 2026-09-25, before `rch114`, by the container that
built the toolchain (`crosstools/README.md`). Removing a container does not
remove its volume.

**To recreate the container**, use `chromium114_port/crosstools/Dockerfile`.
It installs the same package set, plus clang so that `setup-wrappers.sh` does
not have to install it. Build with `--build-arg WITH_CLANG=0` to match the old
container exactly. Then start it on the existing volume:

```sh
docker build --platform linux/arm64 -t rchromium114-build chromium114_port/crosstools
docker run -d --name rch114 -v haikubuild:/build -v "$PWD":/work rchromium114-build
docker exec rch114 bash /work/chromium114_port/port/build114.sh
```

With an empty volume, follow steps 1-4 below inside it first.

A snapshot of the old container's filesystem was committed as the local
image `renku/rch114:2026-12-16` (6.2 GB, arm64). The snapshot does not include
the volume.

## 1. Cross toolchain and sysroot

```sh
bash chromium114_port/crosstools/build-x86-only.sh   # Haiku's configure --build-cross-tools x86 -> i586-pc-haiku-gcc 13.3.0
bash chromium114_port/crosstools/install-sysroot.sh  # unpacks /work/haiku-sysroot.tar.gz
bash chromium114_port/crosstools/testcross.sh        # compiles and links a test program
```

- `x86_gcc2` cannot be built on its own, and gcc 2.95 cannot be built on an
  arm64 host at all. Neither is needed, because Chromium compiles through the
  secondary x86 ABI.
- **Take the sysroot from a Haiku x86 machine with `tar -czh`.** The
  libraries in `develop/lib/x86` are symlinks into the live system. Without
  `-h` they arrive dangling, and ld then reports `cannot find -lroot`.
  `install-sysroot.sh` expects `headers/` and `lib/x86/` at the top of the
  tarball. A command that probably produces this, run on the Haiku machine
  (unverified):

  ```sh
  cd /boot/system/develop && tar -czhf haiku-sysroot.tar.gz headers lib
  ```

## 2. Get Chromium 114.0.5735.199

Use the official **release tarball** for `114.0.5735.199`, unpacked at
`/build/chromium114`, rather than a gclient checkout. Then run:

```sh
bash chromium114_port/port/fetch-missing-sources.sh /build/chromium114
bash chromium114_port/port/build-gn-arm64.sh       # gn for arm64; the bundled gn is x86-64
```

The tarball leaves out test data that `BUILD.gn` still lists.
`fetch-missing-sources.sh` fetches those files from the tag or creates
placeholders for them. `build-gn-arm64.sh` installs build packages with
`apt-get` and writes `tools/gn/out-arm64/gn`.

## 3. Apply the port

Each `port-*.py` takes the Chromium root as its argument. Two of them take a
file instead: `port-build-config.py` takes `build/build_config.h` and
`port-buildconfig-gn.py` takes `build/config/BUILDCONFIG.gn`. Each one checks
whether its edit is already applied, so it is safe to run again. It prints
`PATTERN NOT FOUND` when the code it anchors on is gone.

There is **no driver script**, and the full order is not recorded. The only
recorded rule is that `port-fd0-workaround.py` runs after
`port-haiku-platform.py`. A reasonable order, following the dependencies, is
(unverified):

```sh
P=chromium114_port/port; S=/build/chromium114
python3 $P/port-build-config.py   $S/build/build_config.h
python3 $P/port-buildconfig-gn.py $S/build/config/BUILDCONFIG.gn
for p in gn-all target-guards os-detection os-asserts third-party-os \
         haiku-platform fd0-workaround compile-fixes libevent datapipe-size \
         sandbox hid-haiku extensions shell-chrome video msvdx \
         shell-external-protocol shell-load-first shell-ua-switch \
         recaptcha-time shell-downloads shell-address-image memory-pressure \
         shell-chrome-object; do
	python3 $P/port-$p.py $S
done
```

Then copy in the whole files. The Haiku toolchain and gn config
(`build/config/haiku/`, `build/toolchain/haiku/`, `build/toolchain/i686linux/`)
are **only in `chromium108_port/files/build/`**, and the 114 scripts and
`gngen.sh` refer to them. Install those first, then the 114 files (the
`chromium108_port` step is unverified):

```sh
bash $P/install-files.sh chromium108_port/files/build $S/build
bash $P/install-files.sh chromium114_port/files $S
```

## 4. Configure and build

```sh
bash chromium114_port/port/setup-wrappers.sh   # gcc-x86/g++-x86/... names, clang for SkOpts.cpp
bash chromium114_port/port/gngen.sh            # gn gen out/haiku-x86
bash chromium114_port/port/build114.sh         # ninja -k0 content_shell -> /work/ninja.log; JOBS (default 10)
```

The full gn args, each with the reason for it, are in `port/gngen.sh`. The
main ones are `target_cpu="x86"`, `is_clang=false`, `use_custom_libcxx=false`,
`enable_rust=false`, `ozone_platform="haiku"` with
`ozone_extra_path="//haiku_port/ozone_extra.gni"`,
`v8_snapshot_toolchain="//build/toolchain/i686linux:x86"`,
`v8_enable_pointer_compression=false` (so that the host torque agrees with
the 32-bit target), `use_egl=true` with ANGLE's GL and Vulkan back ends off,
`treat_warnings_as_errors=false`, `dcheck_always_on=false` and
`symbol_level=0`. The allocator flags that the 64-bit ports need
(`use_partition_alloc_as_malloc` and the others) are not set here.

`build114.sh` installs its build dependencies with `apt-get`. It points
devtools at the distribution's `node` and replaces the x86-64 `esbuild` with
the arm64 build of the same version. Its output summarises the failed edges.

Check that the binary has no Qt in it: `readelf -d content_shell | grep NEEDED`
must list `libbe.so` and no `libQt5*`. (`make verify-no-qt` checks only the
older overlays, not `chromium114_port/`.)

## 5. Package

Strip `content_shell` with the cross `strip`. No `.PackageInfo` for
`rchromium_x86` is kept in this repository, so a new package starts from the
previous released hpkg. On the Haiku machine:

```sh
mkdir work && cd work
package extract /boot/system/packages/rchromium_x86-*.hpkg
cp -f <new>/content_shell apps/RChromium/content_shell
# bump the revision in .PackageInfo, or pkgman will not see a change
package create -0 -C . -i .PackageInfo ../rchromium_x86-<new>.hpkg
pkgman install -y ../rchromium_x86-<new>.hpkg
```

The launcher, `apps/RChromium/rchromium.sh`, is `packaging/rchromium.sh` in
this repository, and `packaging/update-check.sh` and
`packaging/memory-watch.sh`, `packaging/clean-profile.sh` and
`packaging/launcher.conf.example` (from -31) go next to it, and from -36
`packaging/default-browser.sh` and `Open in R Chromium`
(`packaging/opener/`, built with
`sh packaging/opener/build.sh <cross-tools>/bin/i586-pc-haiku-g++ "" <out>`
and stripped; README "Default browser").
`sh tests/launcher-test.sh` checks the launcher's choices against a fake
`sysinfo` on any machine with `bash`.
To change only those files, no
build and no Haiku machine are needed:
renkuos-rchromium-arm64's `packaging/replace-in-hpkg.sh` extracts the
published package, writes the files over the old ones, drops every file
attribute and sets the two that belong (below), sets the revision and
creates the package again with the old one's compression. Run it inside the
Haiku build container or on Haiku:

```sh
PACKAGE_TOOL=<package> sh replace-in-hpkg.sh \
    rchromium_x86-114.0.5735.199-26-x86_gcc2.hpkg 27 out \
    "apps/RChromium/rchromium.sh=packaging/rchromium.sh" \
    "apps/RChromium/update-check.sh=packaging/update-check.sh" \
    "apps/RChromium/memory-watch.sh=packaging/memory-watch.sh" \
    "apps/RChromium/clean-profile.sh=packaging/clean-profile.sh" \
    "apps/RChromium/launcher.conf.example=packaging/launcher.conf.example" \
    "apps/RChromium/default-browser.sh=packaging/default-browser.sh" \
    "apps/RChromium/Open in R Chromium=<built opener>"
```

The package gets six file attributes and no others, and the script checks
that: `rchromium.sh` carries `BEOS:ICON` (from `rchromium.hvif`),
`BEOS:TYPE` text/x-shellscript and `BEOS:APP_SIG`
application/x-vnd.rainygirl-RChromium; `R Chromium`, the browser, carries
the same icon, its own signature application/x-vnd.rchromium-native and the
ELF application type. Revisions up to -31 also carried `SYS:PACKAGE`
attributes of an installed rchromium_x86 on a dozen files and an icon on
`content_shell.pak`, copied along from package to package; -32 has only
these six. `Open in R Chromium` (from -36) adds three: the ELF application
type, its signature application/x-vnd.rainygirl-RChromium-open and the icon.

A rebuilt binary goes in the same way:
`"apps/RChromium/R Chromium=<content_shell stripped with strip-x86>"`
(`content_shell` in the package is a link to it). -29 was made like this from
-28, with the binary, the launcher, `memory-watch.sh` and the four READMEs
under `documentation/packages/rchromium_x86/`, in 13 s inside the arm64 Haiku
build container. The Linux builds of `package` and `addattr` keep
attributes in their build tree's attribute emulation, which files them by
inode number and never forgets a deleted file's, so stale entries could
attach a dead file's icon to a new one; the script runs them with a private
copy of their libraries whose emulation uses an empty directory of the run.
A file the script writes over keeps its mode; a new one gets 755, or 644
under `documentation/` (up to -35 it made every file it wrote 755).

- **Compression.** `package create` defaults to level 9. On the 1.33 GHz
  Atom that ran for more than two hours without finishing. `-0` took one
  minute, but the package is 233 MB instead of 92 MB. The recorded -26
  release was made with `-z zlib`.
- **Use `pkgman install`, not a file copy** into `/boot/system/packages`.
  packagefs reads `administrative/activated-packages`, so a file copied in by
  hand is ignored.
- Do not run `pkgman full-sync` or `pkgman update` to fix a package problem.
  Both upgrade the whole system.

Maintainers publish releases.

## 6. Test on real hardware

Runtime testing is done on a physical Haiku x86 machine (the reference is a
Sony VAIO P, Atom Z520, 2 GB). QEMU is not used to verify R Chromium.

- Run with `--disable-in-process-stack-traces`. The crash signal then reaches
  Haiku's `debug_server`, which writes a full report when it is set to
  `default_action report`. Chromium's own
  handler prints only `[end of stack trace]` on this platform.
- A slow page is not necessarily stuck. x.com took minutes on the Atom the
  first time it loaded.
- Environment switches: `RCH_APP_NAME`, `RCH_NO_TOOLBAR`, `RCH_MSVDX=0`,
  `RCH_MSVDX_FIRMWARE`, `RCH_VP9=1`, `RCH_FD0_PROBE=1`,
  `RCH_INSTALL_AFTER=<seconds>`, `RCH_DRY_RUN=1` (the launcher prints the
  memory profile and the reason for each choice as `# ` lines, then the
  switches it would pass, and exits without starting the browser, the update
  check, the memory watcher or the cache cleaning). `scripts/sendkeys.cpp` types into a page
  without a person at the keyboard.
- `install.sh <dir-with-content_shell>` installs a build without packaging it.
  Its default directory is the old Chromium 87 build, so pass the directory.
- `scripts/check-on-device.sh user@host` checks an installed R Chromium on
  the machine over ssh: `chrome.cookies` through a test extension, and the
  input method's location reply (the Hanja list under the text) through
  `imeprobe`, which it compiles there with the native gcc2. It prints
  PASS/FAIL per check, stops only the browser processes it started and
  removes its temporary directory. These are the same checks as
  renkuos-rchromium-arm64's `smoke/run.sh --cookies --ime`. `--help` lists
  the options.

## Memory pressure and discarding

Chrome unloads ("discards") tabs that have not been looked at for a while
when the system runs short of memory. Chromium 114 on Haiku had none of the
pieces: `CreateMemoryPressureMonitor()` made no monitor on Haiku,
`SystemMemoryPressureEvaluator::CreateDefaultSystemEvaluator()` had no Haiku
case, the path that tells renderers the level was Android-only, content_shell
has no tab manager (`chrome://discards` and the Chrome features that tune
discarding have nothing to act on), and 114 has no in-place
`WebContents::Discard()`. The port now has all of it, mirroring the 154 port
(renkuos-rchromium-arm64, "Memory pressure and discarding") with the same
switches, so one launcher serves both.

**What the port adds** (`chromium114_port/port/port-memory-pressure.py`,
`chromium114_port/files/components/memory_pressure/`, the shell delegate and
the ozone window):

1. **A Haiku evaluator,**
   `components/memory_pressure/system_memory_pressure_evaluator_haiku.{h,cc}`,
   the 154 one in 114's `base::MemoryPressureListener::MemoryPressureLevel`
   spelling. Every 5 s it reads `get_system_info()` directly (114 declares
   `base::GetSystemMemoryInfo()` for Haiku but does not define it): free is
   `(max_pages - used_pages) * B_PAGE_SIZE`, what `sysinfo -mem` prints. It
   votes MODERATE below one share of RAM and CRITICAL below another; a new
   level is announced at once, a lasting MODERATE again every 10 s, CRITICAL
   every 5 s. `--rch-memory-pressure=<moderate>,<critical>` (percent,
   default `25,12`: 509 and 244 MB of the VAIO P's 2037 MB; `off` turns it
   off). The script adds it to the component's `BUILD.gn`, returns it from
   `CreateDefaultSystemEvaluator()` and adds `BUILDFLAG(IS_HAIKU)` to
   `CreateMemoryPressureMonitor()`.
2. **The level reaches the renderers.** In 114 this is Android-only in four
   places, all opened for Haiku: `ChildProcess.OnMemoryPressure` in
   `content/common/child_process.mojom` (its `[EnableIf=is_android]` becomes
   a `memory_pressure_to_child` feature that `content/common/BUILD.gn` sets
   for Android and Haiku), the handler in `content/child/child_thread_impl.{h,cc}`
   and `RenderProcessHostImpl::NotifyMemoryPressureToRenderer()` with its
   declaration. On Haiku a `MemoryPressureListener` in
   `render_process_host_impl.cc` sends every level to every live renderer,
   whose own listeners then purge Blink's caches and collect V8 garbage.
   `RenderThreadImpl`'s Android override (a user-level signal) stays
   Android's. In `--single-process` the child side does nothing, since the
   browser's listeners have already heard it.
3. **No `madvise()` on shared memory.** On CRITICAL the browser purges its
   discardable shared memory (`madvise(MADV_FREE)`) and later unmaps it, and
   Haiku's `discard_area_range()` leaves a shared mapping's cache locked, so
   the `munmap()` panics the kernel ("_mutex_lock(): double lock"; found with
   the 154 port on arm64). The script skips the `madvise()` on Haiku in both
   `DiscardableSharedMemory::Purge()` and `ReleaseMemoryIfPossible()` (the
   second is behind `ReleaseDiscardableFreeListPages`, off by default). After
   the build, `nm` on `obj/base/base/discardable_shared_memory.o` must not
   list `madvise`.
4. **A discarder in the shell** (`ShellDiscarder` in
   `shell_platform_delegate_aura.cc`). On CRITICAL it unloads the window that
   has been in the background for the longest: never the active one, one
   playing sound, being captured, still loading or not an http(s) page; only
   windows inactive for `--rch-discard=<minutes>` (default 5; `off` turns it
   off); at most one every 30 s. 114 has no in-place `Discard()`, so it makes
   a new `WebContents` for the same `BrowserContext` (hidden, no renderer),
   `CopyStateFrom(&old->GetController(), /*needs_reload=*/true)`,
   `SetWasDiscarded(true)`, moves the `ToolbarWidgets()` entry to it and swaps
   it in with `Shell::ReplaceWebContents()` (added by the script: delegate,
   `WebContentsObserver`, the extension hooks, the window). The old
   `WebContents` is destroyed, and with it the page's frames; a renderer left
   with no page exits. The replacement stays **out of the window** until the
   window is activated: even showing its aura window makes
   `WebContentsViewAura` report it VISIBLE, and the navigation controller then
   reloads at once (the first test build did exactly that, unloading and
   reloading every page).
5. **Activation from the BWindow.** Aura does not track activation here, and
   a Haiku window behind others stays VISIBLE to it, so
   `BrowserNativeWindow::WindowActivated()` (`haiku_beapi_views.cc`) runs a
   callback the shell sets with `ui::SetWindowActivationCallback()`
   (`haiku_browser_chrome.h`), with or without a toolbar. The discarder keeps
   its own last-active times from it; a new window counts as active only once
   Haiku says so. When an unloaded window is activated, the discarder puts
   the replacement into the window (`SetContents()`, whose `WasShown()`
   loads it) and the title comes back.
6. **The user is told.** The window title gets " (unloaded to free memory)"
   until it reloads, and a `notify` notification ("A page was unloaded to
   free memory", message ID `rchromium-discard`) names the page, with the
   launcher's icon. The log says `[RCH] memory is critical; discarded <url>
   (inactive N s)`, `[RCH] reloading discarded <url>`, and once a minute while
   nothing can go, `[RCH] memory is critical; no window to discard (<why, per
   window>)`.

The launcher passes `--rch-memory-pressure` and `--rch-discard` from
`launcher.conf` (`memory_pressure=25,12`, `discard_after_min=5`; README,
"Low memory"). An installed web app's own launcher passes neither and gets
the defaults. History survives a discard; form contents and the scroll
position do not, as in Chrome. The low-memory warning
(`packaging/memory-watch.sh`) stays: Chromium tells the user nothing until it
unloads a page.

**Tested on the VAIO P** (x86, Atom Z520, 2 GB, low-memory mode, from a test
directory next to the installed package, with its own profile), with
`--rch-memory-pressure=99,98` (CRITICAL from the start) and
`--rch-discard=1`, three windows opened from one local page with
`window.open` (Hacker News, BBC News; the opener then went to Wikipedia):

- The evaluator logged its thresholds and went 0 -> 2 at the first check.
  The three windows were unloaded one at a time, 60, 87 and 91 s inactive,
  at least 30 s apart; once the BBC page was passed over as still loading.
  Each title read "... (unloaded to free memory)", and no page loaded again
  by itself.
- Used memory (`sysinfo -mem`): 417 MB before the browser, 730 MB with the
  three pages, 529 MB with all three unloaded (-201 MB). The R Chromium
  teams went from 288 MB in three teams to 139 MB in two: the renderer that
  had held the pages (159 MB) exited.
- Activating a window (the B_WINDOW_ACTIVATED message app_server sends,
  `hey <team> _ACT Window 1 with active=bool(true)`, because the screen
  blanker held the screen) reloaded Hacker News in a new renderer, with its
  title back; deactivated, it was unloaded again 64 s later.
- No kernel panic in about 15 minutes of CRITICAL over two runs.
- The defaults log "moderate below 509 MB, critical below 244 MB of 2037 MB"
  and "inactive for 5 min"; `off` for both, and `30,15` / `10`, came through
  the launcher as expected.
- The notification itself could not be seen (the screen blanker was up).

## Disk use


The launcher picks a cache limit from the free space on the profile's
volume (`disk_cache_mb`, README "Disk use"). Chromium 114's content_shell
does not read `--disk-cache-size` (Chrome reads it in `chrome/`), so the
launcher passes it only for a build that would, and keeps the caches in
bounds itself: `packaging/clean-profile.sh --if-over <2 x limit>` empties the
HTTP, code and GPU caches before the browser starts when together they have
grown past twice the limit. On the VAIO P (Atom Z520) that check takes about
0.7 s with 53 MB of caches. `rchromium --clean-profile` runs the same script
for every cache, service worker caches included. It refuses while any
R Chromium process runs: Haiku's `ps` cuts command lines at 64 characters,
too short to tell which profile a browser has open. Chromium has no separate
media cache any more, so there is no `--media-cache-size` to pass.

## Traps

- **Never run two ninja processes in one output directory.** Check `ps` in a
  separate step before starting ninja.
- **Keep warnings from being errors (`treat_warnings_as_errors=false`)
  rather than fixing them one at a time.** Every `content_shell` failure so
  far has been a GCC 13.3 warning that `-Werror` turned into an error, not a
  real defect. Each change to the global config rebuilds the whole tree.
- **A clean compile log proves nothing at run time.** The work is done when a
  page renders in a Haiku window.
- **Do not reboot the test machine over an attached ssh session**
  (`shutdown -r`). It panics the kernel in sshd teardown.
- **Long CPU-bound jobs on the VAIO P can drop its wireless.** It roams and
  never gets a new address. Keep heavy work (such as compression) off it.
- `haiku_kernel_patches/K0001`-`K0004` are local Haiku kernel and library
  patches. The port works around `K0002` (libnetwork closing fd 0) on its own.

Further reading: `chromium114_port/README.md` (the 114 log: every problem hit
and its fix), `chromium114_port/crosstools/README.md` and `docs/history/`.
