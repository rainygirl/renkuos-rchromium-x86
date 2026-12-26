#!/bin/sh
# R Chromium as the default web browser, which it never is unless asked.
# Installed next to the launcher as apps/RChromium/default-browser.sh; the
# launcher runs it for `rchromium --default-browser ...`, and the browser's
# menu item "Default browser..." runs it with `ask`.
#
#   default-browser.sh on       R Chromium opens web links from other
#                               applications and HTML files
#   default-browser.sh off      give them back: to the applications that had
#                               them before `on` (recorded then), else to
#                               WebPositive
#   default-browser.sh status   prints on or off; exit 0 when on, 1 when off
#   default-browser.sh ask      an alert that says which it is and offers the
#                               other
#
# Haiku opens a link with the preferred application of its scheme's type,
# application/x-vnd.Be.URL.<scheme>, and an HTML file with that of text/html:
# /bin/open, BUrl::OpenWithPreferredApplication() and Tracker all ask the
# MIME database. `on` makes R Chromium the preferred application of http and
# https (the launcher's signature: a link comes on its command line, and it
# hands the link to a running R Chromium) and of text/html ("Open in R
# Chromium", next to it: a file comes as a B_REFS_RECEIVED message, which a
# shell script cannot receive), and writes down what each had in
# ~/config/settings/rchromium/default-browser. `off` changes only the types
# that still have R Chromium: one given to another browser since is left
# alone. Only the shell and Haiku's setmime and alert are used.

SIG=application/x-vnd.rainygirl-RChromium
OPEN_SIG=application/x-vnd.rainygirl-RChromium-open
WEBPOSITIVE=application/x-vnd.Haiku-WebPositive
TYPES="application/x-vnd.Be.URL.http application/x-vnd.Be.URL.https text/html"
DIR=$HOME/config/settings/rchromium
RECORD=$DIR/default-browser
set -f

# The preferred application's signature of type $1, or nothing.
preferred() {
	set -- $(setmime -dump "$1" 2>/dev/null)
	while [ $# -gt 1 ]; do
		[ "$1" = -preferredAppSig ] && { echo "$2"; return 0; }
		shift
	done
	return 0
}

# R Chromium's signature for type $1.
ours() {
	case $1 in text/html) echo $OPEN_SIG ;; *) echo $SIG ;; esac
}

# Whether signature $1 is one of R Chromium's.
is_ours() {
	[ "$1" = $SIG ] || [ "$1" = $OPEN_SIG ]
}

# What `on` recorded for type $1, or nothing.
recorded() {
	[ -r "$RECORD" ] || return 0
	while IFS='= 	' read -r key value _; do
		[ "$key" = "$1" ] && { echo "$value"; return 0; }
	done < "$RECORD"
	return 0
}

status() {
	[ "$(preferred application/x-vnd.Be.URL.http)" = $SIG ] &&
		[ "$(preferred application/x-vnd.Be.URL.https)" = $SIG ]
}

on() {
	mkdir -p "$DIR" || return 1
	new=$RECORD.new
	: > "$new" || return 1
	for t in $TYPES; do
		# keep what an earlier `on` recorded; never record R Chromium itself
		was=$(recorded "$t")
		[ -n "$was" ] || was=$(preferred "$t")
		is_ours "$was" && was=
		[ -n "$was" ] && echo "$t=$was" >> "$new"
	done
	mv -f "$new" "$RECORD" || return 1
	rc=0
	for t in $TYPES; do
		setmime -set "$t" -preferredAppSig "$(ours "$t")" >/dev/null 2>&1 ||
			rc=1
	done
	return $rc
}

off() {
	rc=0
	for t in $TYPES; do
		is_ours "$(preferred "$t")" || continue
		was=$(recorded "$t")
		[ -n "$was" ] && ! is_ours "$was" || was=$WEBPOSITIVE
		setmime -set "$t" -preferredAppSig "$was" >/dev/null 2>&1 || rc=1
	done
	[ $rc = 0 ] && rm -f "$RECORD"
	return $rc
}

ask() {
	if status; then
		alert --info "R Chromium is the default web browser: links opened \
in other applications, and HTML files, open in R Chromium." \
			"Stop using R Chromium" "Keep it" >/dev/null
		[ $? = 0 ] || return 0
		off || alert --stop "R Chromium could not give web links back \
to the browser that had them." OK >/dev/null
	else
		alert --idea "Make R Chromium the default web browser? Links opened \
in other applications, and HTML files, will open in R Chromium. Choose \
\"Default browser\" in its menu again to give them back to WebPositive." \
			"Cancel" "Make default" >/dev/null
		[ $? = 1 ] || return 0
		on || alert --stop "R Chromium could not be made the default web \
browser." OK >/dev/null
	fi
	return 0
}

case $1 in
on) on ;;
off) off ;;
status) if status; then echo on; else echo off; exit 1; fi ;;
ask|'') ask ;;
*) echo "usage: rchromium --default-browser [on|off|status|ask]" >&2; exit 2 ;;
esac
