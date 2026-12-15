#!/bin/sh
# R Chromium low-memory warning. The launcher starts this in the background
# just before it hands its process over to the browser; it prints nothing and
# ends when the browser does.
#
# Every RCH_MEMORY_WATCH_INTERVAL seconds (default 20) it reads the free
# memory from `sysinfo -mem` (the first number: what is neither used nor
# reclaimable cache). When that falls below the threshold it posts one
# notification, and it posts another only after free memory has climbed back
# above one and a half times the threshold, so a machine that stays short of
# memory is not flooded with them.
#
# Usage: memory-watch.sh <browser pid> <threshold in MB> [icon file]
#
# Only sh builtins, sysinfo and notify (both in the haiku package) are needed.
# It is switched off with RCH_MEMORY_WARNING=0 or "memory_warning=off" in
# ~/config/settings/rchromium/launcher.conf (the launcher reads both).
#
# This only warns. Chromium itself frees caches when memory runs low and
# unloads background windows when it runs very low (memory_pressure and
# discard_after_min in launcher.conf; BUILDING.md, "Memory pressure and
# discarding"), but it does not tell the user until it unloads a page.

pid=$1 mb=$2 icon=$3
interval=${RCH_MEMORY_WATCH_INTERVAL:-20}
case $pid$mb$interval in ''|*[!0-9]*) exit 0 ;; esac
[ "$mb" -gt 0 ] && [ "$interval" -gt 0 ] || exit 0

armed=1
while sleep "$interval" && kill -0 "$pid" 2>/dev/null; do
	m=$(sysinfo -mem 2>/dev/null) || continue
	# "1824399360 bytes free      (used/max  311869440 / 2136268800)"
	free=${m%%bytes free*}
	free=${free// /}
	max=${m#*used/max}
	max=${max#*/}
	max=${max%%)*}
	max=${max// /}
	case $free$max in ''|*[!0-9]*) continue ;; esac
	free=$((free / 1048576)) max=$((max / 1048576))
	if [ "$free" -lt "$mb" ]; then
		[ $armed = 1 ] || continue
		armed=0
		notify --type important --group "R Chromium" \
			--messageID rchromium-memory ${icon:+--icon "$icon"} \
			--title "Memory is low: $free MB free" \
			"Only $free MB of $max MB is free. Close the R Chromium windows and other applications you are not using." \
			>/dev/null 2>&1
	elif [ "$free" -ge $((mb + mb / 2)) ]; then
		armed=1
	fi
done
exit 0
