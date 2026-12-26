#!/bin/sh
# Builds "Open in R Chromium" (open-in-rchromium.cpp) with Haiku's gcc.
#
#   packaging/opener/build.sh <g++> <sysroot> <out file>
#
# e.g. in the build container:
#   arm64:    .../cross-tools-arm64/bin/aarch64-unknown-haiku-g++  <arm64 sysroot>
#   x86_64:   .../cross-tools-x86_64/bin/x86_64-unknown-haiku-g++  <x86_64 sysroot>
#   x86_gcc2: .../cross-tools-x86/bin/i586-pc-haiku-g++  (renkuos-rchromium-x86;
#             its sysroot is the compiler's own, so pass "" for <sysroot>)
#
# The package gives it its attributes (packaging/replace-in-hpkg.sh):
# BEOS:TYPE application/x-vnd.Be-elfexecutable, BEOS:APP_SIG
# application/x-vnd.rainygirl-RChromium-open and the launcher's icon.
set -e
GXX=${1:?g++}; SYSROOT=$2; OUT=${3:?out file}
HERE=$(cd "$(dirname "$0")" && pwd)
set -- -O2 -Wall
[ -n "$SYSROOT" ] && set -- "$@" --sysroot="$SYSROOT" \
	-L"$SYSROOT/boot/system/lib" -L"$SYSROOT/boot/system/develop/lib"
case $GXX in
# 4 KB pages: the arm64 runtime_loader maps gcc's default 64 KB segments
# wrongly (see BUILDING.md, the shim).
*aarch64*) set -- "$@" -Wl,-z,max-page-size=0x1000 ;;
esac
"$GXX" "$@" "$HERE/open-in-rchromium.cpp" -o "$OUT" -lbe
echo "built $OUT"
