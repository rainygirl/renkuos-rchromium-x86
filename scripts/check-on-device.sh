#!/bin/sh
#
# Check the installed R Chromium on a real Haiku x86_gcc2 machine, over ssh:
#
#   1. chrome.cookies: an MV3 extension (check-on-device/cookieext) calls
#      get/getAll/set/remove/getAllCookieStores and watches onChanged, then
#      opens a page with the results in its URL; they are compared with what
#      Chrome returns.
#   2. Input method location reply (the Hanja candidate list under the
#      text): imeprobe, compiled on the machine with its native g++, plays a
#      Korean input method at a focused textarea and prints where the browser
#      says the composition is; the point must be inside the window, at the
#      textarea's height, and follow the window when it moves.
#
#   scripts/check-on-device.sh [options] user@host
#
#   --ssh-key FILE    ssh key for the machine (default: ssh's own choice)
#   --ssh-port N      ssh port (default 22)
#   --launcher PATH   R Chromium start script on the machine (default
#                     /boot/system/apps/RChromium/rchromium.sh)
#   --devtools-port N remote debugging port used on the machine (default 9333)
#   --timeout S       seconds each browser start gets (default 180: the Atom
#                     is slow)
#   --only cookies|ime
#
# The same checks as renkuos-rchromium-arm64's `smoke/run.sh --cookies
# --ime`, which runs them in QEMU; the files under check-on-device/ are copies
# of that repository's smoke/ files. Runs on the host: needs ssh and python3
# (standard library only). On the machine it uses a temporary directory
# (/tmp/rch-check.XXXXXX) for the sources, imeprobe and the browser profiles,
# stops only the R Chromium processes it started and removes the directory at
# the end. A browser the user already has open is left alone.
#
# Exit status 0 only if every check passed (2 for a usage or setup error).
set -u

HERE="$(cd "$(dirname "$0")" && pwd)"
FILES="$HERE/check-on-device"

TARGET=
KEY=
SPORT=22
LAUNCHER=/boot/system/apps/RChromium/rchromium.sh
RPORT=9333
TIMEOUT=180
ONLY=

die() { echo "check-on-device: $*" >&2; exit 2; }

while [ $# -gt 0 ]; do
	case "$1" in
		--ssh-key) KEY="$2"; shift 2 ;;
		--ssh-port) SPORT="$2"; shift 2 ;;
		--launcher) LAUNCHER="$2"; shift 2 ;;
		--devtools-port) RPORT="$2"; shift 2 ;;
		--timeout) TIMEOUT="$2"; shift 2 ;;
		--only) ONLY="$2"; shift 2 ;;
		-h|--help) sed -n '2,/^set -u/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
		-*) die "unknown option $1 (try --help)" ;;
		*) [ -z "$TARGET" ] || die "one target only"; TARGET="$1"; shift ;;
	esac
done
[ -n "$TARGET" ] || die "usage: scripts/check-on-device.sh [options] user@host (see --help)"
case "$ONLY" in ""|cookies|ime) ;; *) die "--only must be cookies or ime" ;; esac
command -v python3 >/dev/null || die "python3 not found"
for f in imeprobe.cpp ime.html checks.py cdp.py cookieext/manifest.json cookieext/bg.js cookieext/done.html; do
	[ -f "$FILES/$f" ] || die "missing $FILES/$f"
done

SSH_OPTS="-o BatchMode=yes -o ConnectTimeout=15 -o ServerAliveInterval=15 -p $SPORT"
[ -z "$KEY" ] || SSH_OPTS="$SSH_OPTS -i $KEY -o IdentitiesOnly=yes"
# shellcheck disable=SC2086
g() { ssh $SSH_OPTS "$TARGET" "$@"; }

log() { printf '[%s] %s\n' "$(date +%H:%M:%S)" "$*"; }

free_port() { python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1])'; }

LOCAL="$(mktemp -d "${TMPDIR:-/tmp}/rch-check.XXXXXX")" || die "no local temp directory"
REMOTE=
TUNNEL_PID=
BEFORE=
STARTED=0
FAILS=0
CHECKS=0

# Teams of the app's own processes, by Id. Haiku's ps rows are
# "command ... Id Threads Gid Uid", the command cut at about 60 characters.
APPDIR="$(dirname "$LAUNCHER")"
app_teams() { g ps </dev/null | grep -F "$APPDIR/" | grep -v -e 'grep' -e '/bin/sh' -e 'bash' | awk '{print $(NF-3)}'; }

# Teams that appeared since BEFORE was taken: the ones this script started.
new_teams() {
	for t in $(app_teams); do
		echo " $BEFORE " | grep -q " $t " || echo "$t"
	done
}

# The browser team among the new ones: not a --type= child process.
browser_team() {
	g ps </dev/null | grep -F "$APPDIR/" | grep -v -e '--type=' -e 'grep' -e '/bin/sh' -e 'bash' \
		| awk '{print $(NF-3)}' | while read -r t; do
		echo " $BEFORE " | grep -q " $t " || { echo "$t"; break; }
	done
}

stop_browser() {
	teams="$(new_teams | tr '\n' ' ')"
	[ -z "${teams# }" ] && return 0
	g "kill $teams" </dev/null 2>/dev/null
	for _ in 1 2 3 4 5 6 7 8 9 10; do
		[ -z "$(new_teams)" ] && break
		sleep 1
	done
	teams="$(new_teams | tr '\n' ' ')"
	[ -z "${teams# }" ] || g "kill -9 $teams" </dev/null 2>/dev/null
}

cleanup() {
	set +e
	[ "$STARTED" = 1 ] && stop_browser
	[ -n "$TUNNEL_PID" ] && kill "$TUNNEL_PID" 2>/dev/null
	case "$REMOTE" in /tmp/rch-check.*) g "rm -rf '$REMOTE'" </dev/null ;; esac
	rm -rf "$LOCAL"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

# --- prepare the machine ----------------------------------------------------------
g true </dev/null || die "cannot ssh to $TARGET"
g "test -x '$LAUNCHER'" </dev/null || die "$LAUNCHER is not on $TARGET (is R Chromium installed?)"
REMOTE="$(g 'mktemp -d /tmp/rch-check.XXXXXX' </dev/null)"
case "$REMOTE" in /tmp/rch-check.*) ;; *) REMOTE=; die "could not make a temp directory on $TARGET" ;; esac
log "target:  $TARGET ($(g 'uname -srvm' </dev/null))"
log "package: $(g 'ls /boot/system/packages /boot/home/config/packages 2>/dev/null' </dev/null | grep '^rchromium' | tr '\n' ' ')"
log "temp:    $REMOTE"
g "mkdir -p '$REMOTE/cookieext'" </dev/null
for f in imeprobe.cpp ime.html cookieext/manifest.json cookieext/bg.js cookieext/done.html; do
	g "cat > '$REMOTE/$f'" < "$FILES/$f" || die "could not copy $f"
done

# Another R Chromium of the user's may be running: its processes are left
# alone, and the debugging port must be free.
BEFORE="$(app_teams | tr '\n' ' ')"
[ -z "${BEFORE# }" ] || log "R Chromium already running (teams $BEFORE): left alone"
if g "netstat -an 2>/dev/null | grep -qi '[.:]$RPORT .*listen'" </dev/null; then
	die "port $RPORT is in use on $TARGET (pick another with --devtools-port)"
fi

DEV_PORT="$(free_port)"
# shellcheck disable=SC2086
ssh $SSH_OPTS -o ExitOnForwardFailure=yes -N -L "$DEV_PORT:127.0.0.1:$RPORT" "$TARGET" &
TUNNEL_PID=$!

start_browser() {  # PROFILE-NAME ARGS...
	prof="$REMOTE/profile-$1"
	shift
	STARTED=1
	g "cd '$REMOTE' && { '$LAUNCHER' --remote-debugging-port=$RPORT --user-data-dir='$prof' $* > '$prof.log' 2>&1 </dev/null & }" </dev/null
	sleep 5
}

result() {  # PASS|FAIL TEXT
	CHECKS=$((CHECKS + 1))
	[ "$1" = PASS ] || FAILS=$((FAILS + 1))
	echo "$1  $2" >> "$LOCAL/results.txt"
	log "  $1  $2"
}
: > "$LOCAL/results.txt"

# --- chrome.cookies -----------------------------------------------------------------
if [ -z "$ONLY" ] || [ "$ONLY" = cookies ]; then
	log "cookies: chrome.cookies through cookieext"
	start_browser cookies "--load-extension='$REMOTE/cookieext'" about:blank
	python3 "$FILES/checks.py" cookies "$DEV_PORT" --timeout "$TIMEOUT" > "$LOCAL/cookies.txt"
	rc=$?
	sed 's/^/  /' "$LOCAL/cookies.txt"
	if [ "$rc" = 0 ]; then
		result PASS "chrome.cookies  (get/getAll/set/remove/getAllCookieStores/onChanged as in Chrome)"
	else
		result FAIL "chrome.cookies  ($(grep '^FAIL' "$LOCAL/cookies.txt" | sed 's/^FAIL  //' | paste -sd ';' -))"
	fi
	stop_browser
fi

# --- input method location reply -------------------------------------------------------
if [ -z "$ONLY" ] || [ "$ONLY" = ime ]; then
	log "ime: input method location reply through imeprobe"
	why=
	# gcc2 is the native compiler on x86_gcc2; imeprobe.cpp is C++98.
	g "cd '$REMOTE' && g++ -O2 -o imeprobe imeprobe.cpp -lbe" </dev/null 2>&1 | tail -n 20 | sed 's/^/  g++: /'
	g "test -x '$REMOTE/imeprobe'" </dev/null || why="imeprobe did not compile"
	if [ -z "$why" ]; then
		start_browser ime "file://$REMOTE/ime.html"
		python3 "$FILES/checks.py" ime-page "$DEV_PORT" --timeout "$TIMEOUT" > "$LOCAL/ime-page.json"
		sed 's/^/  page: /' "$LOCAL/ime-page.json"
		team="$(browser_team)"
		if [ -z "$team" ]; then
			why="no browser process found"
		else
			log "  browser team $team"
			sleep 2
			g "'$REMOTE/imeprobe' $team" </dev/null > "$LOCAL/imeprobe.txt" 2>&1
			sed 's/^/  imeprobe: /' "$LOCAL/imeprobe.txt"
			python3 "$FILES/checks.py" ime-verdict "$LOCAL/ime-page.json" "$LOCAL/imeprobe.txt" "$DEV_PORT" > "$LOCAL/ime.txt"
			rc=$?
			sed 's/^/  /' "$LOCAL/ime.txt"
			if [ "$rc" != 0 ]; then
				why="$(grep '^FAIL' "$LOCAL/ime.txt" | sed 's/^FAIL  //' | paste -sd ';' -)"
				[ -n "$why" ] || why="checks.py ime-verdict failed"
			fi
		fi
		stop_browser
	fi
	if [ -z "$why" ]; then
		result PASS "input method location reply  ($(grep 'inside the window' "$LOCAL/ime.txt" | sed 's/.*(\(.*\))$/\1/'))"
	else
		result FAIL "input method location reply  ($why)"
	fi
fi

echo
echo "== R Chromium on $TARGET"
cat "$LOCAL/results.txt"
if [ "$FAILS" -gt 0 ]; then
	echo "== FAIL ($FAILS of $CHECKS checks)"
	exit 1
fi
echo "== PASS ($CHECKS checks)"
exit 0
