#!/usr/bin/env bash
set -euo pipefail

QEMU_ARM="$1"
QEMU_ROOT="$2"
APP="$3"
MOCK_CORE="$4"
WORK="$5"

mkdir -p "$WORK/us" "$WORK/saves"
printf '\0' > "$WORK/us/virtual-test.sfc"
export GDK_BACKEND=x11
export GTK_IM_MODULE=none
export LD_LIBRARY_PATH="/lib/arm-linux-gnueabihf:/usr/lib/arm-linux-gnueabihf"

wait_for_log_count() {
    local logfile="$1" pattern="$2" expected="$3" attempts="$4"
    [[ -n "$attempts" ]] || attempts=100
    for ((i=0; i<attempts; i++)); do
        local count
        count="$(grep -c "$pattern" "$logfile" 2>/dev/null || true)"
        if [[ "$count" -ge "$expected" ]]; then return 0; fi
        sleep 0.1
    done
    echo "Timed out waiting for occurrence $expected of '$pattern' in $logfile" >&2
    cat "$logfile" >&2 || true
    return 1
}

# Exercise the launcher Options page with real GTK input events under Xvfb.
LAUNCHER_CONFIG="$WORK/launcher.ini"
LAUNCHER_LOG="$WORK/launcher.log"
env \
  KINDLEHF_VIRTUAL_DEVICE=1 \
  KINDLEHF_BROWSE_ROOT="$WORK/us" \
  KINDLEHF_SETTINGS_PATH="$LAUNCHER_CONFIG" \
  "$QEMU_ARM" -L "$QEMU_ROOT" "$APP" >"$LAUNCHER_LOG" 2>&1 &
LAUNCHER_PID=$!
cleanup_launcher() {
    kill "$LAUNCHER_PID" 2>/dev/null || true
    wait "$LAUNCHER_PID" 2>/dev/null || true
}
trap cleanup_launcher EXIT

WIN=""
for ((i=0; i<100; i++)); do
    WIN="$(xdotool search --name "KindleHF - Launcher" 2>/dev/null | head -n1 || true)"
    [[ -n "$WIN" ]] && break
    sleep 0.1
done
if [[ -z "$WIN" ]]; then
    echo "Virtual Kindle launcher window did not appear" >&2
    cat "$LAUNCHER_LOG" >&2
    exit 1
fi
xdotool windowmove --sync "$WIN" 0 0
xdotool windowsize --sync "$WIN" 600 760
# The launcher toolbar is horizontally centered; Options is the second button.
xdotool mousemove --window "$WIN" 260 30 click 1
wait_for_log_count "$LAUNCHER_LOG" "launcher display settings page opened" 1 ""

# Focus starts on the renderer checkbox. Tab moves to the FPS slider.
xdotool key --clearmodifiers Tab
for _ in 1 2 3 4 5; do xdotool key Right; done
xdotool key Tab Tab Return
wait_for_log_count "$LAUNCHER_LOG" "launcher settings applied" 1 ""
grep -q '^max_fps=35
wait_for_log_count "$LAUNCHER_LOG" "launcher display settings page opened" 2 30
xdotool key Tab
for _ in 1 2 3 4 5; do xdotool key Right; done
xdotool key Tab Return
wait_for_log_count "$LAUNCHER_LOG" "launcher display settings cancelled" 1 ""
grep -q '^max_fps=35$' "$LAUNCHER_CONFIG"
if grep -q '^max_fps=40$' "$LAUNCHER_CONFIG"; then
    echo "Launcher Cancel unexpectedly persisted its draft" >&2
    exit 1
fi

# The launcher settings must not create the old GTK stock-icon modal dialog.
if grep -E "gtk-cancel|gtk-apply|gtk_default_render_icon|G_IS_LOADABLE_ICON" "$LAUNCHER_LOG"; then
    echo "GTK stock icon warnings returned in launcher settings" >&2
    exit 1
fi
cleanup_launcher
trap - EXIT

# Exercise the in-game framebuffer settings panel with QEMU ARM and
# synthetic evdev taps on the 600x800 virtual Kindle display.
GAME_CONFIG="$WORK/game.ini"
GAME_LOG="$WORK/game.log"
TOUCH_FIFO="$WORK/touch.fifo"
mkfifo "$TOUCH_FIFO"
env \
  KINDLEHF_VIRTUAL_DEVICE=1 \
  KINDLEHF_BROWSE_ROOT="$WORK/us" \
  KINDLEHF_SETTINGS_PATH="$GAME_CONFIG" \
  KINDLEHF_SAVE_DIR="$WORK/saves" \
  KINDLEHF_TOUCH_FIFO="$TOUCH_FIFO" \
  KINDLEHF_TEST_ROM="$WORK/us/virtual-test.sfc" \
  KINDLEHF_SNES_CORE="$MOCK_CORE" \
  "$QEMU_ARM" -L "$QEMU_ROOT" "$APP" >"$GAME_LOG" 2>&1 &
GAME_PID=$!
cleanup_game() {
    kill "$GAME_PID" 2>/dev/null || true
    wait "$GAME_PID" 2>/dev/null || true
}
trap cleanup_game EXIT

wait_for_log_count "$GAME_LOG" "initial UI composed" 1 ""
wait_for_log_count "$GAME_LOG" "virtual touchscreen ready" 1 ""

send_touch() {
    python3 - "$TOUCH_FIFO" "$1" "$2" <<'PY'
import os, struct, sys
fifo, x, y = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
EV_SYN, EV_KEY, EV_ABS = 0, 1, 3
SYN_REPORT, BTN_TOUCH, ABS_X, ABS_Y = 0, 330, 0, 1
events = [
    (EV_ABS, ABS_X, x), (EV_ABS, ABS_Y, y),
    (EV_KEY, BTN_TOUCH, 1), (EV_SYN, SYN_REPORT, 0),
    (EV_KEY, BTN_TOUCH, 0), (EV_SYN, SYN_REPORT, 0),
]
fd = os.open(fifo, os.O_WRONLY | os.O_NONBLOCK)
try:
    os.write(fd, b"".join(struct.pack("<IIHHi", 0, 0, t, c, v)
                          for t, c, v in events))
finally:
    os.close(fd)
PY
    sleep 0.25
}

send_touch 300 30
wait_for_log_count "$GAME_LOG" "game menu opened" 1 ""
send_touch 300 352
wait_for_log_count "$GAME_LOG" "in-game display settings opened" 1 ""
send_touch 420 455
send_touch 420 573
wait_for_log_count "$GAME_LOG" "in-game display settings applied" 1 ""
grep -q '^max_fps=35$' "$GAME_CONFIG"

send_touch 300 352
wait_for_log_count "$GAME_LOG" "in-game display settings opened" 2 30
send_touch 420 455
send_touch 180 573
wait_for_log_count "$GAME_LOG" "in-game display settings cancelled" 1 ""
grep -q '^max_fps=35$' "$GAME_CONFIG"

send_touch 300 544
wait_for_log_count "$GAME_LOG" "game stopped" 1 30
cleanup_game
trap - EXIT

echo "VIRTUAL KINDLE TESTS PASSED: launcher Apply/Cancel, stock-icon regression, in-game touch Apply/Cancel."
 "$LAUNCHER_CONFIG"
# Apply keeps the page open; Cancel exits it without changing the saved value.
xdotool key --clearmodifiers shift+Tab Return
wait_for_log_count "$LAUNCHER_LOG" "launcher display settings cancelled" 2 ""

# Reopen, change the draft to 40 FPS, then Cancel. Persisted value stays 35.
xdotool mousemove --window "$WIN" 260 30 click 1
wait_for_log "$LAUNCHER_LOG" "launcher display settings page opened" 30
xdotool key Tab
for _ in 1 2 3 4 5; do xdotool key Right; done
xdotool key Tab Return
wait_for_log "$LAUNCHER_LOG" "launcher display settings cancelled" ""
grep -q '^max_fps=35$' "$LAUNCHER_CONFIG"
if grep -q '^max_fps=40$' "$LAUNCHER_CONFIG"; then
    echo "Launcher Cancel unexpectedly persisted its draft" >&2
    exit 1
fi

# The launcher settings must not create the old GTK stock-icon modal dialog.
if grep -E "gtk-cancel|gtk-apply|gtk_default_render_icon|G_IS_LOADABLE_ICON" "$LAUNCHER_LOG"; then
    echo "GTK stock icon warnings returned in launcher settings" >&2
    exit 1
fi
cleanup_launcher
trap - EXIT

# Exercise the in-game framebuffer settings panel with QEMU ARM and
# synthetic evdev taps on the 600x800 virtual Kindle display.
GAME_CONFIG="$WORK/game.ini"
GAME_LOG="$WORK/game.log"
TOUCH_FIFO="$WORK/touch.fifo"
mkfifo "$TOUCH_FIFO"
env \
  KINDLEHF_VIRTUAL_DEVICE=1 \
  KINDLEHF_BROWSE_ROOT="$WORK/us" \
  KINDLEHF_SETTINGS_PATH="$GAME_CONFIG" \
  KINDLEHF_SAVE_DIR="$WORK/saves" \
  KINDLEHF_TOUCH_FIFO="$TOUCH_FIFO" \
  KINDLEHF_TEST_ROM="$WORK/us/virtual-test.sfc" \
  KINDLEHF_SNES_CORE="$MOCK_CORE" \
  "$QEMU_ARM" -L "$QEMU_ROOT" "$APP" >"$GAME_LOG" 2>&1 &
GAME_PID=$!
cleanup_game() {
    kill "$GAME_PID" 2>/dev/null || true
    wait "$GAME_PID" 2>/dev/null || true
}
trap cleanup_game EXIT

wait_for_log "$GAME_LOG" "initial UI composed" ""
wait_for_log "$GAME_LOG" "virtual touchscreen ready" ""

send_touch() {
    python3 - "$TOUCH_FIFO" "$1" "$2" <<'PY'
import os, struct, sys
fifo, x, y = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
EV_SYN, EV_KEY, EV_ABS = 0, 1, 3
SYN_REPORT, BTN_TOUCH, ABS_X, ABS_Y = 0, 330, 0, 1
events = [
    (EV_ABS, ABS_X, x), (EV_ABS, ABS_Y, y),
    (EV_KEY, BTN_TOUCH, 1), (EV_SYN, SYN_REPORT, 0),
    (EV_KEY, BTN_TOUCH, 0), (EV_SYN, SYN_REPORT, 0),
]
fd = os.open(fifo, os.O_WRONLY | os.O_NONBLOCK)
try:
    os.write(fd, b"".join(struct.pack("<IIHHi", 0, 0, t, c, v)
                          for t, c, v in events))
finally:
    os.close(fd)
PY
    sleep 0.25
}

send_touch 300 30
wait_for_log "$GAME_LOG" "game menu opened" ""
send_touch 300 352
wait_for_log "$GAME_LOG" "in-game display settings opened" ""
send_touch 420 455
send_touch 420 573
wait_for_log "$GAME_LOG" "in-game display settings applied" ""
grep -q '^max_fps=35$' "$GAME_CONFIG"

send_touch 300 352
wait_for_log "$GAME_LOG" "in-game display settings opened" 30
send_touch 420 455
send_touch 180 573
wait_for_log "$GAME_LOG" "in-game display settings cancelled" ""
grep -q '^max_fps=35$' "$GAME_CONFIG"

send_touch 300 544
wait_for_log "$GAME_LOG" "game stopped" 30
cleanup_game
trap - EXIT

echo "VIRTUAL KINDLE TESTS PASSED: launcher Apply/Cancel, stock-icon regression, in-game touch Apply/Cancel."
