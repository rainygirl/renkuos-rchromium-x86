#!/bin/sh
# R Chromium (x86, Chromium 114). content_shell resolves its resources relative
# to its own path and needs a fontconfig file; the flags are what this port
# requires: software compositing, no GPU handshake. Renderers run in their own
# processes and drop root. update-check.sh, memory-watch.sh and
# clean-profile.sh and default-browser.sh go next to it.
#
#   rchromium [Chromium switches] [URL or file...]
#   rchromium --clean-profile [profile dir]   empty the profile's caches
#   rchromium --default-browser [on|off|status|ask]
#                                  R Chromium as the default web browser
#                                  (default-browser.sh; never on by itself)
self="$(readlink -f "$0" 2>/dev/null || echo "$0")"
# A file named relative to where this was started: made absolute before the
# cd below, for the browser and for a running one alike.
start_dir=$PWD
for a in "$@"; do
	shift
	case $a in
	-*|/*|*:*) ;;
	*) [ -e "$start_dir/$a" ] && a=$start_dir/$a ;;
	esac
	set -- "$@" "$a"
done
cd "$(dirname "$self")" || exit 1
FONTCONFIG_FILE="$PWD/rchromium-fonts.conf"
export FONTCONFIG_FILE
# 256 descriptors is what a Haiku shell hands down and it is a low ceiling for
# a browser: every shared memory region here costs two, and a page that fetches
# a hundred ES modules at once wants a few hundred.
ulimit -n 8192 2>/dev/null

# Settings: ~/config/settings/rchromium/launcher.conf, "key=value" lines,
# overridden by the environment (launcher.conf.example, next to this file,
# lists them all with comments).
#   memory_profile=auto|small|moderate|full
#                              RCH_MEMORY_PROFILE     (default auto: from the
#                              RAM, below 1536 MB small, below 2560 MB
#                              moderate, otherwise full)
#   low_memory=auto|on|off     RCH_LOW_MEMORY    (default auto: on for the
#                              small and moderate profiles)
#   low_end=auto|on|off        RCH_LOW_END       (default auto: on for the
#                              small profile, an Atom or a slow CPU)
#   memory_saver=auto|on|off   RCH_MEMORY_SAVER  (default auto: on for the
#                              small and moderate profiles)
#   single_process=on|off      RCH_SINGLE_PROCESS     (default off)
#   update_check=on|off        RCH_UPDATE_CHECK  (default on)
#   memory_warning=on|off      RCH_MEMORY_WARNING     (default on)
#   memory_warning_mb=<MB>     RCH_MEMORY_WARNING_MB  (default 256)
#   memory_pressure=<moderate>,<critical>|off
#                              RCH_MEMORY_PRESSURE    (default 25,12, or 30,20
#                              with memory_saver: percent of RAM free below
#                              which Chromium frees memory)
#   discard_after_min=<min>|off
#                              RCH_DISCARD_AFTER_MIN  (default 5, or 2 with
#                              memory_saver)
#   disk_cache_mb=auto|off|<MB>
#                              RCH_DISK_CACHE_MB      (default auto)
# RCH_DRY_RUN=1 prints the profile, the reasons for each choice and the
# switches, and exits without starting anything.
memory_profile=auto
low_memory=auto
low_end=auto
memory_saver=auto
single_process=off
update_check=on
memory_warning=on
memory_warning_mb=256
# Empty: the default, which depends on memory_saver.
memory_pressure=
discard_after_min=
disk_cache_mb=auto
conf="$HOME/config/settings/rchromium/launcher.conf"
if [ -r "$conf" ]; then
	while IFS='= 	' read -r key value _; do
		case $key in
		memory_profile) memory_profile=$value ;;
		low_memory) low_memory=$value ;;
		low_end) low_end=$value ;;
		memory_saver) memory_saver=$value ;;
		single_process) single_process=$value ;;
		update_check) update_check=$value ;;
		memory_warning) memory_warning=$value ;;
		memory_warning_mb) memory_warning_mb=$value ;;
		memory_pressure) memory_pressure=$value ;;
		discard_after_min) discard_after_min=$value ;;
		disk_cache_mb) disk_cache_mb=$value ;;
		esac
	done < "$conf"
fi
memory_profile=${RCH_MEMORY_PROFILE:-$memory_profile}
low_memory=${RCH_LOW_MEMORY:-$low_memory}
low_end=${RCH_LOW_END:-$low_end}
memory_saver=${RCH_MEMORY_SAVER:-$memory_saver}
single_process=${RCH_SINGLE_PROCESS:-$single_process}
update_check=${RCH_UPDATE_CHECK:-$update_check}
memory_warning=${RCH_MEMORY_WARNING:-$memory_warning}
memory_warning_mb=${RCH_MEMORY_WARNING_MB:-$memory_warning_mb}
memory_pressure=${RCH_MEMORY_PRESSURE:-$memory_pressure}
discard_after_min=${RCH_DISCARD_AFTER_MIN:-$discard_after_min}
disk_cache_mb=${RCH_DISK_CACHE_MB:-$disk_cache_mb}
dry_run=${RCH_DRY_RUN:-}
# Why each choice was made, for RCH_DRY_RUN.
why=
note() { why="$why# $*
"; }

# The profile (--data-path, below).
profile=$HOME/config/settings/RChromium

# rchromium --clean-profile [dir]: delete the profile's caches, only while
# R Chromium is not running, and say how much that freed (clean-profile.sh).
if [ "$1" = --clean-profile ]; then
	[ $# -le 2 ] || { echo "usage: rchromium --clean-profile [profile dir]" >&2; exit 1; }
	exec sh ./clean-profile.sh "${2:-$profile}"
fi

# rchromium --default-browser [on|off|status|ask]: make R Chromium the
# preferred application of web links and HTML files, or give them back
# (default-browser.sh; the browser's menu has "Default browser..." for it).
if [ "$1" = --default-browser ]; then
	[ $# -le 2 ] || { echo "usage: rchromium --default-browser [on|off|status|ask]" >&2; exit 2; }
	exec sh ./default-browser.sh "${2:-ask}"
fi

# Links and files from other applications. As the default browser R Chromium
# is started with each link anyone opens; when the browser runs already, the
# addresses and files go to it instead, each in a new window, and nothing
# else starts. Its team is this launcher's (the exec at the end), written
# down in the profile below. It answers the message; an older browser that
# does not is left alone and a new one starts, as before.
team_file=$profile/RChromium.team
# running_browser TEAM: that team is a registered R Chromium browser
running_browser() {
	roster 2>/dev/null | {
		while read -r id rest; do
			[ "$id" = "$1" ] || continue
			case $rest in
			*"(application/x-vnd.rchromium-native)") exit 0 ;;
			esac
		done
		exit 1
	}
}
# forward TEAM ARG...: hand the ARGs that are not switches to the browser as
# B_ARGV_RECEIVED, the message Haiku sends an application it is to open
# something with; 0 if it answered that it opened them
forward() {
	t=$1; shift
	n=1
	for a in "$@"; do
		shift
		case $a in -*) continue ;; esac
		n=$((n + 1))
		set -- "$@" and "argv=\"$a\""
	done
	[ $n -gt 1 ] || return 1
	case $(hey "$t" _ARG with "argc=int32($n)" and "argv=\"$self\"" "$@" \
		and "cwd=\"$start_dir\"" 2>/dev/null) in
	*rchromium:opened*) return 0 ;;
	esac
	return 1
}
[ -n "$dry_run" ] ||
for a in "$@"; do
	case $a in -*) continue ;; esac
	[ -r "$team_file" ] && read -r team < "$team_file" &&
		case $team in ''|*[!0-9]*) false ;; esac || break
	# Started a moment ago: give it time to come up (up to 30 s on a slow
	# machine), as long as that team lives.
	i=0
	while ! running_browser "$team" && kill -0 "$team" 2>/dev/null &&
		[ $i -lt 60 ]; do
		sleep 0.5; i=$((i + 1))
	done
	running_browser "$team" && forward "$team" "$@" && exit 0
	break
done

# The switches from here on are the user's; the launcher's go before them.
user_argc=$#

# Started by the roster with something to open (`open`, a link in another
# application, R oca), this team was registered as an application before it
# ran, and owns the looper port the roster made for it. The exec below
# deletes that port, and the browser's BApplication would take the dead port
# over and get no message at all, links from other applications included
# (Haiku's libbe; the RenkuOS arm64 image carries a fix, the x86 ones do
# not). So start again as a team of our own, which no one registered, and
# leave this one.
if [ -z "$dry_run" ] && [ -z "$RCH_RELAUNCHED" ] && listport $$ 2>/dev/null | grep -q rAppLooperPort; then
	RCH_RELAUNCHED=1 "$self" "$@" </dev/null &
	exit 0
fi
unset RCH_RELAUNCHED

# A newer package in the repository? Checked in the background, at most once
# a day, and silent on any error (see update-check.sh). Not on a dry run.
[ -n "$dry_run" ] && update_check=off
case $update_check in
off|0|no|false) ;;
*) [ -r ./update-check.sh ] &&
	(sh ./update-check.sh "$self" </dev/null >/dev/null 2>&1 &) ;;
esac

# The memory profile, from the RAM `sysinfo -mem` reports (its "max"; the
# VAIO P's 2 GB shows as 2037 MB, a 1 GB machine as a little under 1024):
#   small     below 1536 MB: low-memory mode with one renderer process,
#             low-end mode and memory saver
#   moderate  below 2560 MB: low-memory mode with two renderer processes and
#             memory saver
#   full      2560 MB or more, or RAM unknown: Chromium's defaults
# memory_profile=small|moderate|full picks one by hand. low_memory, low_end
# and memory_saver set to on or off override what the profile would choose,
# and switches on the command line override the launcher's (below).
ram_mb=
mem=$(sysinfo -mem 2>/dev/null)
mem=${mem#*used/max}
mem=${mem#*/}
mem=${mem%%)*}
mem=${mem// /}
case $mem in
''|*[!0-9]*) ;;
*) ram_mb=$((mem / 1048576)) ;;
esac
case $memory_profile in
small|moderate|full)
	note "profile: $memory_profile (memory_profile=$memory_profile${ram_mb:+; RAM $ram_mb MB})" ;;
*)
	if [ -z "$ram_mb" ]; then
		memory_profile=full
		note "profile: full (RAM unknown: sysinfo -mem gave nothing usable)"
	elif [ "$ram_mb" -lt 1536 ]; then
		memory_profile=small
		note "profile: small (RAM $ram_mb MB, below 1536 MB)"
	elif [ "$ram_mb" -lt 2560 ]; then
		memory_profile=moderate
		note "profile: moderate (RAM $ram_mb MB, below 2560 MB)"
	else
		memory_profile=full
		note "profile: full (RAM $ram_mb MB, 2560 MB or more)"
	fi
	;;
esac

# Low-memory mode (README.md, "Low-memory mode"). The flags exist in Chromium
# 114: low-end device mode (smaller caches and tile memory, V8 optimised for
# size, and a V8 heap sized for 512 MB of RAM: 128 MB old generation per
# renderer), no site isolation so cross-site frames share their page's
# renderer, at most two renderer processes (one in the small profile), the
# network service inside the browser process, no spare renderer and no
# back-forward cache.
case $low_memory in
on|1|yes|true) low_memory=1; note "low_memory: on (low_memory=on)" ;;
off|0|no|false) low_memory=0; note "low_memory: off (low_memory=off)" ;;
*)
	if [ "$memory_profile" = full ]; then
		low_memory=0
		note "low_memory: off (profile full)"
	else
		low_memory=1
		note "low_memory: on (profile $memory_profile)"
	fi
	;;
esac
# Chromium keeps only the last --enable-features and the last
# --disable-features it is given, so the launcher collects its features here
# and merges them with the command line's below instead of passing its own
# lists, which a user's list would otherwise replace (or be replaced by).
enable_features=
disable_features=
set -- --ozone-platform=haiku --disable-gpu --in-process-gpu \
	--disable-gpu-compositing "$@"
if [ "$low_memory" = 1 ]; then
	# One renderer process on a small machine: every renderer costs its own
	# copy of V8, Blink and their caches (tens of MB each on Haiku), at the
	# price of a page that crashes taking the others with it.
	renderers=2
	[ "$memory_profile" = small ] && renderers=1
	set -- --enable-low-end-device-mode --disable-site-isolation-trials \
		--renderer-process-limit=$renderers "$@"
	enable_features=NetworkServiceInProcess2
	disable_features=SpareRendererForSitePerProcess,BackForwardCache
fi

# Low-end mode, on its own in the small memory profile, on an Atom, or on a
# machine with at most two logical CPUs below 2 GHz (the VAIO P: an Atom Z520 at 1.33 GHz, one core
# with Hyper-Threading). It saves CPU time, not memory (README.md, "Low-end
# mode"): no smooth-scrolling animation (each wheel step jumps instead of
# drawing a dozen frames), and pages are told the user prefers reduced motion
# (prefers-reduced-motion: reduce), which many sites answer by switching off
# their CSS animations, carousels and parallax effects.
case $low_end in
on|1|yes|true) low_end=1; note "low_end: on (low_end=on)" ;;
off|0|no|false) low_end=0; note "low_end: off (low_end=off)" ;;
*)
	# "2 Intel Atom™ Z520, revision 106c2 running at 1333MHz"
	cpu=$(sysinfo -cpu 2>/dev/null | head -n 1)
	ncpu=${cpu%% *}
	mhz=${cpu##*running at }
	mhz=${mhz%%MHz*}
	low_end=0
	if [ "$memory_profile" = small ]; then
		low_end=1
		note "low_end: on (profile small)"
	else
		case $cpu in
		*Atom*) low_end=1 ;;
		*)
			case $ncpu$mhz in
			''|*[!0-9]*) ;;
			*) [ "$ncpu" -le 2 ] && [ "$mhz" -lt 2000 ] && low_end=1 ;;
			esac
			;;
		esac
		if [ "$low_end" = 1 ]; then
			note "low_end: on (CPU: $cpu)"
		else
			note "low_end: off (CPU: ${cpu:-unknown})"
		fi
	fi
	;;
esac
if [ "$low_end" = 1 ]; then
	set -- --disable-smooth-scrolling --force-prefers-reduced-motion "$@"
fi

# Everything in one process: on the Atom's one real core this measured 21%
# more animation frames than separate browser and renderer processes (README.md,
# "Low-end mode"), but a renderer crash then takes every window down with it,
# so it stays off unless asked for.
case $single_process in
on|1|yes|true) set -- --single-process "$@" ;;
esac
# A notification when free memory falls below memory_warning_mb, from a
# watcher that follows this process -- the browser, after the exec below --
# and ends with it (see memory-watch.sh). Chromium itself tells nobody when it
# frees memory, so this is the warning the user sees. Not on a dry run.
[ -n "$dry_run" ] && memory_warning=off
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
	[ -z "$dry_run" ] && [ -r ./clean-profile.sh ] &&
		sh ./clean-profile.sh --if-over $((disk_cache_mb * 2)) "$profile" \
			</dev/null >/dev/null 2>&1
	set -- --disk-cache-size=$((disk_cache_mb * 1048576)) "$@"
fi
# Memory pressure: Chromium frees caches below the first share of free RAM
# and, below the second, unloads the window not used for the longest that
# has been in the background for discard_after_min minutes (README.md,
# "Low memory"). The same switches as the Chromium 154 port.
#
# Memory saver: Chrome's memory saver (HighEfficiencyMode in 114, the
# performance_tuning.high_efficiency_mode prefs in Local State) is a policy
# in chrome/browser/performance_manager; content_shell, which this browser
# is, runs the performance manager with no policies, and nothing in it reads
# those prefs, so the launcher does not touch the profile. It uses the port's own discarder
# instead: with memory saver on, Chromium frees caches from 30 % of RAM free
# and unloads windows idle for 2 minutes from 20 % (instead of 25 %, 12 % and
# 5 minutes). memory_pressure and discard_after_min, when set, win.
case $memory_saver in
on|1|yes|true) memory_saver=1; note "memory_saver: on (memory_saver=on)" ;;
off|0|no|false) memory_saver=0; note "memory_saver: off (memory_saver=off)" ;;
*)
	if [ "$memory_profile" = full ]; then
		memory_saver=0
		note "memory_saver: off (profile full)"
	else
		memory_saver=1
		note "memory_saver: on (profile $memory_profile)"
	fi
	;;
esac
if [ -n "$memory_pressure" ]; then
	note "memory_pressure: $memory_pressure (set)"
elif [ "$memory_saver" = 1 ]; then
	memory_pressure=30,20
	note "memory_pressure: $memory_pressure (memory saver)"
else
	memory_pressure=25,12
	note "memory_pressure: $memory_pressure (default)"
fi
if [ -n "$discard_after_min" ]; then
	note "discard_after_min: $discard_after_min (set)"
elif [ "$memory_saver" = 1 ]; then
	discard_after_min=2
	note "discard_after_min: $discard_after_min (memory saver)"
else
	discard_after_min=5
	note "discard_after_min: $discard_after_min (default)"
fi
case $memory_pressure in
off|0|no|false) set -- --rch-memory-pressure=off "$@" ;;
*) set -- --rch-memory-pressure="$memory_pressure" "$@" ;;
esac
case $discard_after_min in
off|no|false) set -- --rch-discard=off "$@" ;;
*) set -- --rch-discard="$discard_after_min" "$@" ;;
esac

# Merge the launcher's feature lists with the command line's. A feature the
# command line names in either list is dropped from the launcher's lists, so
# --enable-features=BackForwardCache does turn the back-forward cache on.
without() { # without <comma list> <comma list of names to drop>
	out=
	old_ifs=$IFS
	IFS=,
	for f in $1; do
		keep=1
		for g in $2; do
			[ "${f%%[:<]*}" = "${g%%[:<]*}" ] && keep=0
		done
		[ $keep = 1 ] && [ -n "$f" ] && out=${out:+$out,}$f
	done
	IFS=$old_ifs
	echo "$out"
}
# A switch the command line gives is dropped from the launcher's, so the
# dry run shows the value that counts (Chromium would take the last one
# anyway); --disable-low-end-device-mode drops --enable-low-end-device-mode,
# which Chromium would otherwise let win.
launcher_argc=$(($# - user_argc))
user_switches=' '
i=0
for arg do
	i=$((i + 1))
	[ "$i" -gt "$launcher_argc" ] || continue
	case $arg in
	--?*) user_switches="$user_switches${arg%%=*} " ;;
	esac
done
case $user_switches in
*' --disable-low-end-device-mode '*)
	user_switches="$user_switches--enable-low-end-device-mode " ;;
esac
user_enable=
user_disable=
n=$#
i=0
while [ "$i" -lt "$n" ]; do
	arg=$1
	shift
	i=$((i + 1))
	case $arg in
	--enable-features=*) user_enable=${user_enable:+$user_enable,}${arg#*=}; continue ;;
	--disable-features=*) user_disable=${user_disable:+$user_disable,}${arg#*=}; continue ;;
	esac
	if [ "$i" -le "$launcher_argc" ]; then
		case $user_switches in
		*" ${arg%%=*} "*)
			note "dropped $arg: the command line sets ${arg%%=*}"
			continue
			;;
		esac
	fi
	set -- "$@" "$arg"
done
user_both=$user_enable,$user_disable
enable_features=$(without "$enable_features" "$user_both")
disable_features=$(without "$disable_features" "$user_both")
enable_features=$enable_features${enable_features:+${user_enable:+,}}$user_enable
disable_features=$disable_features${disable_features:+${user_disable:+,}}$user_disable
[ -n "$disable_features" ] && set -- --disable-features="$disable_features" "$@"
[ -n "$enable_features" ] && set -- --enable-features="$enable_features" "$@"
# RCH_DRY_RUN=1 prints why ("# " lines) and the switches, one a line,
# instead of starting.
if [ -n "$dry_run" ]; then
	printf '%s' "$why"
	printf '%s\n' "$@"
	exit 0
fi
# This launcher's team becomes the browser's (see team_file above), unless
# another browser of this profile runs already (started with switches only):
# links keep going to that one.
team=
[ -r "$team_file" ] && read -r team < "$team_file"
case $team in
''|*[!0-9]*) team= ;;
esac
if [ -z "$team" ] || ! running_browser "$team"; then
	mkdir -p "$profile" 2>/dev/null && echo $$ > "$team_file" 2>/dev/null
fi
exec "./R Chromium" --data-path="$profile" "$@"
