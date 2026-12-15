#!/bin/sh
# R Chromium (x86, Chromium 114). content_shell resolves its resources relative
# to its own path and needs a fontconfig file; the flags are what this port
# requires: software compositing, no GPU handshake. Renderers run in their own
# processes and drop root. update-check.sh, memory-watch.sh and
# clean-profile.sh go next to it.
#
#   rchromium [Chromium switches] [URL]
#   rchromium --clean-profile [profile dir]   empty the profile's caches
self="$(readlink -f "$0" 2>/dev/null || echo "$0")"
cd "$(dirname "$self")" || exit 1
FONTCONFIG_FILE="$PWD/rchromium-fonts.conf"
export FONTCONFIG_FILE
# 256 descriptors is what a Haiku shell hands down and it is a low ceiling for
# a browser: every shared memory region here costs two, and a page that fetches
# a hundred ES modules at once wants a few hundred.
ulimit -n 8192 2>/dev/null

# Settings: ~/config/settings/rchromium/launcher.conf, "key=value" lines,
# overridden by the environment.
#   low_memory=auto|on|off     RCH_LOW_MEMORY    (default auto)
#   update_check=on|off        RCH_UPDATE_CHECK  (default on)
#   memory_warning=on|off      RCH_MEMORY_WARNING     (default on)
#   memory_warning_mb=<MB>     RCH_MEMORY_WARNING_MB  (default 256)
#   memory_pressure=<moderate>,<critical>|off
#                              RCH_MEMORY_PRESSURE    (default 25,12: percent
#                              of RAM free below which Chromium frees memory)
#   discard_after_min=<min>|off
#                              RCH_DISCARD_AFTER_MIN  (default 5)
#   disk_cache_mb=auto|off|<MB>
#                              RCH_DISK_CACHE_MB      (default auto)
low_memory=auto
update_check=on
memory_warning=on
memory_warning_mb=256
memory_pressure=25,12
discard_after_min=5
disk_cache_mb=auto
conf="$HOME/config/settings/rchromium/launcher.conf"
if [ -r "$conf" ]; then
	while IFS='= 	' read -r key value _; do
		case $key in
		low_memory) low_memory=$value ;;
		update_check) update_check=$value ;;
		memory_warning) memory_warning=$value ;;
		memory_warning_mb) memory_warning_mb=$value ;;
		memory_pressure) memory_pressure=$value ;;
		discard_after_min) discard_after_min=$value ;;
		disk_cache_mb) disk_cache_mb=$value ;;
		esac
	done < "$conf"
fi
low_memory=${RCH_LOW_MEMORY:-$low_memory}
update_check=${RCH_UPDATE_CHECK:-$update_check}
memory_warning=${RCH_MEMORY_WARNING:-$memory_warning}
memory_warning_mb=${RCH_MEMORY_WARNING_MB:-$memory_warning_mb}
memory_pressure=${RCH_MEMORY_PRESSURE:-$memory_pressure}
discard_after_min=${RCH_DISCARD_AFTER_MIN:-$discard_after_min}
disk_cache_mb=${RCH_DISK_CACHE_MB:-$disk_cache_mb}

# The profile (--data-path, below).
profile=$HOME/config/settings/RChromium

# rchromium --clean-profile [dir]: delete the profile's caches, only while
# R Chromium is not running, and say how much that freed (clean-profile.sh).
if [ "$1" = --clean-profile ]; then
	[ $# -le 2 ] || { echo "usage: rchromium --clean-profile [profile dir]" >&2; exit 1; }
	exec sh ./clean-profile.sh "${2:-$profile}"
fi

# A newer package in the repository? Checked in the background, at most once
# a day, and silent on any error (see update-check.sh).
case $update_check in
off|0|no|false) ;;
*) [ -r ./update-check.sh ] &&
	(sh ./update-check.sh "$self" </dev/null >/dev/null 2>&1 &) ;;
esac

# Low-memory mode, on its own on machines with less than 2.5 GB (the VAIO P
# has 2 GB). The flags exist in Chromium 114 (see README.md, "Low-memory
# mode"): low-end device mode (smaller caches and tile memory, V8 optimised
# for size), no site isolation so cross-site frames share their page's
# renderer, at most two renderer processes, the network service inside the
# browser process, no spare renderer and no back-forward cache.
case $low_memory in
on|1|yes|true) low_memory=1 ;;
off|0|no|false) low_memory=0 ;;
*)
	mem=$(sysinfo -mem 2>/dev/null)
	mem=${mem#*used/max}
	mem=${mem#*/}
	mem=${mem%%)*}
	mem=${mem// /}
	case $mem in
	''|*[!0-9]*) low_memory=0 ;;
	*) [ "$mem" -lt 2684354560 ] && low_memory=1 || low_memory=0 ;;
	esac
	;;
esac
set -- --ozone-platform=haiku --disable-gpu --in-process-gpu \
	--disable-gpu-compositing "$@"
if [ "$low_memory" = 1 ]; then
	set -- --enable-low-end-device-mode --disable-site-isolation-trials \
		--renderer-process-limit=2 \
		--enable-features=NetworkServiceInProcess2 \
		--disable-features=SpareRendererForSitePerProcess,BackForwardCache \
		"$@"
fi

# The Atom Z520 is one real core (2-way HT, not two cores): separate
# renderer/utility processes buy little genuine parallelism here and cost
# real IPC/context-switch overhead on every message. RCH_SINGLE_PROCESS=1
# runs everything in one process instead -- faster on this hardware for the
# common one-site-at-a-time case, at the cost of crash isolation between
# tabs (a renderer crash takes the whole browser down instead of just that
# tab). Off by default to keep that isolation; set the env var to opt in.
if [ "${RCH_SINGLE_PROCESS:-0}" = "1" ]; then
	set -- --single-process "$@"
fi
# A notification when free memory falls below memory_warning_mb, from a
# watcher that follows this process -- the browser, after the exec below --
# and ends with it (see memory-watch.sh). Chromium itself tells nobody when it
# frees memory, so this is the warning the user sees.
case $memory_warning in
off|0|no|false) ;;
*) [ -r ./memory-watch.sh ] &&
	(sh ./memory-watch.sh $$ "$memory_warning_mb" "$self" \
		</dev/null >/dev/null 2>&1 &) ;;
esac

# Disk use: auto is 64 MB when the profile's volume has less than 4 GB free
# and 256 MB otherwise. Chromium 114 in content_shell does not read
# --disk-cache-size (Chrome does, in chrome/), so the launcher keeps the HTTP
# cache, the code cache and the GPU caches in bounds itself: when together
# they have grown past twice the limit they are emptied before the browser
# starts. The switch is passed for a build that reads it.
case $disk_cache_mb in
off|0|no|false) disk_cache_mb= ;;
''|*[!0-9]*)
	d=$profile
	while [ ! -d "$d" ] && [ "$d" != / ]; do d=$(dirname "$d"); done
	free=$(stat -f -c '%a %S' "$d" 2>/dev/null)
	case $free in
	*[0-9]' '[0-9]*) free=$((${free% *} * ${free#* } / 1048576)) ;;
	*) free=0 ;;
	esac
	[ "$free" -lt 4096 ] && disk_cache_mb=64 || disk_cache_mb=256
	;;
esac
if [ -n "$disk_cache_mb" ]; then
	# --disk-cache-size is an int of bytes.
	[ "$disk_cache_mb" -gt 2047 ] && disk_cache_mb=2047
	[ -r ./clean-profile.sh ] &&
		sh ./clean-profile.sh --if-over $((disk_cache_mb * 2)) "$profile" \
			</dev/null >/dev/null 2>&1
	set -- --disk-cache-size=$((disk_cache_mb * 1048576)) "$@"
fi
# Memory pressure: Chromium frees caches below the first share of free RAM
# and, below the second, unloads the window not used for the longest that
# has been in the background for discard_after_min minutes (README.md,
# "Low memory"). The same switches as the Chromium 154 port.
case $memory_pressure in
off|0|no|false) set -- --rch-memory-pressure=off "$@" ;;
*) set -- --rch-memory-pressure="$memory_pressure" "$@" ;;
esac
case $discard_after_min in
off|no|false) set -- --rch-discard=off "$@" ;;
*) set -- --rch-discard="$discard_after_min" "$@" ;;
esac
exec "./R Chromium" --data-path="$profile" "$@"
