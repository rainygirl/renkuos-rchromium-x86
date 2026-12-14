# Building Chromium 87 on the Atom: kernel wedges, QEMU, the toolchain and the machine

Moved verbatim from AGENTS.md on 2026-12-14. Findings from building Chromium 87 natively on the VAIO P (August-September 2026).

## Oversized jumbo translation units wedge the kernel, they do not merely stall (2026-08-21)

The earlier read of this failure -- "jumbo TU size wedges the machine" -- was
right about the trigger and wrong about the mechanism, and the difference decides
how to detect it. Measured this time, on `blink/renderer/platform`:

| unit | files merged | outcome |
| --- | --- | --- |
| `platform_jumbo_2.o` | 10 | finished in 1.8 min, 138 KB |
| `platform_jumbo_1.o` | 78 | **0 bytes after 3h36m** |
| `platform_jumbo_3.o` | 50 | **0 bytes after 3h36m** |

Both stuck units had `g++-x86` alive with a `cc1plus` and an `as` child (`-pipe`,
which is why the `.o` exists at zero length from the start -- `as` creates it and
waits on the pipe). What makes this a wedge and not slowness:

- `top` showed **no compiler thread at any CPU percentage** -- the busiest thread
  on the machine was Deskbar at 0.3%. The processes were blocked, not computing.
- Memory was not the constraint: 1.65 GB of 2.14 GB free, swap 2.11 GB of
  2.14 GB free, `needed memory: 0`. `listarea` on the `cc1plus` team showed an
  ordinary address space, nothing near 32-bit exhaustion.
- **`kill -9` did not remove them.** `ninja` died to SIGKILL; the two `g++-x86`
  drivers and their four `cc1plus`/`as` children survived it. Uninterruptible in
  the kernel.
- Afterwards every write to `/boot` blocked forever -- `cp`, `echo >`, even
  `find -delete`. Read-only work still answered instantly from cache (`date`,
  `ps`, `tail`, `listarea`) and the box still replied to ping. So the machine
  looks alive to every cheap probe while being unable to make progress.

Detection rules that follow from this, since the cheap probes all lie:

1. Do not conclude "still compiling" from live `g++-x86`/`cc1plus` processes.
   Check `top` for actual CPU, and check whether the target `.o` is still zero
   length. A zero-length `.o` whose mtime is hours old is the signature.
2. Do not conclude "no compiler running" from `ps | grep cc1plus`. Haiku's `ps`
   truncates the command column at about 63 characters and the real path
   (`/boot/system/develop/tools/x86/bin/../lib/gcc/i586-pc-haiku/13.`) fills it
   completely, so `cc1plus` never appears. Grep `i586-pc-haiku` instead. This
   mistake has now been made twice in this port.
3. The watchdog cannot recover this. It restarts only when nothing is running,
   and here everything is running -- forever. A wedge of this kind needs a human
   or an external timeout, not the watchdog.

The fix is to stop generating units this large. `build/config/jumbo.gni` sets
`jumbo_file_merge_default = 50` and uses `jumbo_file_merge_goma = 8` when goma is
enabled, so 8 is a limit upstream already considers reasonable; the 10-file unit
above compiled in under two minutes. Adding `jumbo_file_merge_limit = 8` to
`args.gn` regroups every jumbo target. That invalidates the 86 good jumbo objects
built so far (88 existed, 2 were the zero-length stuck pair), which is a bounded
and acceptable cost -- and small units also mean a panic or wedge costs one short
compile instead of four hours.

That change could not be applied while the machine was in this state, because
writing `args.gn` is a write. It has to be the first thing done after the reboot,
before the pipeline is started.

## What the wedge is, and what it is not (2026-08-22)

The wedge described above was chased to a wrong conclusion first, so both the
negative result and the reasoning that produced it are worth keeping. The
conclusion drawn at the time -- that `-j1` was the only answer -- did not hold:
see the GCC garbage-collector wrapper below, which brought `-j2` back.

**What the wedge actually is.** Two concurrent *large* translation units hang the
machine. The same two blink platform units wedged it twice at `-j2`
(`platform_jumbo_71`, 14 merged files, and `platform_jumbo_72`, which carries the
four big generated tables -- `character_property_data`, `color_data`,
`font_family_names`, `runtime_enabled_features`). Compiled **one at a time** both
finished normally: 346,472 and 459,356 bytes, `cc1plus` at 49% CPU throughout. So
it is not the individual unit, and not memory -- 1.7 GB free, `needed memory: 0`,
swap untouched every time.

Note also that `jumbo_file_merge_limit` is an average, not a cap.
`merge_for_jumbo.py` does path-aware chunking: it starts from uniform chunks and
then moves the boundaries to path-rank boundaries, so individual units overshoot
the limit. With the limit at 8, unit 71 still got 14 files. Setting the limit
does not bound the worst case.

**The hypothesis that failed.** The morning's kernel panic was
`PAGE_ASSERT(page->State() != PAGE_STATE_MODIFIED)` in `vm_page_free_etc()`,
reached from `VMCache::Delete()`, in a `cc1plus` thread unmapping a 32 MiB range.
Upstream fixed exactly that in `a964c2cdaf` (bug #20240). A concurrency-dependent
hang plus a panic in the same VM path made "one bug, two faces" look compelling.
It was tested directly: the full `haiku` package set was upgraded to a kernel
carrying that fix (plus `vm.cpp` +42 and `vm_page_writer.cpp` +8), the two
offending objects were deleted, and they were rebuilt concurrently at `-j2` --
the exact workload that had wedged the old kernel twice.

It wedged again, identically. Twelve minutes of both cores at 49%, then 0% CPU,
both objects at zero length, `cc1plus` surviving SIGKILL, every write to `/boot`
blocked. **So the panic and the wedge are separate defects.** The new kernel does
fix the panic -- no assert has fired since -- and it boots cleanly with two CPUs,
wireless, and the no-logo loader, so it was kept.

**What to do about it.** `RCHROMIUM_JOBS=1` in
`scripts/continue_native_content_shell87.sh` (original saved as `.bak-j2`). Half
speed, but it runs unattended, and the watchdog cannot recover a wedge -- every
process is alive, so its "nothing is running" restart condition never fires. Each
wedge costs a reboot, manual recovery, and whatever writes the filesystem had not
flushed; that is worse than the lost parallelism.

The next lead, for whoever picks this up: the kernel's `page daemon` thread keeps
running through the wedge (measured at 1.0% and 4.2% while every `cc1plus` sat at
0%), and swap grows slightly even with 1.7 GB free. Something in the paging path
is making progress while the faulted threads never resume. That is where to look,
not in `VMCache::Delete`.

**A second trigger, same defect (2026-08-30).** The wedge recurred -- total
freeze, no panic screen, mouse cursor dead, unrecoverable short of a hard power
cycle -- this time in `content/browser`'s jumbo units, not blink platform's.
Every `browser_jumbo_N.o` that reached completion in `.ninja_log` took between
2.4 and 35.7 minutes on its own; `jumbo_file_merge_limit = 8` did not save it,
because content/browser's own files are large enough alone (`browser_main_loop.cc`
is 57 KB and one of the heaviest single translation units anywhere in Chromium).
Two of these landing on the machine's two `-j2` slots at once reproduced the
exact same symptom already described above.

First fix tried: `never_build_jumbo = is_haiku` on the whole `browser`
`jumbo_static_library` (same technique as the V8 targets in `0050`-`0052`).
It worked, but cost far more than expected -- un-merging turned 109 jumbo
units into 833 individual compiles, and per-file times measured afterward
showed why jumbo existed in the first place: most content/browser files pay
several minutes each just parsing the same heavy Chromium/Mojo headers
repeatedly (`appcache_request_handler.cc` alone: 12.4 min; ten sampled files
averaged over 6 min each). Total throughput for this one target dropped
roughly 3x. Reverted.

**What replaced it (patch `0061`).** Went back to `.ninja_log`'s per-merged-
group history to separate a genuine single-file outlier from a diffusely
heavy group. `browser_jumbo_13` (35.7 min) merged only three files, two of
them a few KB each, so its time is essentially `browser_main_loop.cc` alone --
a real outlier worth excluding on its own. The appcache group
(`browser_jumbo_2`-`6`, 21-33 min each merging ~8 files) is different: not
one bad file dragging light partners, but many moderately-heavy files (6-12
min each) compounding together. Of those, `appcache_internals_ui.cc` and
`appcache_request_handler.cc` are the two confirmed individually heaviest
(12.3 and 12.4 min alone). `0061` excludes exactly these three files via
`jumbo_excluded_sources`, gated on `is_haiku`, leaving `jumbo_file_merge_limit
= 8` and jumbo itself intact for everything else in content/browser. This
does not guarantee no two-heavy-file pairing can ever recur in the appcache
group, but every remaining unit is in the 6-12 min range that never
reproduced a wedge, not the 21-35 min range that did -- without the 3x
throughput cost of disabling jumbo for the whole target.

**A third occurrence, a better diagnostic this time (2026-08-31).** Two
consecutive watchdog restarts both failed to progress past
`browser_jumbo_45.o` -- not slow, genuinely stuck: no toolchain process
running, `.ninja_log` flat for 30-45 minutes each time, watchdog eventually
parked. Running ninja by hand under direct observation caught it live: free
memory fell from 1.9 GB to 46 MB in under two minutes while
`browser_jumbo_46.o` and `browser_jumbo_47.o` compiled concurrently at `-j2`,
aborted with SIGINT just ahead of what very likely would have been another
full wedge.

Rather than guess again, all 14 files across those two jumbo groups were
compiled standalone, one at a time, with peak memory sampled every second.
Eleven were unremarkable (265-577 MB). Three were not:
`media/audio_stream_monitor.cc` (490 s, 1.35 GB), `media/flinging_renderer.cc`
(444 s, 1.27 GB), and `media/forwarding_audio_stream_factory.cc` (493 s, 1.37
GB) -- all wrapping heavy audio-service Mojo IPC interfaces, none of them
large as raw source (13 KB at most). Any two of these summing in the same
`-j2` window exceeds this machine's 2 GB of RAM outright. Patch `0062` adds
exactly these three to the same `is_haiku`-gated `jumbo_excluded_sources`
list `0061` started; the other eleven stay in jumbo.

The general lesson: this class of outlier isn't tied to raw file size or to
any one subsystem (browser_main_loop.cc, appcache, now media/audio) -- it's
wherever a file pulls in unusually heavy generated bindings. It will very
likely surface again in some other content/browser subdirectory. When it
does, this same measure-each-file-standalone method is what found the actual
culprits both times, faster and more precisely than guessing from merged-
group times alone.

Two process notes from this episode. Repeated resets during POST are the SMP
reroll re-tossing for the second CPU, up to eight times, roughly four minutes;
they were twice mistaken for a boot failure and caused two pointless rollbacks --
`grep -iE 'reroll|early wake' /var/log/syslog` settles it in one command. And
running `ninja` by hand needs the pipeline's environment: without
`PKG_CONFIG_PATH=/boot/system/develop/lib/x86/pkgconfig`, `gn gen` fails on `nss`
and ninja refuses to build anything.

## The wedge is an upstream Haiku bug, and it stays a local patch

For the record, since it changes how the fix should be treated: the modified-page
quota deadlock documented above is **upstream Haiku's bug, not something this port
introduced.** It arrived with `de0a0420a8` (2026-04-14, "Implement modified page
quotas and wait for them in the file cache"), is present in every kernel from
April 2026 onward, and upstream master as of `c8c92a655d` still has it -- the only
later commit touching `vm_page_writer.cpp` is `fbe4749097`, a rename.

Reporting it upstream is out of scope here and should not be proposed. The fix
lives in this patch set and travels with `vaio-p-patches.diff`; treat it as
permanently ours and re-apply it whenever the base moves, the same as every other
patch here. Note it will keep looking like a VAIO-specific fault to anyone who has
not read this: the quota is denominated in estimated write *duration*, so only a
disk slow enough to inflate that estimate crosses the threshold.

## Measured: QEMU on this host is slower than the VAIO, so the build stays put

The idea was that emulating x86 on an Apple M2 with four vCPUs would beat a
single-core 1.33 GHz Atom, and that a fast virtual disk would sidestep the
modified-page quota deadlock. The second half is probably true. The first half is
not, and it was measured rather than assumed.

`qemu-system-i386` on Apple Silicon has **no hardware acceleration** -- `-accel
help` lists `tcg` only -- so every x86 instruction is translated. The cost is much
larger than the M2's advantage over the Atom.

Same template-heavy 43-line C++ file, same `g++-x86 -std=gnu++14 -O2`, same
secondary ABI, on both machines:

| | wall time | per object |
| --- | --- | --- |
| VAIO, 1 compile (its build running alongside, so contended) | 98.4 s | 98.4 s |
| QEMU 4 vCPU, 1 compile, machine otherwise idle | 256.2 s | 256.2 s |
| QEMU 4 vCPU, 4 concurrent compiles | 516.0 s | **129.0 s** |

So one emulated core is about 2.6x slower than one contended Atom core, and four
of them together still finish an object more slowly than the Atom does while
sharing itself with a running build. Four concurrent compiles gave only a 2x
aggregate speedup over one, not 4x -- MTTCG does not scale linearly here. Against
an *unloaded* VAIO the gap is wider, and wider again on the boots where the second
CPU comes up.

`gn gen` told the same story earlier and more cheaply: 1040 s in the VM against
152 s on the VAIO, 6.8x, on a workload that is mostly single-threaded.

**Conclusion: build on the VAIO.** Do not revisit QEMU as a build host on an ARM
Mac unless x86 hardware acceleration becomes available.

The VM is still worth keeping for what it is good at -- it boots in ~36 s to a
working sshd, has four CPUs that always come up, and cannot wedge the way the
VAIO does -- so it is the right place to smoke-test `content_shell` once it links,
and to try anything that risks making a machine unbootable. Its disk image is
`~/haiku-qemu/target.img` (40 GB, installed and provisioned: `g++-x86`,
python 3.14, ninja 1.13.2, the x86 dev headers, and a 2.5 GB copy of the source
tree with `out/` excluded). Boot it with the same qemu line recorded in the
session log; the ssh key is already in place on port 2222.

Two notes on getting it built, since they cost time: the `haiku_devel` and
`haiku_x86_devel` packages are hard-pinned to the exact `haiku` version, so they
have to come from the same local build that produced the image (`_115` from
`generated.vaio-master`), not from HaikuPorts. And a hand-rolled install needs the
packagefs shine-through directories -- `system/{cache,non-packaged,var}` and the
`home/config` equivalents -- or the system mounts read-only and init dies with
"Launching init /tmp failed: Read-only file system".

## The GCC GC wrapper keeps `-j2` alive, and it made the build faster (2026-08-24)

Page exhaustion, not the quota deadlock, is what was panicking the machine at
`-j2` after the kernel fix went in. The third panic was `unlock_memory_etc`
<- `lock_memory_etc` <- `IOBuffer::LockMemory(1890 pages)` on a BFS read for
`cc1plus`, with the syslog flooded by `low resource pages: critical -> ...`.
Swap was ruled out as the cure: it sat 99% free through every critical, so the
limit is the 1.8" disk's speed, not space.

The mitigation is a pair of PATH wrappers, `bin-lowmem/{gcc,g++}-x86`, that add
`--param ggc-min-expand=10 --param ggc-min-heapsize=32768` to compiles only.
They are wrappers rather than GN cflags on purpose: ninja hashes the command
string, so putting the flags in `cflags` would invalidate and rebuild all
~10,000 objects already done. The wrapper leaves the string as `g++-x86`.
Copies live in `scripts/lowmem-toolchain/`, and
`scripts/continue_native_content_shell87.sh` prepends the directory to PATH.

The prediction was that this would trade speed for memory. It did the opposite.
Through the heaviest section of Blink core, with both compilers wrapped:

| unit | without wrapper | with wrapper |
|---|---|---|
| `core_generated_jumbo_12` | 24.29 min | 17.94 min |
| `css_jumbo_1` | 12.08 min | 9.82 min |
| `css_jumbo_2` | 8.35 min | 7.69 min |
| `css_jumbo_3` | 3.25 min | 2.90 min |

Tighter GC costs CPU, but these units had been paying far more than that in
paging. Removing the pressure more than paid for the collections. Swap use
stayed at 11-22 MB of 2,037, free memory at ~1.75 GB, and `low resource pages:
critical ->` did not advance past 63 once through the section that had panicked
the day before.

Two things to know when reading the health scripts. The `-> critical` count is
not a usable measure: `low_resource_manager.cpp:174` logs `old -> new`, yet the
inbound count reads 0 while the outbound reads 63, so trust the absence of
panic, assert and wedge plus the swap figure instead. And the `-j` comment in
`continue_native_content_shell87.sh` still describes the wedge as the reason for
`RCHROMIUM_JOBS=1`; that wedge was the modified-page quota deadlock and is fixed
in the kernel. The comment is stale, and was left alone deliberately -- `sh`
reads a running script incrementally, so editing it mid-build risks corrupting
execution. Fix it once the build is done.

## ninja can stop collecting finished work while staying alive (2026-08-24)

A failure mode distinct from the jumbo-TU wedge documented above, and one that
none of the existing checks caught.

At 23:06 ninja stopped making progress. What it looked like:

* `svg_jumbo_12.o` (23:07) and `svg_jumbo_14.o` (23:10) were written to disk
  **after** the last `.ninja_log` entry at 23:06. The compilers ran, finished
  normally and produced their objects; ninja never collected the completions and
  so never started anything else.
* `strace` attached for 400 seconds captured **zero bytes**. ninja was not
  issuing syscalls at all -- blocked inside one it had already entered.
* Nothing in the syslog. Memory was fine (last `critical` at 20:52, 1.8 GB
  free). `/boot` was writable. No assert, no panic.

Contrast with the earlier wedge: there `cc1plus` stayed alive at 0% CPU,
survived SIGKILL, and every write to `/boot` blocked afterwards. Here the
compilers exited cleanly and the filesystem was healthy. The two need different
diagnoses and only one of them is a kernel problem.

### It went unreported for 33 minutes, and that was a tooling gap

`memcheck.sh` printed the last line of `native-content-shell.log` and the last
four durations from `.ninja_log`. Both look identical whether the build is
working or dead: the text log is truncated on every watchdog restart, and past
durations do not change. The only signal was that `.ninja_log` had stopped
growing, which nothing was reading.

The watchdog had the same blind spot from the other direction: its test was
`ninja_running || pipeline_running`, so an alive-but-wedged ninja put it to sleep
for 300 seconds at a time, indefinitely.

Both now check `.ninja_log`'s mtime. `memcheck.sh` prints
`progress: <n> edges, last <m> min ago [ok|STALLED|suspicious]`, and the
watchdog treats "ninja alive, `.ninja_log` idle 30+ min, no toolchain process
running" as a stall and recovers from it. Thirty minutes is deliberately
generous: the longest single unit measured is 24.29 min
(`core_generated_jumbo_12`), and the no-toolchain-process test is what keeps a
long final link from being mistaken for a stall.

### Killing ninja costs more than it looks

Recovering meant killing ninja, and `kill -9` truncated `.ninja_deps` from
15,214,540 to about 13.2 MB. Objects survive a truncated deps log; their
*records* do not, and ninja rebuilds anything whose record is missing:

```
ninja explain: deps for '.../css_jumbo_1.o' are missing
ninja explain: stored deps info out of date for '.../clipboard_types_jumbo_1.o'
```

180 blink core objects sit on disk and will be compiled again -- roughly 14
hours. Part of that is the truncation and part is the watchdog's `gn gen`
re-run changing command hashes; the two cannot be separated after the fact.

SIGTERM was sent first, but only four seconds were allowed before escalating,
which is nothing for a process blocked in a syscall. `stop_ninja()` in the
watchdog now copies `.ninja_deps` to `.ninja_deps.pre-kill` first, then walks
INT -> TERM -> KILL with a full minute at each step.

### If this happens again

1. `sh /boot/home/rchromium-native/memcheck.sh` -- the `[STALLED]` marker and the
   watchdog line are the first two things printed.
2. Confirm before acting: is `.ninja_log`'s mtime old, are objects newer than it,
   is `strace -f -s <ninja pid>` silent?
3. Let the watchdog handle it. It backs up the deps log and escalates signals
   properly. Starting a second ninja by hand is the one thing that makes this
   worse, and the watchdog is already trying to restart.

## Recurring: the wireless dies during long builds (2026-08-25; cause found 2026-09-23)

**The prime suspect below is wrong.** The section names a PCI D3/D0 power
cycle in `if_ath.c` as the likely mechanism and says to grep for
`repeated beacon miss recovery, power-cycling the adapter` after the next
occurrence. That was done on 2026-09-23, after a half-hour outage under a
compression run, and the line is not in any syslog on the machine -- not that
day, not the day before. The escalation never fires.

What the log shows instead is a roam that loses the lease:

	11:24:51 wlan: beacon miss, mode STA state RUN
	11:24:52 ieee80211_new_state_locked: RUN -> SCAN
	11:24:52 /dev/net/atheroswifi/0: link down
	11:24:52 Send DHCP_RELEASE to <router>:67
	11:24:54 [e8:48:b8:28:a5:8a] station assoc via MLME     <- a different AP
	         (nothing further: no link up, no DHCP, for thirty minutes)
	11:30:50 /dev/net/atheroswifi/0: link down
	11:54:02 (after reboot) link up -> DHCP_DISCOVER -> <vaio>

The adapter associates with the new access point and the driver never reports
`link up` for it, so Haiku's DHCP client -- which has just released the
address on the way out -- never asks for another one. Associated, no IP, until
reboot. `bb hang detected (0x4), resetting` appears 89 times across the same
period, which is the load side of it, but the outage itself is the missing
link-up.

Load is the trigger rather than the cause: beacon misses cluster when the CPU
is pinned, and each one is a chance to roam. That makes "do not pin the CPU
for hours" a real mitigation (see the repackaging section: `package create -0`
turned a two-hour compression into one minute), and it makes the driver's
link-up reporting after a roam the thing to fix.

The rest of this section is kept as written, including the wrong hypothesis,
because the reasoning that produced it is sound and only the conclusion was
untested.

### Original notes (2026-08-25)

Twice on 2026-08-25 -- around 08:11 and again around 11:00 -- the machine went
unreachable over both Tailscale and the LAN while a build was running. The user
identifies this as a known recurring wireless failure on this box, not a crash.
That reframes the morning incident: the 08:13 reboot was almost certainly a
manual recovery, not evidence of a kernel fault. Nothing in the syslog pointed
at one, which fits.

Two things follow. The build keeps running through it -- ninja does not care
about the network -- so an unreachable machine is not a stopped build, and the
first thing to check on reconnect is `.ninja_log`'s mtime, not the uptime.
And the loss of SSH is the loss of *observation*, which is why every safeguard
had to move onto the machine itself (the watchdog, the crash reports) rather
than living in a session that can be cut at any moment.

### Prime suspect: our own power-cycle escalation

`if_ath.c` in this patch set escalates repeated beacon-miss recovery to a full
PCI D3/D0 power cycle, gated to exactly this card:

```c
if (!associated && sc->sc_bmiss_count >= 3
    && pci_get_vendor(sc->sc_dev) == 0x168c
    && pci_get_device(sc->sc_dev) == 0x002a) {
	pci_set_powerstate(sc->sc_dev, PCI_POWERSTATE_D3);
```

The comment directly above it already states the risk: "an Atheros part that
needs its firmware reloaded after D3 may not come back at all until the machine
is rebooted". The same comment records the other half of the mechanism -- under
a native Chromium build at -j2, beacon misses arrive roughly every two to four
minutes for as long as the build runs.

Put together: during a long build the miss rate is high, so if the association
drops for any reason the counter reaches three quickly, the adapter is power
cycled, and it may never return until reboot. That matches the symptom exactly,
including why it only shows up during long builds.

This is a hypothesis, not a finding. What would settle it is a single line in
the syslog before the network goes:

```
repeated beacon miss recovery, power-cycling the adapter
```

Grep for it after the next occurrence. The morning's syslog.1 showed the
deauth (reason 3) and SCAN -> AUTH -> INIT churn but not that line -- though
that file had rotated at 512 KB and only covered 08:05-08:12, so its absence
proves nothing.

If confirmed, the escalation needs to be safer rather than removed: it exists
because this card otherwise stays deaf after repeated beacon loss, so both
branches end in dead wireless. Options worth weighing then: verify the adapter
actually came back after D0 and reset it if not; cap the escalation to once per
boot; or require the misses to span a longer window so build-load noise cannot
reach the threshold.

## `sh` dies inside `$( )` on this system, and it takes the watchdog with it (2026-08-26)

Fifty-five crash reports appeared on the Desktop in one day, all of
`/boot/system/bin/bash` running as `sh`, all at the same instruction. They are
not incidental: they arrived in bursts at 07:06, 07:12 and 07:17 -- exactly 300
seconds apart, which is the watchdog's poll interval -- and the watchdog was
dead afterwards. The supervisor was being killed by the machine state it exists
to survive, which is why stalls went unattended for hours on 8/25 and 8/26.

The stack is the same every time:

    command_substitute + 0x5aa        bash forks a child for $( ), child exits
      exit -> terminate_program
        call_term_functions(image_t*)     runtime_loader walks the fini list
          libhistory.so.8.2 _fini (0x8708)
            __do_global_dtors_aux (0x1d94)
              1dc7:  mov 0x114(%ebx),%eax     ; ebx = GOT base, so this is .data[0]
              1dcd:  cmpl $0x0,(%eax)         ; <-- SEGV

`.data[0]` is `dtor_idx` from gcc's crtstuff. Its file image is `08a50000`, an
`R_386_RELATIVE` relocation pointing at `.dtors + 4`, and `.dtors` itself is the
usual `ffffffff 00000000` terminator pair. Nothing about that is unusual --
`libreadline.so.8.2` on the same system has byte-identical structure, the same
relocation on its own `.data[0]`, and never crashes.

What settles it is the value that was actually in `dtor_idx`, read out of the
crash frame: `0x00178d30`, in every one of the reports. In that process
`libhistory` was mapped at `0x0048a000`, so `dtor_idx` should have held
`0x00494508`, inside `libhistory.so.8.2_seg1rw` (`0x00493000`-`0x00495000`).
`0x00178d30` is inside the area the report labels `heap` (`0x00178000`-
`0x00188000`).

So this is not a relocation that failed to apply and not a loader bug: a **heap
pointer was written over another image's `.data`**. Other reports from the same
day show `chunk info corrupted` raised from `malloc_bytes` -- the allocator
catching its own metadata damaged. Both are the same wild write, landing in
different places depending on the allocation pattern, which is why it only shows
up when memory is tight enough to change that pattern. Under 1.5 GB free it
never fired; the reports cluster at 1.29-1.98 GB used of 1.99 GB.

Narrowing it further needs a reproducer under a debugger, and 300 command
substitutions in a loop on an idle machine produce nothing. It is a fault in the
bash/readline/history stack as built for this system, it is upstream's, and per
the standing rule it is recorded here rather than reported.

**What was done instead.** The watchdog now takes one `ps` per pass into a
variable and answers with shell pattern matching, instead of running a
`ps | grep | grep` pipeline per question -- roughly twenty-five forks a pass down
to three (`scripts/watchdog_native_content_shell87.sh`, `take_snapshot` /
`in_snapshot`). That does not fix the bug; it takes most of the exposure away.
Before the change the watchdog died twice in one day; after it, none, and the
report count stopped growing.

The reports themselves are archived in `/boot/home/crash-reports/2026-08-26/`
rather than deleted -- they are the evidence for the paragraph above, and
`debug_server`'s `default_action report` stays on, because it is also what
caught ninja's own segfault the same day.

## Java is packaged for Haiku, and the build needs it once (2026-08-29)

`//mojo/public/js:bindings_lite` runs the closure compiler over Chromium's
JavaScript Mojo bindings, and the closure compiler is a jar. On a machine with
no Java the target fails with `java: command not found` -- which is easy to
dismiss, because nothing content_shell links depends on the .js it produces and
`ninja -k 20` walks straight past it.

Dismissing it was wrong on the facts, though: **OpenJDK is packaged for Haiku
x86_gcc2**, versions 7 through 17, and no build is involved.

    pkgman install --home openjdk11_x86_jre

`--home` matters. It installs into `~/config/packages` and leaves
`/boot/system/packages` untouched, so it cannot repeat the 2026-08-16 system
update that cost a day of package recovery. It pulled in three packages
(the JRE, dejavu, ca_root_certificates_java) and the system set stayed at 279.

Two things then had to be sorted out:

- The binary lands at `~/config/lib/x86/openjdk11/bin/java`, which is not on
  any PATH. The pipeline already searches `~/config/non-packaged/bin`, where
  `python` and `meson` are symlinked, so `java` goes there too.

- Default heap sizing breaks it. OpenJDK derives its heap from total RAM -- on
  this 2 GB box about 510 MB -- and with the build holding memory it refuses to
  start: "Could not reserve enough space for 522240KB object heap". So the entry
  in `non-packaged/bin` is not a symlink but `scripts/java-wrapper`, which caps
  the heap at 192 MB. That is far more than the closure compiler needs for a few
  hundred KB of JavaScript, and it leaves the two cc1plus processes their room.

`java -version` working and the jar reporting `Closure Compiler v20200517` was
not enough evidence, though -- both were run without the flags the real build
passes, and the actual `mojo_bindings_lite.js` edge kept failing with no
visible error (`js_binary.py` swallows stderr on the path this build takes, so
the ninja log showed only `b''`). Two more things had to be fixed, found by
reproducing the exact failing command line from the log:

- `third_party/closure_compiler/compiler.py`'s `_JAR_COMMAND` hardcodes
  `-Xms1024m` ahead of anything this wrapper appends, and the JVM honors the
  *last* `-Xms`/`-Xmx` it sees. Appending `-Xmx192m` after that made the
  initial heap larger than the maximum, which the JVM refuses outright:
  "Initial heap size set to a larger value than the maximum heap size". Fixed
  by having the wrapper strip any `-Xms*`/`-Xmx*`/`-Xss*` the caller passed,
  wherever they appear, rather than trying to out-order them.

- JVM options are only recognised *before* `-jar <file>`; the real call is
  `-jar -Xms1024m -client ... compiler.jar --js ...`, so appending heap flags
  at the end (as the first fix did) handed them to the closure compiler as
  program arguments, which it rejected: `"-Xms32m" is not a valid option`. JVM
  options do not need to sit next to `-jar`, only somewhere before it, so the
  wrapper now prepends its heap flags rather than appending them.

Verified by extracting the full failing command line from
`native-content-shell.log` and running it by hand: exit 0, and
`gen/mojo/public/js/mojo_bindings_lite.js` produced (19,979 bytes). The lesson
worth keeping is that `java -version` and even running the jar directly are
not the same test as running it with the caller's actual argv -- the caller's
own flags were the entire defect both times.

## Deskbar's menu goes `<empty>` when `menu_entries` is missing (2026-09-02)

Not caused by anything in this port -- worth writing down because it looks
alarming and the obvious suspects are all innocent. The whole Deskbar menu,
including its hardcoded About/Restart items, rendered as `<empty>`.

`TBarWindow::MenusBeginning()` (src/apps/deskbar/BarWindow.cpp) resolves
`kDeskbarMenuEntriesFileName`, which is **`menu_entries`**, not `menu`
(DeskbarUtils.cpp:58): first `~/config/settings/deskbar/menu_entries`, else
`/boot/system/data/deskbar/menu_entries`. Whatever it finds goes to
`SetNavDir()`, and `BNavMenu::StartBuildingItemList()` iterates it as a
directory. On this machine the user-side entry was gone, so it fell back to
the system one -- which is a *text file* listing directories to merge. A file
cannot be iterated, the item list came back empty, and nothing was added at
all, hardcoded items included.

Fixed with `ln -s menu ~/config/settings/deskbar/menu_entries`. The user-side
`menu/` also had lost its system entries (3 apps instead of 35, and no Demos,
Desktop applets or Preferences), so it was repopulated from
`/boot/system/data/deskbar/menu` first; backup left at
`menu.backup-before-repopulate`. Both losses are consistent with the unclean
halts of 2026-09-01, which discarded hours of writes under `~/config`.

Checking the data was not enough here: package contents, file attributes, the
Deskbar binary's md5, the MIME database and the registrar were all verified
identical to the original and all innocent. Only reading the Deskbar source
for where the path comes from found it.
