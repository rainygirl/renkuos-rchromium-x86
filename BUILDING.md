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
- **Time:** the incremental rebuild for -24 took 17 seconds. A clean build
  takes many hours. Its length was not recorded end to end (unverified).
  `content_shell` comes out at about 275 MB (ELF32 i386).

The scripts hard-code a container layout. The Chromium tree is at
`/build/chromium114`, the cross tools are under `/build/generated.x86only`,
the compiler wrappers are in `/build/xwrappers`, and a bind mount at `/work`
holds the scripts, the sysroot tarball and `ninja.log`. Either use the same
layout or edit the paths in the scripts.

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
         recaptcha-time shell-downloads; do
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
`packaging/memory-watch.sh` and `packaging/clean-profile.sh` go next to it.
To change only those files, no
build and no Haiku machine are needed:
renkuos-rchromium-arm64's `packaging/replace-in-hpkg.sh` extracts the
published package, writes the files over the old ones (the launcher keeps its
icon and signature attributes), sets the revision and creates the package
again with the old one's compression. Run it where the Linux build of
`package` keeps attributes (inside the Haiku build container), or on Haiku:

```sh
PACKAGE_TOOL=<package> sh replace-in-hpkg.sh \
    rchromium_x86-114.0.5735.199-26-x86_gcc2.hpkg 27 out \
    "apps/RChromium/rchromium.sh=packaging/rchromium.sh" \
    "apps/RChromium/update-check.sh=packaging/update-check.sh" \
    "apps/RChromium/memory-watch.sh=packaging/memory-watch.sh" \
    "apps/RChromium/clean-profile.sh=packaging/clean-profile.sh"
```

Check the result with `package list -a`: `rchromium.sh` must still carry
`BEOS:ICON`, `BEOS:TYPE` and `BEOS:APP_SIG`.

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
  `RCH_INSTALL_AFTER=<seconds>`. `scripts/sendkeys.cpp` types into a page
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
when the system runs short of memory. R Chromium 114 (this port) cannot do
that, and no switch changes it (the 154 port for arm64 and x86_64 now can;
see below):

- **No memory pressure monitor.** `CreateMemoryPressureMonitor()` in
  `content/browser/browser_main_loop.cc` makes a
  `MultiSourceMemoryPressureMonitor` only on Apple, Windows, Fuchsia, Linux,
  ChromeOS (and Android in 154); on Haiku it returns null.
  `SystemMemoryPressureEvaluator::CreateDefaultSystemEvaluator()` has no Haiku
  case either. So `base::MemoryPressureMonitor::Get()` is null and no
  `MemoryPressureListener` ever hears a level: renderers never purge their
  caches or collect V8 garbage early because memory is low.
- **No tab manager.** The browser is content_shell. Discarding lives in
  `chrome/browser/resource_coordinator` and `performance_manager`, which are
  not built, so the Chrome features that tune it, and `chrome://discards`,
  have nothing to act on. The shell's `chrome.tabs` reports
  `discarded: false, autoDiscardable: true` and has no `tabs.discard`.
- **No primitive.** 114 has no `WebContents::Discard()`, only
  `SetWasDiscarded()` (154 has `Discard()`, behind
  `features::kWebContentsDiscard`).
- **Nothing from outside.** Without a remote debugging port (which the
  launcher does not open) a script cannot reach the browser. Killing
  renderer teams does not map to windows: in low-memory mode two renderers
  serve all pages, and content_shell does not reload a page whose renderer
  died.

So the launcher only warns (`packaging/memory-watch.sh`, README "Low-memory
warning"). Measured on the VAIO P (x86, low-memory mode, three windows:
Wikipedia, Hacker News, BBC News opened from one page with `window.open`):
used memory grew by 229 and 261 MB, the watcher itself takes 648 KB, the
warning fired once (a test limit of 1700 MB) and the watcher ended with the
browser.

The 154 port (renkuos-rchromium-arm64, arm64 -35 and x86_64 -26) now has a
Haiku memory pressure evaluator, forwards the level to its renderers and
discards the background window unused for the longest on CRITICAL; its
BUILDING.md, "Memory pressure and discarding", describes the patch. 114 was
not changed. What it would need, beyond the 154 patch:

1. **The evaluator** (`components/memory_pressure/system_memory_pressure_evaluator_haiku.{h,cc}`
   as in 154, with 114's `base::MemoryPressureListener::MemoryPressureLevel`
   spelling). It can read `get_system_info()` directly: 114 declares
   `base::GetSystemMemoryInfo()` for Haiku but does not define it. Then
   `BUILDFLAG(IS_HAIKU)` in `CreateDefaultSystemEvaluator()` and in the `#if`
   in `CreateMemoryPressureMonitor()`.
2. **Forwarding to renderers.** In 114 that is Android-only in three places:
   `ChildProcess.OnMemoryPressure` in `content/common/child_process.mojom`,
   its handler in `content/child/child_thread_impl.cc`, and
   `RenderProcessHostImpl::NotifyMemoryPressureToRenderer()` with its
   declaration in `render_process_host_impl.h`, plus a listener in
   `RenderProcessHostImpl` to call it. Without this only the browser process
   hears the level (in low-memory mode that includes the network service).
3. **The kernel bug the 154 patch ran into.** On CRITICAL the browser
   purges discardable shared memory with `madvise(MADV_FREE)` and unmaps it
   afterwards; Haiku's `discard_area_range()` leaves a shared mapping's cache
   locked, and the `munmap()` panics the kernel ("_mutex_lock(): double
   lock"). Skip that `madvise()` on Haiku in
   `base/memory/discardable_shared_memory.cc`, as
   `port-memory-pressure.py` in the 154 repository does.
4. **A discarder.** 114 has no in-place `Discard()`. Create a new
   `WebContents` for the same `BrowserContext`,
   `CopyStateFrom(&old->GetController(), /*needs_reload=*/true)`,
   `SetWasDiscarded(true)`, and swap it into the `Shell`, which owns
   `web_contents_` and binds its window to it: a `Shell::ReplaceWebContents()`
   that `shell_platform_delegate_aura.cc` here must follow (its
   `ToolbarWidgets()` map and the extension hooks are keyed by
   `WebContents*`). The x86 ozone window must report activation, so the
   shell can track which window was used last and call `LoadIfNecessary()`
   when a discarded one is activated (a Haiku window behind others stays
   VISIBLE to Aura, so `WasShown()` never comes). History survives; form
   contents and scroll position do not.
5. **A notification** when a page is discarded (154 uses `notify` and the
   window title).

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
