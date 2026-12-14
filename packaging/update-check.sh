#!/bin/sh
# R Chromium update notice. The launcher starts this in the background; it
# never delays the browser and prints nothing.
#
# At most once a day it fetches the package repository's versions.json,
# compares the latest version for this architecture with the installed
# package's, and if the repository has a newer one, posts a notification
# that says how to update. Any error (no network, no fetch tool, not
# installed from a package, unexpected JSON) ends it quietly.
#
# Usage: update-check.sh <a file of the installed package>
#
# The installed version is the package's own: every file a package installs
# carries SYS:PACKAGE ("<name>-<version>-<revision>") and SYS:PACKAGE_FILE
# ("<name>-<version>-<revision>-<arch>.hpkg") attributes.
#
# Only sh builtins, catattr and notify (both in the haiku package) are needed,
# plus one of curl, wget or python3 to fetch; without any of them it does
# nothing. It is switched off with RCH_UPDATE_CHECK=0 or "update_check=off"
# in ~/config/settings/rchromium/launcher.conf (the launcher reads both).

URL=${RCH_VERSIONS_URL:-https://pkgman.rainygirl.com/versions.json}
DIR=${HOME:-/boot/home}/config/settings/rchromium
STAMP=$DIR/last-update-check
file=$1
[ -n "$file" ] || exit 0

now=$(printf '%(%s)T' -1 2>/dev/null) || now=
case $now in ''|*[!0-9]*) now=$(date +%s 2>/dev/null) ;; esac
case $now in ''|*[!0-9]*) exit 0 ;; esac

# Once a day. The stamp is written before fetching, so a machine without a
# network does not try again on every start.
last=0
[ -r "$STAMP" ] && read -r last < "$STAMP"
case $last in ''|*[!0-9]*) last=0 ;; esac
[ $((now - last)) -ge 86400 ] || [ "$now" -lt "$last" ] || exit 0

pkg=$(catattr -d SYS:PACKAGE "$file" 2>/dev/null) || exit 0
pkgfile=$(catattr -d SYS:PACKAGE_FILE "$file" 2>/dev/null)
name=${pkg%%-*}
ver=${pkg#*-}
[ -n "$name" ] && [ "$ver" != "$pkg" ] || exit 0
arch=${pkgfile%.hpkg}
arch=${arch##*-}
case $arch in
arm64|x86_64|x86_gcc2|x86|riscv64) ;;
*) arch=$(getarch 2>/dev/null) || exit 0 ;;
esac

mkdir -p "$DIR" 2>/dev/null
echo "$now" > "$STAMP" 2>/dev/null || exit 0

# Leave the CPU to the browser while it starts (the VAIO P has one core).
sleep "${RCH_UPDATE_CHECK_DELAY:-30}" 2>/dev/null

if command -v curl >/dev/null 2>&1; then
	json=$(curl -fsL --max-time 15 "$URL" 2>/dev/null) || exit 0
elif command -v wget >/dev/null 2>&1; then
	json=$(wget -q -T 15 -t 1 -O - "$URL" 2>/dev/null) || exit 0
elif command -v python3 >/dev/null 2>&1; then
	json=$(python3 -I -c 'import sys, urllib.request
sys.stdout.write(urllib.request.urlopen(sys.argv[1], timeout=15).read().decode())' "$URL" 2>/dev/null) || exit 0
else
	exit 0
fi

# versions.json: {"<arch>":{"<package>":{"date":"...","version":"..."},...},
# "<arch>-<repo>":{...},...}. The architecture's object ends at the first
# "}}" after its key.
case $json in *"\"$arch\":{"*) ;; *) exit 0 ;; esac
s=${json#*"\"$arch\":{"}
s=${s%%"}}"*}
case $s in *"\"$name\":{"*) ;; *) exit 0 ;; esac
s=${s#*"\"$name\":{"}
s=${s%%"}"*}
case $s in *'"version":"'*) ;; *) exit 0 ;; esac
latest=${s#*'"version":"'}
latest=${latest%%'"'*}

# Is version $1 newer than $2? Numeric fields split at "." and "-", so
# 154.0.8036.0-33 > 154.0.8036.0-4. Anything else is not newer.
newer() {
	a=$1 b=$2
	while [ -n "$a$b" ]; do
		x=${a%%[.-]*} y=${b%%[.-]*}
		case $x$y in *[!0-9]*) return 1 ;; esac
		x=${x:-0} y=${y:-0}
		[ "$x" -gt "$y" ] && return 0
		[ "$x" -lt "$y" ] && return 1
		case $a in *[.-]*) a=${a#*[.-]} ;; *) a= ;; esac
		case $b in *[.-]*) b=${b#*[.-]} ;; *) b= ;; esac
	done
	return 1
}
newer "$latest" "$ver" || exit 0

notify --type information --group "R Chromium" --messageID rchromium-update \
	--title "R Chromium $latest is available" --icon "$file" \
	--onClickApp application/x-vnd.RENKU-AppMarket \
	"You have $ver. Update it in R AppMarket, or in Terminal: pkgman update $name" \
	>/dev/null 2>&1
exit 0
