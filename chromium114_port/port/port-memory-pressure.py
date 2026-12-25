#!/usr/bin/env python3
"""Memory pressure on Haiku, and the means to unload a page (Chromium 114).

Chromium 114 on Haiku had no memory pressure monitor:
CreateMemoryPressureMonitor() in browser_main_loop.cc made one only on Apple,
Windows, Fuchsia, Linux and ChromeOS, and CreateDefaultSystemEvaluator() had
no Haiku case, so no MemoryPressureListener ever heard a level. This is the
Chromium 154 port's port-memory-pressure.py (renkuos-rchromium-arm64), with
what 114 needs on top:

- components/memory_pressure/system_memory_pressure_evaluator_haiku.{h,cc}
  (in files/): polls get_system_info() every 5 s and votes MODERATE or
  CRITICAL below a share of RAM (--rch-memory-pressure=<moderate>,<critical>,
  percent; default 25,12; "off" turns it off). Wired into the component's
  BUILD.gn and returned from CreateDefaultSystemEvaluator().
- IS_HAIKU in CreateMemoryPressureMonitor()'s platform list.
- The level reaches the renderers, which hold most of the memory and purge
  Blink's caches and collect V8 garbage on it. In 114 that path is
  Android-only in four places: ChildProcess.OnMemoryPressure in
  child_process.mojom ([EnableIf=is_android]; now a feature content/common's
  mojom target sets for Android and Haiku), its handler in
  child_thread_impl.{h,cc}, and RenderProcessHostImpl::
  NotifyMemoryPressureToRenderer() with its declaration. Android calls that
  from its user-level signal generator; on Haiku a MemoryPressureListener in
  render_process_host_impl.cc forwards every level to every live renderer.
  RenderThreadImpl's Android override (a user-level signal) stays Android's;
  on Haiku ChildThreadImpl hands the level to the renderer's
  MemoryPressureListeners, and in --single-process it does nothing, since the
  browser's listeners have heard it already.
- No madvise() in DiscardableSharedMemory::Purge() or
  ReleaseMemoryIfPossible() on Haiku. The kernel's discard_area_range()
  (vm.cpp) returns early, with the area's cache still locked, for a cache
  that is not private anonymous memory -- which a shared memory mapping never
  is -- so the next munmap() of that range panics: "_mutex_lock(): double
  lock" in wait_if_address_range_is_wired(). The browser purges discardable
  segments on CRITICAL pressure and then unmaps them, so with the evaluator
  above the first critical level would take the whole system into the
  kernel debugger (seen on arm64 with the 154 port).
  ReleaseMemoryIfPossible() makes the same call (behind
  ReleaseDiscardableFreeListPages, off by default) and is skipped too. The
  kernel never discards such pages anyway, so skipping the call loses
  nothing; the memory goes when the segment is unmapped.
- Shell::ReplaceWebContents(), for the shell's discarder
  (files/content/shell/browser/shell_platform_delegate_aura.cc,
  ShellDiscarder). 114 has no in-place WebContents::Discard(): a discard
  swaps in a new WebContents that has the old one's history
  (CopyStateFrom(needs_reload=true)). Like ActivatePortalWebContents() it
  moves the delegate and the window over; unlike it, it also moves the
  Shell's WebContentsObserver and tells the extension code about the new
  tab.

Usage: port-memory-pressure.py <chromium src>. Idempotent: an edit whose new
text is already there is skipped; one whose anchor is gone stops the script.
- PartitionAlloc's page_allocator_internals_posix.h decommits with
  madvise(MADV_FREE) and mprotect(PROT_NONE) instead of mmap(MAP_FIXED),
  which makes the kernel commit 16 MB per resident page behind the hole, and
  discards with MADV_FREE (MADV_DONTNEED does nothing on kernels before
  2026-12-10).
"""
import sys

src = sys.argv[1]

edits = [
    # Emptying part of a V8 reservation. Upstream maps fresh memory over it,
    # which makes Haiku split the area in two. cut_area() takes the size that
    # compute_area_page_commitment() returns in bytes for pages and multiplies
    # it by the page size again: every page in use behind the hole committed
    # 16 MB. One Wikipedia article took 2.8 GB that way, and then allocations
    # failed in every process. MADV_FREE drops the pages at once on Haiku and
    # they read back as zero, with the area left whole.
    ("base/allocator/partition_allocator/page_allocator_internals_posix.h",
     "void DecommitAndZeroSystemPagesInternal(uintptr_t address, size_t length) {\n"
     "  // https://pubs.opengroup.org/onlinepubs/9699919799/functions/mmap.html: \"If\n",
     "void DecommitAndZeroSystemPagesInternal(uintptr_t address, size_t length) {\n"
     "#if defined(__HAIKU__)\n"
     "  // RCH commitment: mapping over the range would split the area, and the\n"
     "  // kernel then commits 16 MB for each page in use behind it.\n"
     "  if (madvise(reinterpret_cast<void*>(address), length, MADV_FREE) == 0 &&\n"
     "      mprotect(reinterpret_cast<void*>(address), length, PROT_NONE) == 0) {\n"
     "    return;\n"
     "  }\n"
     "#endif\n"
     "\n"
     "  // https://pubs.opengroup.org/onlinepubs/9699919799/functions/mmap.html: \"If\n"),

    # MADV_DONTNEED does nothing on Haiku kernels before 2026-12-10, so memory
    # the allocator gave up stayed in use. MADV_FREE frees it on all of them.
    ("base/allocator/partition_allocator/page_allocator_internals_posix.h",
     "  PA_PCHECK(0 == madvise(ptr, length, MADV_DONTNEED));\n"
     "#endif  // BUILDFLAG(IS_APPLE)\n",
     "#if defined(__HAIKU__)  // RCH commitment\n"
     "  PA_PCHECK(0 == madvise(ptr, length, MADV_FREE));\n"
     "#else\n"
     "  PA_PCHECK(0 == madvise(ptr, length, MADV_DONTNEED));\n"
     "#endif\n"
     "#endif  // BUILDFLAG(IS_APPLE)\n"),

    ("components/memory_pressure/BUILD.gn",
     "  if (is_apple) {\n"
     "    sources += [\n"
     "      \"system_memory_pressure_evaluator_mac.cc\",\n",
     "  # RCH memory pressure: Haiku polls get_system_info().\n"
     "  if (is_haiku) {\n"
     "    sources += [\n"
     "      \"system_memory_pressure_evaluator_haiku.cc\",\n"
     "      \"system_memory_pressure_evaluator_haiku.h\",\n"
     "    ]\n"
     "  }\n"
     "\n"
     "  if (is_apple) {\n"
     "    sources += [\n"
     "      \"system_memory_pressure_evaluator_mac.cc\",\n"),

    ("components/memory_pressure/system_memory_pressure_evaluator.cc",
     "#elif BUILDFLAG(IS_WIN)\n"
     "#include \"components/memory_pressure/system_memory_pressure_evaluator_win.h\"\n"
     "#endif\n",
     "#elif BUILDFLAG(IS_WIN)\n"
     "#include \"components/memory_pressure/system_memory_pressure_evaluator_win.h\"\n"
     "#elif BUILDFLAG(IS_HAIKU)  // RCH memory pressure\n"
     "#include \"components/memory_pressure/system_memory_pressure_evaluator_haiku.h\"\n"
     "#endif\n"),

    ("components/memory_pressure/system_memory_pressure_evaluator.cc",
     "  return evaluator;\n"
     "#else\n",
     "  return evaluator;\n"
     "#elif BUILDFLAG(IS_HAIKU)\n"
     "  return memory_pressure::haiku::SystemMemoryPressureEvaluator::\n"
     "      CreateFromCommandLine(monitor->CreateVoter());\n"
     "#else\n"),

    ("content/browser/browser_main_loop.cc",
     "#if BUILDFLAG(IS_APPLE) || BUILDFLAG(IS_WIN) || BUILDFLAG(IS_FUCHSIA) || \\\n"
     "    BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_CHROMEOS)\n"
     "  monitor =\n",
     "// RCH memory pressure: and Haiku.\n"
     "#if BUILDFLAG(IS_APPLE) || BUILDFLAG(IS_WIN) || BUILDFLAG(IS_FUCHSIA) || \\\n"
     "    BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_CHROMEOS) || BUILDFLAG(IS_HAIKU)\n"
     "  monitor =\n"),

    # The renderer side of the message.
    ("content/common/child_process.mojom",
     "  [EnableIf=is_android]\n"
     "  OnMemoryPressure(mojo_base.mojom.MemoryPressureLevel memory_pressure_level);\n",
     "  // RCH memory pressure: Android and Haiku (content/common/BUILD.gn).\n"
     "  [EnableIf=memory_pressure_to_child]\n"
     "  OnMemoryPressure(mojo_base.mojom.MemoryPressureLevel memory_pressure_level);\n"),

    ("content/common/BUILD.gn",
     "  if (is_posix && !is_android) {\n"
     "    enabled_features += [ \"is_non_android_posix\" ]\n"
     "  }\n",
     "  if (is_posix && !is_android) {\n"
     "    enabled_features += [ \"is_non_android_posix\" ]\n"
     "  }\n"
     "  # RCH memory pressure: ChildProcess.OnMemoryPressure.\n"
     "  if (is_android || is_haiku) {\n"
     "    enabled_features += [ \"memory_pressure_to_child\" ]\n"
     "  }\n"),

    ("content/child/child_thread_impl.h",
     "#if BUILDFLAG(IS_ANDROID)\n"
     "  // Received memory pressure signal sent by the browser process.\n",
     "// RCH memory pressure: and Haiku.\n"
     "#if BUILDFLAG(IS_ANDROID) || BUILDFLAG(IS_HAIKU)\n"
     "  // Received memory pressure signal sent by the browser process.\n"),

    ("content/child/child_thread_impl.cc",
     "#if BUILDFLAG(IS_ANDROID)\n"
     "  void OnMemoryPressure(\n",
     "// RCH memory pressure: and Haiku.\n"
     "#if BUILDFLAG(IS_ANDROID) || BUILDFLAG(IS_HAIKU)\n"
     "  void OnMemoryPressure(\n"),

    ("content/child/child_thread_impl.cc",
     "#if BUILDFLAG(IS_ANDROID)\n"
     "void ChildThreadImpl::OnMemoryPressureFromBrowserReceived(\n",
     "// RCH memory pressure: and Haiku.\n"
     "#if BUILDFLAG(IS_ANDROID) || BUILDFLAG(IS_HAIKU)\n"
     "void ChildThreadImpl::OnMemoryPressureFromBrowserReceived(\n"),

    # The browser side: the method that sends it, and a listener to call it.
    ("content/browser/renderer_host/render_process_host_impl.h",
     "#if BUILDFLAG(IS_ANDROID)\n"
     "  // Notifies the renderer process of memory pressure level.\n"
     "  void NotifyMemoryPressureToRenderer(\n"
     "      base::MemoryPressureListener::MemoryPressureLevel level);\n"
     "\n"
     "  uint64_t GetPrivateMemoryFootprint() const {\n",
     "#if BUILDFLAG(IS_ANDROID) || BUILDFLAG(IS_HAIKU)  // RCH memory pressure\n"
     "  // Notifies the renderer process of memory pressure level.\n"
     "  void NotifyMemoryPressureToRenderer(\n"
     "      base::MemoryPressureListener::MemoryPressureLevel level);\n"
     "#endif\n"
     "#if BUILDFLAG(IS_ANDROID)\n"
     "\n"
     "  uint64_t GetPrivateMemoryFootprint() const {\n"),

    ("content/browser/renderer_host/render_process_host_impl.h",
     "#if BUILDFLAG(IS_ANDROID)\n"
     "#include \"base/memory/memory_pressure_listener.h\"\n",
     "#if BUILDFLAG(IS_ANDROID) || BUILDFLAG(IS_HAIKU)  // RCH memory pressure\n"
     "#include \"base/memory/memory_pressure_listener.h\"\n"
     "#endif\n"
     "#if BUILDFLAG(IS_ANDROID)\n"),

    ("content/browser/renderer_host/render_process_host_impl.cc",
     "#if BUILDFLAG(IS_ANDROID)\n"
     "\n"
     "void RenderProcessHostImpl::NotifyMemoryPressureToRenderer(\n"
     "    base::MemoryPressureListener::MemoryPressureLevel level) {\n"
     "  child_process_->OnMemoryPressure(level);\n"
     "}\n",
     "#if BUILDFLAG(IS_ANDROID) || BUILDFLAG(IS_HAIKU)  // RCH memory pressure\n"
     "void RenderProcessHostImpl::NotifyMemoryPressureToRenderer(\n"
     "    base::MemoryPressureListener::MemoryPressureLevel level) {\n"
     "  child_process_->OnMemoryPressure(level);\n"
     "}\n"
     "#endif\n"
     "\n"
     "#if BUILDFLAG(IS_HAIKU)\n"
     "namespace {\n"
     "// RCH memory pressure: every level the browser hears goes on to every\n"
     "// live renderer, as on Android and CastOS in later Chromium.\n"
     "void ForwardMemoryPressureToRenderers(\n"
     "    base::MemoryPressureListener::MemoryPressureLevel level) {\n"
     "  for (RenderProcessHost::iterator it =\n"
     "           RenderProcessHost::AllHostsIterator();\n"
     "       !it.IsAtEnd(); it.Advance()) {\n"
     "    RenderProcessHost* host = it.GetCurrentValue();\n"
     "    if (host == nullptr || !host->IsInitializedAndNotDead())\n"
     "      continue;\n"
     "    static_cast<RenderProcessHostImpl*>(host)\n"
     "        ->NotifyMemoryPressureToRenderer(level);\n"
     "  }\n"
     "}\n"
     "}  // namespace\n"
     "\n"
     "// Called from the constructor, on the UI thread; the listener lives as\n"
     "// long as the process.\n"
     "static void EnsureMemoryPressureForwarding() {\n"
     "  static base::NoDestructor<base::MemoryPressureListener> listener(\n"
     "      FROM_HERE, base::BindRepeating(&ForwardMemoryPressureToRenderers));\n"
     "}\n"
     "#endif\n"
     "\n"
     "#if BUILDFLAG(IS_ANDROID)\n"),

    ("content/browser/renderer_host/render_process_host_impl.cc",
     "RenderProcessHostImpl::RenderProcessHostImpl(\n",
     "#if BUILDFLAG(IS_HAIKU)\n"
     "static void EnsureMemoryPressureForwarding();  // RCH memory pressure\n"
     "#endif\n"
     "\n"
     "RenderProcessHostImpl::RenderProcessHostImpl(\n"),

    ("content/browser/renderer_host/render_process_host_impl.cc",
     "  widget_helper_ = new RenderWidgetHelper();\n"
     "\n"
     "  ChildProcessSecurityPolicyImpl::GetInstance()->Add(GetID(), browser_context);\n",
     "  widget_helper_ = new RenderWidgetHelper();\n"
     "#if BUILDFLAG(IS_HAIKU)\n"
     "  EnsureMemoryPressureForwarding();  // RCH memory pressure\n"
     "#endif\n"
     "\n"
     "  ChildProcessSecurityPolicyImpl::GetInstance()->Add(GetID(), browser_context);\n"),

    # No madvise() on a shared mapping on Haiku: see the docstring.
    ("base/memory/discardable_shared_memory.cc",
     "// The next section will release as much resource as can be done\n"
     "// from the purging process, until the client process notices the\n"
     "// purge and releases its own references.\n"
     "// Note: this memory will not be accessed again.  The segment will be\n"
     "// freed asynchronously at a later time, so just do the best\n"
     "// immediately.\n"
     "#if BUILDFLAG(IS_POSIX) && !BUILDFLAG(IS_NACL)\n",
     "// The next section will release as much resource as can be done\n"
     "// from the purging process, until the client process notices the\n"
     "// purge and releases its own references.\n"
     "// Note: this memory will not be accessed again.  The segment will be\n"
     "// freed asynchronously at a later time, so just do the best\n"
     "// immediately.\n"
     "// RCH memory pressure: not on Haiku, whose kernel leaves the cache of a\n"
     "// shared mapping locked after MADV_FREE, so that the segment's munmap()\n"
     "// then panics (port-memory-pressure.py).\n"
     "#if BUILDFLAG(IS_HAIKU)\n"
     "#elif BUILDFLAG(IS_POSIX) && !BUILDFLAG(IS_NACL)\n"),

    ("base/memory/discardable_shared_memory.cc",
     "void DiscardableSharedMemory::ReleaseMemoryIfPossible(size_t offset,\n"
     "                                                      size_t length) {\n"
     "#if BUILDFLAG(IS_POSIX) && !BUILDFLAG(IS_NACL)\n",
     "void DiscardableSharedMemory::ReleaseMemoryIfPossible(size_t offset,\n"
     "                                                      size_t length) {\n"
     "// RCH memory pressure: not on Haiku either (see Purge()).\n"
     "#if BUILDFLAG(IS_HAIKU)\n"
     "  (void)offset;\n"
     "  (void)length;\n"
     "#elif BUILDFLAG(IS_POSIX) && !BUILDFLAG(IS_NACL)\n"),

    # Shell::ReplaceWebContents() for the discarder.
    ("content/shell/browser/shell.h",
     "  std::unique_ptr<WebContents> ActivatePortalWebContents(\n",
     "#if BUILDFLAG(IS_HAIKU)\n"
     "  // RCH memory pressure: puts `new_contents` in this window in place of\n"
     "  // the current WebContents and returns that one. For the shell's\n"
     "  // discarder (shell_platform_delegate_aura.cc), which unloads a page by\n"
     "  // swapping in a copy of its history that has not been loaded.\n"
     "  std::unique_ptr<WebContents> ReplaceWebContents(\n"
     "      std::unique_ptr<WebContents> new_contents);\n"
     "#endif\n"
     "  std::unique_ptr<WebContents> ActivatePortalWebContents(\n"),

    ("content/shell/browser/shell.cc",
     "std::unique_ptr<WebContents> Shell::ActivatePortalWebContents(\n",
     "#if BUILDFLAG(IS_HAIKU)\n"
     "// RCH memory pressure: see shell.h.\n"
     "std::unique_ptr<WebContents> Shell::ReplaceWebContents(\n"
     "    std::unique_ptr<WebContents> new_contents) {\n"
     "  new_contents->SetDelegate(this);\n"
     "  web_contents_->SetDelegate(nullptr);\n"
     "  std::swap(web_contents_, new_contents);\n"
     "  Observe(web_contents_.get());\n"
     "  haiku_extensions::WebContentsCreated(web_contents_.get());\n"
     "  g_platform->SetContents(this);\n"
     "  g_platform->SetAddressBarURL(this, web_contents_->GetVisibleURL());\n"
     "  UpdateNavigationControls(false);\n"
     "  return new_contents;\n"
     "}\n"
     "#endif\n"
     "\n"
     "std::unique_ptr<WebContents> Shell::ActivatePortalWebContents(\n"),
]

for rel, old, new in edits:
    path = "%s/%s" % (src, rel)
    s = open(path).read()
    if new in s:
        print("  %s: already applied" % rel)
        continue
    n = s.count(old)
    if n != 1:
        print("  %s: PATTERN NOT FOUND (%r found %d times)" % (rel, old[:60], n))
        sys.exit(1)
    open(path, "w").write(s.replace(old, new, 1))
    print("  %s: patched" % rel)
