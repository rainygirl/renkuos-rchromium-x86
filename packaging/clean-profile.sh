#!/bin/sh
# R Chromium's profile caches: emptied on request (`rchromium --clean-profile`)
# and kept to a size by the launcher before the browser starts. The launcher
# installs this next to itself.
#
# Usage:
#   clean-profile.sh <profile dir>
#       Deletes the profile's caches and says how much space that freed.
#   clean-profile.sh --if-over <MB> <profile dir>
#       Deletes only the caches the disk cache limit covers (the HTTP cache,
#       the code cache and the GPU shader caches), and only if together they
#       take more than <MB>. Prints nothing. The launcher runs this.
#
# Only caches: Cache, Code Cache, GPUCache, GrShaderCache, ShaderCache, the
# Dawn caches, and with a full clean also Service Worker/CacheStorage,
# Service Worker/ScriptCache and blob_storage, in the profile and in the
# extension storage partitions (Storage/ext/*/def). Cookies, history,
# bookmarks, passwords, site storage (Local Storage, IndexedDB), extensions
# and settings are never touched. Chromium writes these while it runs, so
# nothing is deleted while any R Chromium process (an installed web app's
# included) is running: Haiku's ps cuts command lines at 64 characters, too
# short to tell which profile a browser has open.
#
# Exit status: 0 done (or nothing to do), 1 usage, 2 R Chromium is running.

limit=
if [ "$1" = --if-over ]; then
	limit=$2
	shift 2
	case $limit in ''|*[!0-9]*) echo "clean-profile.sh: --if-over wants MB" >&2; exit 1 ;; esac
fi
dir=$1
if [ -z "$dir" ] || [ $# -ne 1 ]; then
	echo "usage: clean-profile.sh [--if-over <MB>] <profile dir>" >&2
	exit 1
fi
if [ ! -d "$dir" ]; then
	[ -n "$limit" ] || echo "No profile at $dir: nothing to clean."
	exit 0
fi

# The browser and its renderers. The launcher scripts run as "/bin/sh
# <script>" and do not match; the browser after their exec does.
running() {
	ps -o Team 2>/dev/null | grep -E '^[^ ]*(R Chromium|content_shell)( |$)' |
		head -1
}

capped='Cache|Code Cache|GPUCache|GrShaderCache|ShaderCache|DawnCache|DawnGraphiteCache|DawnWebGPUCache|GraphiteDawnCache'
full="$capped|Service Worker/CacheStorage|Service Worker/ScriptCache|blob_storage"
[ -n "$limit" ] && names=$capped || names=$full

# Every cache directory present, one per line, relative to $dir.
list() {
	(
		cd "$dir" || exit 0
		for base in . Storage/ext/*/def; do
			[ -d "$base" ] || continue
			echo "$names" | tr '|' '\n' | while IFS= read -r n; do
				[ -d "$base/$n" ] || continue
				[ "$base" = . ] && echo "$n" || echo "$base/$n"
			done
		done
	)
}

kb() {
	k=$(du -sk "$dir/$1" 2>/dev/null | cut -f1)
	echo "${k:-0}"
}

size() {
	[ "$1" -lt 1024 ] && echo "$1 KB" || echo "$((($1 + 512) / 1024)) MB"
}

dirs=$(list)
if [ -z "$dirs" ]; then
	[ -n "$limit" ] || echo "No caches in $dir: nothing to clean."
	exit 0
fi

total=0
report=
IFS='
'
for d in $dirs; do
	k=$(kb "$d")
	total=$((total + k))
	report="$report  $d: $(size "$k")
"
done
unset IFS

if [ -n "$limit" ] && [ "$total" -le $((limit * 1024)) ]; then
	exit 0
fi

r=$(running)
if [ -n "$r" ]; then
	if [ -z "$limit" ]; then
		echo "R Chromium is running ($r)." >&2
		echo "Close every R Chromium window, and any installed web app, then try again." >&2
	fi
	exit 2
fi

IFS='
'
for d in $dirs; do
	rm -rf "$dir/$d"
done
unset IFS

if [ -z "$limit" ]; then
	echo "Cleaned the caches in $dir:"
	printf '%s' "$report"
	echo "Freed $(size "$total"). Cookies, history, bookmarks, site data and settings are untouched."
fi
exit 0
