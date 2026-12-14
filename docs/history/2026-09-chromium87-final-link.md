# Linking Chromium 87 on the VAIO P

Moved verbatim from AGENTS.md on 2026-12-14. The final link of the 87 content_shell on the VAIO P (September 2026).

## The final link

Never reached yet, and the largest unknown in every estimate, so it was probed
ahead of time rather than waited for. The edge is in
`obj/content/shell/content_shell.ninja`, not `build.ninja`.

**Scale.** One `link` edge with **6,376 inputs** -- 5,479 `.o` and 897 `.a` --
written out as a 480,819-byte command line. The 5,217 objects that exist today
total 139 MB, so the complete input set should land near 170-190 MB. The
archives are small (605 of them come to 13 MB): most code is named directly as
objects rather than collected into libraries. It is a single static link,
`is_component_build` is false, driven by `g++-x86` over GNU ld (BFD) 2.45.1,
32-bit -- and that ld is single-threaded, rejects `--threads`, and there is no
gold, lld or mold on the machine. The link cannot be parallelised.

The ldflags GN generates:

```
-Wl,--fatal-warnings -Wl,--build-id -fPIC -Wl,-z,noexecstack -Wl,-z,relro
-Wl,-z,now -Wl,-z,defs -Wl,--as-needed -m32 -Werror -Wl,-O2 -Wl,--gc-sections
-Wl,--disable-new-dtags -Wl,-rpath=$ORIGIN -L/packages/nss_x86...
libs = -latomic -lsmime3 -lnss3 -lnssutil3 -lplds4 -lplc4 -lnspr4 -lnetwork
       -lm -luuid -lbe -lmedia -lexecinfo
```

with the whole input list inside `--start-group`/`--end-group`.

**Why memory is the question.** `--gc-sections` builds a whole-program section
reachability graph on top of everything ld already holds mapped, `-Wl,-O2` adds
its own pass, and the group brackets make ld rescan the archives until the
symbol set settles. Against 1.4 GB free on a 2,037 MB machine, with the linker
itself a 32-bit process, a link over ~190 MB of input is plausible but not
comfortable: GNU ld commonly peaks at several times its input size with
`--gc-sections`.

**The one large mitigation is already in place.** `symbol_level = 0`,
`blink_symbol_level = 0` and `v8_symbol_level = 0`, so none of these objects
carry debug information -- the single biggest factor in Chromium link memory.
Without it this link would not be worth attempting here, and it also means there
is nothing left to strip as a fallback.

**The machinery is known to work.** Rather than guess, a small executable was
linked with the same rule and flags: `build_utf8_validator_tables`, 279 inputs
including `base`, produced a 589,816-byte binary in 77 s. So on Haiku with this
toolchain `--fatal-warnings` does not trip, `-z,defs` resolves, `--gc-sections`
works, and the whole `-lbe -lnetwork -lmedia -lexecinfo` set links. What remains
unknown for `content_shell` is **scale** and **whether every symbol resolves
across the full set** -- not whether the link rule is viable.

Held in reserve if it runs out of address space, both confirmed supported by
this ld: `-Wl,--no-keep-memory` and `-Wl,--reduce-memory-overheads` (available
opt-in through `RCHROMIUM_LINK_LOWMEM=1` in the toolchain wrapper). Dropping
`--gc-sections` is the next lever, and `is_component_build = true` removes the
giant link entirely at the cost of shipping many shared objects. Do not apply
any of these pre-emptively: they would mask the real failure mode, and the flags
are known good at small scale.

**What was left to compile** when this was measured, from `ninja -n
content_shell`: 4,911 commands, of which `third_party` is 1,618 (the rest of
Blink, V8, Skia); the remaining 3,293 are `services` 654, `content` 634,
`components` 627, `media` 168, `ui` 139, `ppapi` 130, `gpu` 100, `device` 76,
`mojo` 54, `printing` 23, `storage` 22. Two thirds of the remaining work is
therefore ordinary Chromium C++ rather than Blink core, which is the part that
runs at 0.2-0.4 edges per minute. Estimates made from inside Blink core are the
pessimistic end, not the average.

## `--gc-sections` is load-bearing, not a memory lever (2026-09-22)

The section above lists "dropping `--gc-sections`" as the next lever after
`--no-keep-memory` and `--reduce-memory-overheads`, and
`scripts/linkretry-verified.sh` acted on that from attempt 3 onwards. It cannot
work. Four attempts on 2026-09-22 with the flag dropped all failed, and none of
them failed for memory:

	metrics_jumbo_2.o: in function
	  `metrics::DriveMetricsProvider::GetDriveMetricsOnBackgroundThread(int)':
	undefined reference to
	  `metrics::DriveMetricsProvider::HasSeekPenalty(base::FilePath const&, bool*)'

`components/metrics` only defines `HasSeekPenalty` in its per-OS files --
`drive_metrics_provider_{linux,win,mac,...}.cc` -- and this port compiles none
of them. The reference has therefore been unresolved since the first day this
target was attempted; `--gc-sections` discards the section that makes it before
ld ever has to resolve anything. `scripts/lowmem-toolchain/g++-x86` already
recorded exactly this happening to `protozero_plugin` and `wait4`, and the
lesson simply was not carried across to the retry ladder.

Two things follow. The six retries were never six tries at one thing: attempts
1-2 asked a memory question and attempts 3-6 could not have succeeded at any
amount of free memory, so a run that "failed six times" was really a run that
failed twice. And the levers that are actually available are the ones that cost
ld memory without costing correctness, in this order: `-Wl,-O2` (a string
tail-merge pass), then `--build-id` (ld hashes the finished ~188 MB image and
nothing in this port reads one), then symbols, last, because
`scripts/resolve_haiku_stack.py` needs `.symtab` to turn a Haiku backtrace into
names. The wrapper exposes all three (`RCHROMIUM_GC_NO_O2`,
`RCHROMIUM_NO_BUILDID`, `RCHROMIUM_STRIP`) and the ladder now walks them.

### The `.rodata` zero-page gate earns its keep

`scan_zero_pages.py`'s own docstring warns that a `.rodata`-only failure can be
a genuinely zero const object and says to look the address up before believing
it. Done, on the 2026-09-22 13:35 link, which the gate rejected for four
consecutive zero pages at `0x06ff4000` after the embedded blob had been
repaired and verified:

	0x06f68ae0 +0x0e6e1f  net::(anonymous namespace)::kPreloadedHSTSData

That is the HSTS preload trie, Huffman-coded data with no reason to hold 16 kB
of zeros -- and the known-good binary's `.rodata` has four zero pages that are
each **isolated**, never consecutive, which is the pattern the run limit was
written to allow. So the damage was real, it was outside the V8 blob, and
repairing the blob was not enough. Keep both gates.

## The kernel VM defect that made the final link unreachable (2026-09-02)

The content_shell link died twice in thread "ld" while writing the ~190 MB
output, both times with the same panic:

    PANIC: VMArea::Unwire(0x5e1f8000, 0x2000, 0): no such range
      unlock_memory_etc + 0x3e1  <- lock_memory_etc + 0x692
      IOBuffer::LockMemory(2070, true)
      bfs_write / file_write / common_user_io(..., 0x28000 (163840), true)

`lock_memory_etc()` registers a wired range covering an area's whole portion
of the request *before* wiring any page, then wires pages one at a time. Under
memory pressure `vm_soft_fault()` fails part-way, and the cleanup only unwires
the range outright when it failed on the very first page; otherwise it leaves
the range registered at full size and calls `unlock_memory_etc()` for just
`[lockBaseAddress, nextAddress)`. `VMArea::Unwire()` matches on
(base, size, writable) exactly, finds nothing, panics. The arguments match: a
160 KB write wired 40 pages, failed after 2, and the revert asked to unwire
0x2000.

Fixed by shrinking the range to what was actually wired before dropping the
cache lock -- `haiku_kernel_patches/K0001-*.patch`, committed to the fork
(`rainygirl/renkuos-private`, branch `patch-master-v2`).

**Build the kernel from the tree the machine is actually running.** The first
attempt built from a clone sitting at hrev99002+0 and would have silently
reverted 148 commits of kernel work -- `vm_page_writer.cpp` +128 lines,
`vm.cpp` +69, `vm_page.cpp` +84, including the modified-page-queue fixes this
port depends on. The running system is hrev99002+148+**dirty**, and that dirty
state lives in the Mac's `wt-new` worktree; reproduce it (`git diff HEAD
--binary`) on the build box before building. Pin the revision by writing
`generated/build/haiku-revision` and `last-built-revision` by hand, or
`haiku_devel`'s exact `requires: haiku==...` pin stops matching and the
development headers deactivate.

Verify the result carries the tree's changes rather than trusting the build
log: `_ReconcileAndNotify` (added by the dirty state) must appear in the
kernel's symbol table. All three kernels built during this episode were
exactly 2202761 bytes, so size proves nothing.

Two build-box workarounds, no sudo available there: Linux Mint 20.3 ships
libzstd.so.1 with no -dev symlink, and on its glibc 2.31 `pthread_once` is
still in libpthread, which the Haiku build-tool link line omits. Both are
supplied by making `~/lib/libzstd.so` a GNU ld linker script that INPUTs the
real libzstd and libpthread.so.0, with `LIBRARY_PATH=$HOME/lib`. Delete
`generated/objects/linux/lib/libbe_build.so` to force it to relink once the
script is in place.

## The final link's undefined symbols come in one batch, so fix them in one (2026-09-02)

The first content_shell link that survived to completion (see the kernel VM
defect above) ended with 39 undefined references across 25 distinct symbols.
The temptation is to fix the first one, relink, see the next -- at ~8 minutes a
link plus ~3 for `gn gen`, that is a whole day of round trips.

Do not. **`ld` reports every unresolved symbol in one pass**, so the first
failing link already hands over the complete list. Read it, diagnose all of it,
patch all of it, then link once.

Most of the 25 shared one root cause worth recognising on sight: **GN treats
Haiku as `is_linux`, C++ does not.** `build/config/BUILDCONFIG.gn` sets
`is_linux = true` for this port, so GN puts Linux-only files in the build --
but `build/build_config.h` defines `OS_HAIKU`, never `OS_LINUX`, so a guard
like

    #if defined(OS_LINUX) || defined(OS_CHROMEOS) || defined(OS_ANDROID)

compiles the file's entire body away. The object exists and contains nothing.
When a symbol is undefined but its `.cc` is clearly in the target, check the
internal guard before anything else.

The 25 sorted into six shapes, each with a different right answer:

- **A guard that already has a stub branch for other platforms** -- join it.
  `NativeEventObserver::{Register,Deregister}Observer` has empty bodies for
  OS_ANDROID/OS_FUCHSIA; Haiku wants exactly that (0064). Same for minizip's
  `fopen64` aliases, which already have a `__FreeBSD__` branch (0063).
- **A file dropped for Haiku with no replacement** -- write one.
  The HaikuPorts patchset removes `debug/proc_maps_linux.cc` (correctly, there
  is no /proc) but, unlike every other file it drops there, substitutes
  nothing, while `stack_trace_posix.cc` still calls it (0065).
- **A GN condition that is stricter than the code needs** -- relax it.
  `ui/touch_selection` hides its aura sources behind `use_aura &&
  toolkit_views`; neither file touches views, and this port sets
  `toolkit_views = false` (0066).
- **A target that is simply not in this graph** -- guard the caller.
  `SkOpts::Init_skx` is called behind a runtime AVX-512 check the Atom Z520 can
  never pass; QtWebEngine already guards it, so extend that guard (0067).
- **A half-finished earlier patch** -- finish it. 0060 dropped the crashpad
  *library* for Haiku but left the client that subclasses `CrashReporterClient`
  in the build, so its whole vtable went undefined (0068 + U0007).
- **A call site guarded only at runtime** -- guard it at compile time.
  `WebTestingSupport::InjectInternalsObject` is behind a command-line switch,
  which does not stop the linker looking for it (U0008).

Two traps met while writing those patches:

- Hand-counted diff hunk headers were wrong twice ("corrupt patch at line N").
  Apply the edit to the real file, run `diff -u`, and paste that; never count
  `@@ -a,b +c,d @@` by hand.
- `sources -= [...]` must go in the target that *owns* the source. Putting the
  crashpad-client removal in `content_shell_lib` (where the other `is_haiku`
  `deps -=` blocks live) made `gn gen` fail with "you were trying to remove ...
  but it wasn't there"; it belongs in `content_shell_app`.

Finally, the link surfaced a failure that is not a symbol at all:
`v8_context_snapshot_generator`, freshly built, is killed by the kernel when
run ("Kill Thread", exit 149) -- a 122 MB binary plus a V8 heap does not fit
here. `use_v8_context_snapshot = false` in `args.gn` skips it; `snapshot_blob.
bin` is the fallback and was already present. **Budget for the rebuild before
doing this**: that flag is on the compile command line of every target that
uses it, so ~178 objects, including the heavy content/browser jumbo units, are
invalidated. Generating the snapshot by hand and leaving the flag alone would
have been cheaper if the generator could be made to run at all.
