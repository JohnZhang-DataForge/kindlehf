#!/bin/sh
# Name: KindleHF Emulator
# Author: KindleHF Project
# DontUseFBInk
# Kindle SH Integration scriptlet. Place this file in /mnt/us/documents/.
# Native KindleHF executable; no KUAL, KPM, browser, HTML, or JavaScript.

APPDIR="/mnt/us/nes"
BIN="$APPDIR/bin/nes"
BROWSE_ROOT="/mnt/us"
export DISPLAY="${DISPLAY:-:0}"
TMPDIR="${TMPDIR:-/var/tmp}"
TMPBIN="$TMPDIR/kindlehf-nes-$"
TMPCORE="$TMPDIR/kindlehf-snes-core-$.so"
LOG="$APPDIR/nes.log"

mkdir -p "$APPDIR/saves" "$APPDIR/bin"

if [ ! -f "$BIN" ]; then
    echo "KindleHF Emulator: executable not found."
    echo "Expected: $BIN"
    exit 1
fi

if [ ! -x "$TMPDIR" ]; then
    TMPDIR="/tmp"
    TMPBIN="$TMPDIR/kindlehf-nes-$"
TMPCORE="$TMPDIR/kindlehf-snes-core-$.so"
fi

cleanup() {
    rm -f "$TMPBIN" "$TMPCORE"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

if ! cp "$BIN" "$TMPBIN" || ! chmod 700 "$TMPBIN"; then
    echo "KindleHF Emulator: cannot stage executable in $TMPDIR."
    exit 1
fi

if [ -f "$APPDIR/bin/snes9x_libretro.so" ]; then
    if cp "$APPDIR/bin/snes9x_libretro.so" "$TMPCORE" && chmod 700 "$TMPCORE"; then
        export KINDLEHF_SNES_CORE="$TMPCORE"
    else
        echo "KindleHF Emulator: SNES core could not be staged; NES games remain available."
    fi
else
    echo "KindleHF Emulator: optional SNES core is missing; NES games remain available."
fi

cd "$APPDIR" || exit 1
"$TMPBIN" "$BROWSE_ROOT" >>"$LOG" 2>&1
RC=$?
exit "$RC"
