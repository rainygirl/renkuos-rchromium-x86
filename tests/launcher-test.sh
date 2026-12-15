#!/bin/sh
# Tests for the launcher's choices (packaging/rchromium.sh), on any POSIX
# machine with bash as sh or bash on PATH: a fake `sysinfo` on PATH reports
# the RAM and CPU of each case, HOME is a scratch directory (for
# launcher.conf), and RCH_DRY_RUN=1 makes the launcher print its reasons and
# switches instead of starting anything.
#
#   sh tests/launcher-test.sh            # all cases; exit status 1 on failure
#   VERBOSE=1 sh tests/launcher-test.sh  # also print each dry run
set -u
here=$(cd "$(dirname "$0")/.." && pwd)
launcher=$here/packaging/rchromium.sh
SH=${LAUNCHER_SH:-bash}
work=$(mktemp -d "${TMPDIR:-/tmp}/rch-launcher-test.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/bin" "$work/home/config/settings/rchromium"

# sysinfo -mem / -cpu in Haiku's format, from FAKE_MEM_BYTES and FAKE_CPU.
# FAKE_MEM_BYTES=none prints nothing (sysinfo missing or broken).
cat > "$work/bin/sysinfo" <<'FAKE'
#!/bin/sh
case $1 in
-mem)
	[ "$FAKE_MEM_BYTES" = none ] && exit 1
	echo "  500000000 bytes free      (used/max  300000000 / $FAKE_MEM_BYTES)"
	echo "                           (cached   100000000)"
	;;
-cpu) echo "$FAKE_CPU" ;;
esac
FAKE
chmod +x "$work/bin/sysinfo"

ATOM='2 Intel Atom™ Z520, revision 106c2 running at 1333MHz'
FAST='8 Intel Core™ i7-8550U, revision 806ea running at 1992MHz'
QUICK='4 AMD Ryzen™ 5 3500U, revision 810f81 running at 2100MHz'
GB1=1040187392    # a 1 GB machine: 992 MB
VAIO=2136268800   # the VAIO P's 2 GB: 2037 MB
GB4=4294967296

pass=0 fail=0
out=
# run <mem bytes> <cpu line> <launcher.conf text> [env assignments...] -- [args...]
run() {
	mem=$1 cpu=$2 conf=$3
	shift 3
	printf '%s\n' "$conf" > "$work/home/config/settings/rchromium/launcher.conf"
	envs=
	while [ $# -gt 0 ] && [ "$1" != -- ]; do envs="$envs $1"; shift; done
	[ $# -gt 0 ] && shift
	# shellcheck disable=SC2086
	out=$(env -i PATH="$work/bin:/usr/bin:/bin" HOME="$work/home" \
		FAKE_MEM_BYTES="$mem" FAKE_CPU="$cpu" RCH_DRY_RUN=1 $envs \
		"$SH" "$launcher" "$@" 2>&1)
	[ -n "${VERBOSE:-}" ] && printf -- '---- %s\n%s\n' "$name" "$out"
	return 0
}
has() { printf '%s\n' "$out" | grep -qxF -- "$1"; }
ok() { pass=$((pass + 1)); }
bad() { fail=$((fail + 1)); printf 'FAIL %s: %s\n%s\n\n' "$name" "$1" "$out"; }
want() { for l do has "$l" && ok || bad "missing: $l"; done; }
wantnot() { for l do has "$l" && bad "unexpected: $l" || ok; done; }

name='1 GB: small'
run $GB1 "$FAST" ''
want '# profile: small (RAM 992 MB, below 1536 MB)' \
	'# low_memory: on (profile small)' '# low_end: on (profile small)' \
	'# memory_saver: on (profile small)' \
	'# memory_pressure: 30,20 (memory saver)' \
	'# discard_after_min: 2 (memory saver)' \
	--enable-low-end-device-mode --renderer-process-limit=1 \
	--disable-smooth-scrolling --force-prefers-reduced-motion \
	--rch-memory-pressure=30,20 --rch-discard=2 \
	--enable-features=NetworkServiceInProcess2 \
	--disable-features=SpareRendererForSitePerProcess,BackForwardCache
wantnot --renderer-process-limit=2

name='VAIO P 2 GB: moderate'
run $VAIO "$ATOM" ''
want '# profile: moderate (RAM 2037 MB, below 2560 MB)' \
	'# low_end: on (CPU: '"$ATOM"')' '# memory_saver: on (profile moderate)' \
	--renderer-process-limit=2 --rch-memory-pressure=30,20 --rch-discard=2 \
	--disable-smooth-scrolling
wantnot --renderer-process-limit=1

name='2 GB, fast CPU: moderate without low-end'
run $VAIO "$QUICK" ''
want '# profile: moderate (RAM 2037 MB, below 2560 MB)' \
	'# low_end: off (CPU: '"$QUICK"')' --renderer-process-limit=2
wantnot --disable-smooth-scrolling

name='4 GB: full'
run $GB4 "$QUICK" ''
want '# profile: full (RAM 4096 MB, 2560 MB or more)' \
	'# low_memory: off (profile full)' '# memory_saver: off (profile full)' \
	'# memory_pressure: 25,12 (default)' '# discard_after_min: 5 (default)' \
	--rch-memory-pressure=25,12 --rch-discard=5
wantnot --enable-low-end-device-mode --enable-features=NetworkServiceInProcess2

name='RAM unknown: full'
run none "$QUICK" ''
want '# profile: full (RAM unknown: sysinfo -mem gave nothing usable)' \
	--rch-discard=5
wantnot --enable-low-end-device-mode

name='1 GB, low_end=off and memory_saver=off in launcher.conf'
run $GB1 "$FAST" 'low_end=off
memory_saver = off   # comment'
want '# low_end: off (low_end=off)' '# memory_saver: off (memory_saver=off)' \
	--rch-memory-pressure=25,12 --rch-discard=5 --renderer-process-limit=1
wantnot --disable-smooth-scrolling

name='1 GB, the environment over launcher.conf'
run $GB1 "$FAST" 'low_memory=off' RCH_LOW_MEMORY=on RCH_LOW_END=0 --
want '# low_memory: on (low_memory=on)' --renderer-process-limit=1
wantnot --disable-smooth-scrolling

name='1 GB, low_memory=off'
run $GB1 "$FAST" 'low_memory=off'
want '# low_memory: off (low_memory=off)' '# low_end: on (profile small)' \
	--rch-discard=2
wantnot --enable-low-end-device-mode --renderer-process-limit=1

name='4 GB, memory_profile=small'
run $GB4 "$QUICK" 'memory_profile=small'
want '# profile: small (memory_profile=small; RAM 4096 MB)' \
	--renderer-process-limit=1 --rch-discard=2

name='4 GB, memory_saver=on'
run $GB4 "$QUICK" '' RCH_MEMORY_SAVER=on --
want '# memory_saver: on (memory_saver=on)' --rch-memory-pressure=30,20 \
	--rch-discard=2
wantnot --enable-low-end-device-mode

name='memory saver with explicit thresholds'
run $GB1 "$FAST" 'memory_pressure=40,25
discard_after_min=off'
want '# memory_pressure: 40,25 (set)' '# discard_after_min: off (set)' \
	--rch-memory-pressure=40,25 --rch-discard=off

name='command-line switches win'
run $GB1 "$FAST" '' -- --renderer-process-limit=3 --rch-discard=7 \
	--disable-low-end-device-mode --enable-features=BackForwardCache \
	https://example.com/
want --renderer-process-limit=3 --rch-discard=7 --disable-low-end-device-mode \
	'# dropped --renderer-process-limit=1: the command line sets --renderer-process-limit' \
	'# dropped --rch-discard=2: the command line sets --rch-discard' \
	'# dropped --enable-low-end-device-mode: the command line sets --enable-low-end-device-mode' \
	--enable-features=NetworkServiceInProcess2,BackForwardCache \
	--disable-features=SpareRendererForSitePerProcess https://example.com/
wantnot --renderer-process-limit=1 --rch-discard=2 --enable-low-end-device-mode
# The user's switches come last, in their order.
[ "$(printf '%s\n' "$out" | tail -n 4 | tr '\n' ' ')" = \
	"--renderer-process-limit=3 --rch-discard=7 --disable-low-end-device-mode https://example.com/ " ] &&
	ok || bad "user switches not last and in order"

name='a URL alone'
run $VAIO "$ATOM" '' -- https://example.com/
[ "$(printf '%s\n' "$out" | tail -n 1)" = https://example.com/ ] && ok ||
	bad "URL not last"

name='launcher.conf.example as it ships changes nothing'
run $GB1 "$FAST" "$(cat "$here/packaging/launcher.conf.example")"
want '# profile: small (RAM 992 MB, below 1536 MB)' \
	'# memory_saver: on (profile small)' --renderer-process-limit=1

name='dry run starts nothing'
# No update check (it would stamp last-update-check), no memory watcher, no
# cache cleaning; the disk cache limit is still worked out.
run $GB1 "$FAST" 'update_check=on
memory_warning=on'
sleep 1
printf '%s\n' "$out" | grep -q '^--disk-cache-size=[0-9]*$' && ok ||
	bad "no --disk-cache-size"
[ ! -e "$work/home/config/settings/rchromium/last-update-check" ] && ok ||
	bad "the update check ran"

echo "$pass passed, $fail failed"
[ "$fail" = 0 ]
