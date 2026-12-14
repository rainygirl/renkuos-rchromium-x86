# Chromium 87 runtime: thread stacks, V8, the poll spin, typing, fonts, and the BFD link

Moved verbatim from AGENTS.md on 2026-12-14. Runtime bugs of the 87 build, 2026-09-20 to 2026-09-22.

## Non-main threads get a 256 kB stack, and V8 runs off it (fixed 2026-09-20)

x.com killed the renderer. The Haiku crash report said it plainly:

	thread 508: Chrome_InProcRendererThread
		state: Exception (Segment violation)
		0x33454b1  Builtins_IncHandler + 0x11
			Frame memory: Unavailable (Bad address)
		0x3273740  Builtins_InterpreterEntryTrampoline + 0xc0
		...         (several hundred more of the same frame)

-- a JavaScript call chain deep enough to run off the stack, with the frame
below the fault already unmapped.

Haiku gives the main thread 64 MB (`USER_MAIN_THREAD_STACK_SIZE`) and every
other thread 256 kB (`USER_STACK_SIZE`). V8 sets its own stack limit from
`--stack-size`, about 1 MB by default, so its guard never fires on a 256 kB
stack. `platform_thread_haiku.cc` returned 0 from
`GetDefaultThreadStackSize()`, meaning "keep the platform default"; patch
0090 returns 4 MB instead -- 4 rather than the 8 MB of the 64-bit ports
because this is a 32-bit machine with 2 GB of RAM and content_shell runs ~40
threads. Haiku commits stack pages on demand, so this costs address space,
not memory. The arm64 port had the identical hole.

After the fix the interpreter no longer overflows, but x.com still stops: the
process now halts in `VizCompositorThread`, which is the same thread that the
13:50 crash report from before any of these changes named. That one is
untouched and still open.

**Linking needs `util_linux_x86_devel`** for `libuuid`, and on this 2 GB
machine `ld` gets killed by the low-memory handler (`signal 21 [Kill
Thread]`) partway through. `-Wl,--no-keep-memory -Wl,--reduce-memory-overheads`
with `-Wl,-O0` completes; plain `-Wl,-O2` with `--no-keep-memory` fails
differently, with `.text is too large`.

## After the stack fix: V8's builtin code reads as zeros (2026-09-20, it was the link)

With the 256 kB stack fixed (patch 0090), x.com no longer overflows the
interpreter stack -- and stops somewhere else instead. Run content_shell with
`--disable-in-process-stack-traces` so Chromium's own handler does not call
`_exit()` first and Haiku's debug_server writes a real report; that is what
produced both this and the stack-overflow finding.

The faulting thread is `Chrome_InProcRendererThread`, and the report says:

	0x78767418	0x330e620	Builtins_JSEntry + 0
		Disassembly:
			Builtins_JSEntry:
			0x0330e620:             0000  addb %al, (%eax) <--

`Builtins_JSEntry` is **all zeros**. V8's embedded builtin code is not there,
and the first instruction executed out of that page is a zero word. An
earlier run without the debugger died as `SEGV_ACCERR` -- a mapped page whose
permissions refused the access -- which fits the same picture from the other
side.

**RESOLVED the same day: it was a bad link, not V8 and not a mapping.** The
zeros are in the file on disk. `nm-x86` puts `Builtins_JSEntry` at vaddr
`0x01d77620`; the text segment loads at vaddr 0, so that is also its file
offset, and `dd` reads 64 zero bytes there straight out of the binary. No
process, no mapping, no V8 involved.

A page scan of the whole first PT_LOAD found 142 zero pages in four
page-aligned runs:

	file 0x00780000   7 pages   .text
	file 0x01d75000  59 pages   .text  (V8's embedded blob; JSEntry is here)
	file 0x06f6a000  67 pages   .rodata
	file 0x07065000   9 pages   .rodata

The Sep 15 binary kept as `/boot/home/content_shell.last-good` has no run
longer than two pages, so this is damage, not layout. Page-aligned runs of
zeros in a file `ld` reported no error writing are a lost writeback, not a
linker decision -- the same machine, the same low-memory link flags, and a
failure mode one step worse than the stale-bytes corruption that
`verify_embedded_blob.py` was written for in the first place.

The lesson is about the gate, not about the linker: `verify_embedded_blob.py`
compares V8's 1 MB blob and nothing else, so it would have caught the 59-page
run and missed the other three. `scripts/scan_zero_pages.py` rejects any whole
zero page in `.text` and any run of four in `.rodata`, and
`linkretry-verified.sh` now runs both gates. **A link done outside that script
is not trustworthy on this machine** -- the Sep 20 00:15 link was, and cost a
day of reading a corrupt binary as a V8 defect.

Relinking through the script (2026-09-20 11:45) produced a binary that passes
both gates -- the blob came out corrupt again and was repaired from
`embedded.o`, which is routine here. With that binary x.com gets all the way
to layout, and the next stop was a second, unrelated omission:
`/boot/home/rchromium-fonts.conf` was not on the machine, so the bundled
fontconfig loaded no configuration, `FontFallbackIterator` ran out of fallback
fonts on the first text it shaped, and `font_cache.cc(472) Check failed: false`
aborted the renderer. `cp assets/rchromium-fonts.conf /boot/home/` -- it is in
`install.sh` and in every README's troubleshooting section, and this machine
had lost it.

With both fixed, **`https://x.com/i/flow/login` renders**: the X logo, "See
what's happening", the phone/Google/Apple buttons with their icons, and the
email field, laid out and shaped correctly at 800x600. The process stays up.
Remaining noise in the log, none of it fatal: `remote_font_face_source.cc(356)`
and `computed_style.cc(1683)` `NOTREACHED()` (web fonts are not loading, so the
page falls back to system fonts), and `No net_fetcher` for AIA/OCSP/CRL.

Two notes for whoever reads a report like the one above. `Builtins_JSEntry` at
`0x330e620` was inside `content_shell_seg0rx` (`0x01597000`-`0x09a85000`) in
the same report's area list, which already said it was the executable's own
file-backed text and not a V8 `CodeRange` mmap; checking that first would have
skipped the whole detour. And the crashing thread varying between runs
(`Chrome_InProcRendererThread`, `VizCompositorThread`, `NetworkService`) was
read as evidence of a bad shared mapping when it is equally what four
scattered holes in the binary look like.

## Half the machine goes to a poll() spin on dead descriptors (2026-09-20)

Symptom, reported from the chair: on x.com, typing a character into a text
field leaves the browser frozen for more than a minute. Measured with an
injected keystroke (see the section below) it did not arrive at all inside 86
seconds.

`top` says why in one line:

	THID   TOTAL    USER   KERNEL  %CPU  THREAD NAME
	 518  4974.43  340.00 4633.00  49.7  NetworkService

Those are milliseconds in a five-second window on a two-CPU machine: one whole
logical CPU, 89% of it in the kernel. `profile -a -k` puts the time in poll()'s
own machinery -- `select_fd`, `deselect_fd`, `create_sem_etc`,
`delete_sem_internal`, `socket_request_notification` -- which is expensive here
because Haiku builds and tears down a semaphore and a select entry per
descriptor per call.

`strace -i -e poll <thread>` names the cause: **203 of 232 poll() calls come
back POLLNVAL** on five descriptors that have been closed while still
registered. Later, with more of the page loaded, 8357 calls in six seconds on
six descriptors, fd 0 among them -- the same descriptor the 2026-09-15
`close(0)` bug closed underneath the browser. Something on Haiku closes
descriptors this process still owns.

libevent's poll backend has no case for POLLNVAL: `poll_dispatch()` maps only
POLLHUP and POLLERR onto EV_READ/EV_WRITE, and a slot nothing is watching has
no `r_ev` or `w_ev` to dispatch to anyway. So it does nothing and calls poll()
again, which returns immediately, forever. `about:blank` never triggers it; it
takes x.com's connection churn. Patch
`0091-stop-libevent-spinning-on-dead-descriptors-on-haiku.patch`.

**Haiku's poll() ORs POLLERR|POLLHUP|POLLNVAL into the caller's `events`
field.** Every slot therefore has a non-zero `events` after the first call, and
"is anything still registered on this descriptor?" has to be asked as "is
POLLIN or POLLOUT set?". The first attempt at the patch tested `events != 0`,
which is always true, and changed nothing -- the measurement afterwards looked
exactly like no patch at all.

## Typing into web pages: three layers, found one at a time (2026-09-21)

"Typing into x.com freezes for a minute" turned out to be three separate
faults stacked on each other. Each one had to be fixed before the next was
visible, and each was measured rather than guessed.

**1. The machine was half gone.** The POLLNVAL spin above. Fixed first because
nothing else can be measured on a machine with one CPU in a kernel loop.

**2. Keys never reached Blink at all.** With the spin gone, a test page said:

	activeElement = i          <- Blink's own focus was right
	NO KEY YET                 <- and no keydown ever arrived

`SetContents` in `shell_platform_delegate_aura.cc` never focused the web
contents. Upstream's aura delegate is the web-test one, where focus comes from
the test runner; every configuration with a real window goes through
`shell_platform_delegate_views`, which this port does not build. Clicking the
page hid it, because `RenderWidgetHostViewEventHandler` calls
`SetKeyboardFocus()` on mouse-down -- so this was invisible to anyone using a
mouse, and total for anyone typing. The arm64 port hit exactly this on
2026-09-19 and its fix ports over: focus the contents from `SetContents`, and
retry on later turns of the loop, because `RenderWidgetHostViewAura::Focus()`
does nothing until the view has a focus client and its window can take focus,
and neither is settled while `SetContents` is still running. Chromium 87's
`WebContents` has no `GetWeakPtr()`, so the liveness check across the retries
is `Shell::windows()`.

**3. The character never got inserted.** After (2), the page saw
`KEYDOWN keyCode=73 key=i` and `document.hasFocus()=true` -- and three
`KEYPRESS charCode=105` for one keystroke, with the field still empty.

`InputMethodMinimal::DispatchKeyEvent()` already calls
`GetTextInputClient()->InsertChar()` from the keystroke event when
`event->GetCharacter()` is non-zero. Posting a second, character event on top
of it is not redundant, it is wrong: three char events reached Blink and
nothing was typed. One event per key.

That event needs a DomKey, and **only when the keymap produced a character**.
Filling in a DomCode and DomKey for every key -- deriving them from the key
code, including for keys with no character -- stopped keydown reaching the
page at all, a worse state than before the change. `haiku_beapi_views.cc` now
sets both from the character and leaves them `NONE` otherwise, which is the
shape the arm64 port uses.

Two process notes, both learned the hard way here. The first attempt changed
the keystroke event and added a character event in one edit, so when keydown
disappeared there was no way to tell which half did it; splitting them took a
whole build cycle to recover. And a `fprintf` in `DispatchKey` printing the
type, key code, DomCode and character settled in one run what three rounds of
reading the code had not: the BView receives every key correctly, so
everything above is downstream of it.

### Where it stands, and the two things still wrong (2026-09-22)

Measured with injected keystrokes and a page that mirrors what it receives
into a `<p>`, because nothing in an editable element is painted (see below):

	keydowns=5 last=o
	ce mirror: [hello] len=5        <- contenteditable took the text
	value mirror: [] len=0          <- the same keys into an <input>

**The keyboard road is open.** input_server -> app_server -> BView ->
`DispatchKey` -> ozone -> the input method -> Blink -> inserted text. An
`fprintf` in `DispatchKey` confirms the view gets every key with the right
code and character.

**Two defects remain, and neither is about keys.**

*Text form controls do not take typed text.* `<input>` and `<textarea>` see
the keydowns and the keypresses, and their value stays empty, while a
`contenteditable` div on the same page takes them. `execCommand("insertText")`
does reach an `<input>` -- it returned true and the value changed -- so the
editing machinery works and it is the keypress default action that does not
land there. `window.getSelection()` after `i.focus()` reports its anchor as
BODY rather than anything inside the control.

*Nothing in an editable element is painted.* The `contenteditable` div holds
"hello" and renders as an empty box. An `<input>` with its value set from
JavaScript renders empty too, and measures 622x14 -- 14 pixels tall for a 22px
font with 5px of padding, with or without an explicit font-family. Ordinary
`<p>` text on the same page paints correctly. Worth trying against the font
fallback gap above: `getComputedStyle` says the default form-control font is
Arial, which this machine does not have and `GetLastResortFallbackFont()`
cannot resolve.

## Every font family lookup fails, and that is why form controls collapse (FIXED 2026-09-22)

This is the one open fault behind "typed text does not show up". It is not a
keyboard problem and not a form-control problem; it is that
`FontCache::GetFontPlatformData()` returns null for **every** family name.

Measured by instrumenting `font_cache.cc` and `font_cache_skia.cc`:

	GetFontPlatformData family=Helvetica      size=20 result=NULL
	GetFontPlatformData family=Arial          size=20 result=NULL
	GetFontPlatformData family=sans-serif     size=20 result=NULL
	GetFontPlatformData family=Sans           size=20 result=NULL
	GetFontPlatformData family=Noto Sans      size=20 result=NULL
	GetFontPlatformData family=DejaVu Sans    size=20 result=NULL
	GetFontPlatformData family=Inter          size=22 result=NULL

The chain from there is short and fully confirmed: no family resolves ->
`FontFallbackList` has no primary font -> `ComputedStyle::GetFontHeight()`
takes its `NOTREACHED()` and returns a zero `FontHeight` -> every line box has
height zero -> an `<input>` is padding and border around a zero-height inner
editor (`294x14` for a 22px font with 5px padding; `294x44` if a
`line-height:30px` is named, which is what proves the font-derived height is
what is missing).

Why the page is not blank anyway: exactly one `SimpleFontData` is built for a
whole page, at the body size, family **Inter** -- and there is no Inter file in
any of the configured font directories, so it does not come through fontconfig
at all. Body text paints from that one font, and `<p>` elements look correctly
spaced because their margins space them, not their line boxes.

What has been ruled out, each by measurement rather than argument:

- *Not the last-resort list.* Patch 0092 adds families Haiku has; they are
  tried (see Noto Sans and DejaVu Sans above) and return null like the rest.
- *Not fontconfig aliases.* Twenty substitution rules, including strong
  `binding="same"` edits for Arial, Helvetica, Times and Courier, changed
  nothing.
- *Not missing or unreadable fonts.* `/boot/system/data/fonts/ttfonts` holds
  100 files, mode `-r--r--r--`, and the process runs as uid 0. Parsing the
  name table of `NotoSans-Regular.ttf` gives family "Noto Sans" exactly.
- *Not an unscanned fontconfig.* Pointed at a fresh `<cachedir>`, fontconfig
  writes a 125 kB cache for that directory on the first run, so it does scan
  and does find the fonts.
- *Not `font_manager_`.* It is null on this port, so `CreateTypeface()` goes
  to `SkTypeface_Factory::FromFamilyNameAndFontStyle()`, and that is what
  returns null. (Note for whoever edits `CreateTypeface`: when `font_manager_`
  *is* set, upstream returns its answer even when that answer is null, without
  falling through to the legacy path. Not the cause here, but a trap.)
- *Not font metrics.* Where a font does resolve the metrics are right:
  `size=20 rawAsc=-19.375 rawDesc=4.82422 -> ascent=19 descent=5 fam=Inter`.

### The probe was silent, and the silence was the answer (2026-09-22)

The paragraph this replaces said the failure was inside
`SkFontConfigInterfaceDirect::matchFamilyName()` and that a probe would split
it into "an empty `FcFontSort`" or "a rejecting `MatchFont`". The probe finally
linked and printed **neither**, in a run where `font_cache_skia.cc`'s own
`LOG(ERROR)` lines came out fine, so the logging works and the function is
simply never called. fontconfig is not involved at all.

`skia::CreateDefaultSkFontMgr()` builds its `SkFontMgr` from
`SkFontConfigInterface::RefGlobal()`, and on this platform that global is not
the direct implementation. `RendererBlinkPlatformImpl`'s constructor
(`content/renderer/renderer_blink_platform_impl.cc:172`) sets it, under a guard
this port already widened to include Haiku:

	#if defined(OS_LINUX) || defined(OS_CHROMEOS) || defined(OS_HAIKU)
	  RenderThreadImpl::current()->BindHostReceiver(
	      font_service.InitWithNewPipeAndPassReceiver());
	  font_loader_ = sk_make_sp<font_service::FontLoader>(...);
	  SkFontConfigInterface::SetGlobal(font_loader_);
	#endif

So every family lookup is a mojo call to the font service. And the browser
side of that pipe is not connected -- by this port's own decision, thirteen
lines above the bind in
`content/browser/renderer_host/render_process_host_impl.cc:1330`:

	// Haiku is excluded deliberately, for now. ConnectToFontService()
	// constructs a FontServiceApp, which brings up the bundled fontconfig,
	// and that crashes on this platform inside FcFreeTypeLangSet():
	// FcCharSetSubtractCount() faults partway through iterating the charset
	// built from a font file...

	#if defined(OS_LINUX) || defined(OS_CHROMEOS)
	  if (auto font_receiver = receiver.As<font_service::mojom::FontService>())

**That is the whole fault.** The renderer asks for a `FontService`, the
browser declines to bind it, `FontLoader` fails every call, `SkFontMgr` has
nothing to answer with, every family resolves to null, `GetFontHeight()` takes
its `NOTREACHED()`, every line box is zero-height and an `<input>` collapses to
padding around nothing. The note calling it "a real loss" was right about the
cost and wrong about where to look next: none of the fontconfig work above --
the aliases, the cache directory, the last-resort list, the Skia probe -- could
ever have mattered, because none of that code runs.

The exclusion lives in patch
`0079-guard-font-service-and-discardable-memory-on-haiku.patch`, which also
carries an unrelated and still-wanted guard on
`DiscardableSharedMemoryManager::Get()` returning null. Only the font half is
in question.

And the crash it names does not reproduce. `/boot/home/fctest2` is the
standalone harness built on 2026-09-11 from Chromium's own `libfontconfig.a`
plus its freetype, harfbuzz, libxml, ICU, zlib, libpng and brotli objects,
entering fontconfig by the same `FcInit()` chain the crash backtrace showed.
Run today against the current `rchromium-fonts.conf`:

	fontconfig version: 21391
	FcInit OK
	system font set: 116 fonts
	fonts carrying a langset: 116 of 116
	done

116 of 116 fonts get a langset -- which is `FcFreeTypeLangSet`, the frame the
comment blames -- and nothing faults. That is consistent with what
`docs/browser-ui-plan.md` recorded under "fontconfig was never the problem" on
2026-09-11, and with the fact that `/boot/home/rchromium-fonts.conf` exists at
all: the minimal config was written precisely because pointing the bundled
fontconfig at Haiku's own `/boot/system/settings/fonts/fonts.conf` crashes in
`FcCharSetSubtractCount`. The exclusion looks like a decision taken before
that config existed and never revisited.

So the measurement to make is simply to restore the bind and see.

### Restored, and that was the whole fault (2026-09-22)

Patch 0079's font half is gone; its `DiscardableSharedMemoryManager` guard
stays. With the receiver bound, on `file:///boot/home/typetest.html`:

	[RCH] binding FontService receiver
	legacy typeface for "Noto Sans"  -> ok
	legacy typeface for "sans-serif" -> ok
	legacy typeface for "monospace"  -> ok
	legacy typeface for "Arial"      -> NULL

	input=[hello] textarea=[] ce=[contenteditable] active=i
	input box 414x40

and on `fonttest.html`, four paragraphs in four families measuring
`784x26 | 784x30 | 784x30 | 784x30` with the `<input>` at `353x40`. Arial,
Helvetica, Times and Courier still come back null, which is correct -- Haiku
has none of them, and `MatchFont()` refusing a substitute is what sends Blink
on to the next family in the CSS list. The probe shows it working:

	fc sort  family=monospace   set=0xb205950 n=116
	fc match family=monospace   postcfg=Noto Sans Mono  match=0xb3ad660
	fc match family=Courier New postcfg=Courier New     match=(nil)

`computed_style.cc`'s `NOTREACHED()` fires **zero** times where it fired
eleven on the same page an hour earlier. No crash in `FcCharSetSubtractCount`
or anywhere else.

**Both of the "two things still wrong" above are fixed by this one change**,
and neither was what it looked like. Text form controls took no typed text
because their inner editor had zero height, not because the keypress default
action was going astray; nothing painted in an editable element for the same
reason.

On the real page, `https://x.com/i/flow/login`: the login card renders
completely -- the X mark, the heading, the three provider buttons with their
Google and Apple glyphs, the disabled Continue button, the terms text -- and
`rainygirl` typed into "Email or username" appears in the field with its
caret, with the floating label animating up the way it does anywhere else. No
crash over a ninety-second load.

Keep `fctest2`: it turns a font hypothesis from a forty-minute
rebuild-and-link into three seconds. And keep the shape of this mistake in
mind. Two days went into fontconfig, Skia and the input method because the
symptom was "typing does not work"; the probe that settled it did so by
printing **nothing**, which was only readable as an answer because another
probe in the same run printed something. An instrument that can only say yes
cannot tell silence from absence.

One thing found while reading for it, worth fixing on its own account:
`third_party/fontconfig/include/config.h` is a Linux x86-64 configure result
and says `SIZEOF_VOID_P 8`, `ALIGNOF_VOID_P 8`, `ALIGNOF_DOUBLE 8` in a
32-bit build. `fcarch.h` turns that into `FC_ARCHITECTURE "le64"`, which is
why this port's cache files are named `...-le64.cache-7` -- a 32-bit process
claiming a 64-bit architecture tag. `src/src/fcarch.c`, whose entire contents
are static assertions that would catch this
(`0x08 + 2*SIZEOF_VOID_P == sizeof (FcCharSet)`), is not in Chromium's source
list, so nothing checks it. It is consistent with itself as long as only this
build writes that directory, so it is not obviously the crash -- but a
fontconfig that is wrong about its own pointer size is not a good place to
start looking for corrupt `FcCharSet` internals.

Two notes on method, both learned expensively here. Instrument with
`LOG(ERROR)`, not `fprintf`: a raw `fprintf` from Blink does not reach the
same stream as the `[RCH]` prints, which all come from the browser-side ozone
code, and reading "no output" as "the function is never called" cost two build
cycles. And read every return path in a function before putting a probe at the
bottom of it -- `CreateTypeface()` returns early in a branch that was never
read, so a probe on its last line printed nothing and was misread the same way.

## x.com crashed half the time, and the link was why (fixed 2026-09-22)

With the fonts fixed, ten runs of `https://x.com/i/flow/login` on the
installed binary (`scripts/xrun.sh`, 70 s each, keystrokes injected at the
end):

	..X...XXXX    5 of 10 crashed

Every crash is `Received signal 11 SEGV_MAPERR 000000000000` and, in all
three that were symbolised, the same stack:

	#3   icu_67::(anonymous namespace)::appendResult(...)
	#4   icu_67::(anonymous namespace)::toLower(...)
	#5   ustrcase_internalToLower_67
	#7   u_strToLower_67
	#8   v8::internal::LocaleConvertCase(Isolate*, Handle<String>, bool, const char*)
	#10  v8::internal::Runtime_StringToLowerCaseIntl
	#12  Builtins_StringToLowerCaseIntl
	#13  Builtins_StringPrototypeToLowerCaseIntl
	#14-32  Builtins_InterpreterEntryTrampoline x19, with ArrayReduce among them
	#33  Builtins_PromiseFulfillReactionJob
	#34  Builtins_RunMicrotasks
	#40  blink::V8ScriptRunner::CallFunction
	#47  blink::XMLHttpRequestProgressEventThrottle::DispatchReadyStateChangeEvent
	#49  blink::XMLHttpRequest::EndLoading
	#55  blink::ResourceLoader::DidFinishLoading

So: a page script calls `String.prototype.toLowerCase()` while handling an
XHR completion, and ICU faults on a null pointer. It is on
`Chrome_InProcRendererThread`, not the main thread.

Why it looks intermittent: V8 only reaches `LocaleConvertCase` for a string
that is **not** all one-byte (`Intl::ConvertToLower` has a fast path for
ASCII), so whether it happens depends on what bytes the site sent this time.
That is also why no local page has reproduced it yet.

Ruled out so far:

- *Not one bad character.* `assets/diagnostics/lowertest.html` walks
  U+0080..U+FFFF one code point at a time through `toLowerCase()`,
  `toUpperCase()` and a padded string, reporting the last one that returned.
  It reaches `ALL DONE last ok U+FFFF` with no crash.

- *Not an astral character, a lone surrogate or a long string.*
  `lowertest2.html` walks U+10000..U+10FFFF with `String.fromCodePoint`, every
  lone surrogate U+D800..U+DFFF, and strings of 64 to 20,000 units built from
  characters whose case mapping changes length (U+0130, U+1E9E, U+FB00, sigma,
  sharp-S, an emoji) -- including 299, 300 and 301 units, which is where
  `ustrcase_mapWithOverlap` switches from its 300-unit stack buffer to
  `uprv_malloc`. All clean. The first walk had missed all of this because
  `String.fromCharCode` stops at U+FFFF.
- *Not the stack.* Patch 0090 fixed a crash with exactly this shape --
  hundreds of stacked `InterpreterEntryTrampoline` frames running off Haiku's
  256 kB non-main thread stack -- by returning 4 MB from
  `GetDefaultThreadStackSize()`. Interleaved, ten runs each
  (`scripts/xarm.sh`):

	baseline   XXXXX.X..X   7 of 10
	stack-256  XXXXX.XX.X   8 of 10

  Identical, down to which runs survived, which says the two arms saw the same
  page rather than the same flag. And `scripts/stacksize.c` confirms Haiku
  honours `pthread_attr_setstacksize`: a 4 MB request reads back as 4 MB,
  where the default reads back as 262,144.

### It was the binary, not the code (2026-09-22)

The probe went in -- `LocaleConvertCase` printing `src`, `src_length`,
`dest`, `dest_length`, the pass number and whether the flat content is
one-byte, before and after each `u_strToLower` -- and then BFD ld refused to
link it eight times running. So lld was tried instead (`pkgman install
llvm19_x86_lld`), and that changed the answer rather than the tooling.

lld links this binary on the first attempt, peaking at 1.05 GB where BFD peaks
at 1.9 GB, and **the V8 embedded blob comes out correct**. Every BFD link of
this target corrupts it -- 804,412 of 1,085,056 bytes wrong on one measured
the same afternoon -- and `repair_embedded_blob.py` exists to patch it back
afterwards. That repair has always been believed sufficient, because the two
gates pass after it. It is not: the gates catch a wrong blob and whole zero
pages, and nothing else.

Ten runs of x.com per binary, same page, same day:

	BFD, blob repaired, 188 MB     ..X...XXXX   7 of 10 crashed
	lld, 235 MB                    .....X....   1 of 10 (and that one was OOM)
	lld + --icf=all, 219 MB        ..........   0 of 10

and the final binary, with every probe taken back out, another five at 130 s
each: `.....` -- fifteen consecutive runs without a crash. The last of them
shows the login card complete with `rainygirl` in "Email or username", caret
in place and **Continue enabled**, which is the form itself confirming the
value arrived rather than a screenshot of pixels.

So the ICU stack was real and the input was innocent. `appendResult` faulted
because something in the image was wrong, not because `toLowerCase()` was
handed anything a local page could not produce -- which is exactly why the BMP
walk, the astral walk, the lone surrogates and the 20,000-unit strings all
came back clean.

The 235 MB run's single crash is worth keeping separate: it was `signal 6`,
not `signal 11`, from `WTF::Partitions::HandleOutOfMemory` under
`TextCodecUTF8::Decode` decoding a script. Genuine memory exhaustion on a 2 GB
machine, and the reason `--icf=all` and `-z noseparate-code` are on the lld
line: 235 MB down to 219 MB is 16 MB this machine does not have to spare.

Two defects had to be fixed before lld would link at all, and both are real:

- `-z notext`, because ffmpeg's hand-written x86 assembly takes `R_386_32`
  relocations against `ff_h264_cabac_tables`. BFD accepts them silently in a
  non-PIE executable; lld refuses by default. Haiku's loader handles text
  relocations.
- Patch 0093, because `DriveMetricsProvider::HasSeekPenalty()` has been
  undefined on this port since `drive_metrics_provider_linux.cc` was excluded
  with nothing put in its place. `--gc-sections` was hiding it: BFD discards
  the referencing section before it resolves anything, lld resolves first.

**Use lld.** `RCHROMIUM_LLD=1` in `scripts/lowmem-toolchain/g++-x86`. It is
faster, it fits, it does not need `--no-keep-memory`, and it does not need the
blob repair. `linkretry-verified.sh` and its ladder remain for a machine
without the package, and the two gates stay on principle -- but the thing they
were built to survive has a solution now.
