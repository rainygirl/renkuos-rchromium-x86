#!/bin/sh
# R Chromium (x86, Chromium 114). content_shell resolves its resources relative
# to its own path and needs a fontconfig file; the flags are what this port
# requires: software compositing, no GPU handshake. Renderers run in their own
# processes and drop root.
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
low_memory=auto
update_check=on
conf="$HOME/config/settings/rchromium/launcher.conf"
if [ -r "$conf" ]; then
	while IFS='= 	' read -r key value; do
		case $key in
		low_memory) low_memory=$value ;;
		update_check) update_check=$value ;;
		esac
	done < "$conf"
fi
low_memory=${RCH_LOW_MEMORY:-$low_memory}
update_check=${RCH_UPDATE_CHECK:-$update_check}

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
exec "./R Chromium" --data-path="$HOME/config/settings/RChromium" "$@"
