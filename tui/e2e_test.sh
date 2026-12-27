#!/usr/bin/env bash
# psu302_tui --dump and --render against psu302_fake (the firmware's Controller behind a unix
# socket): the commands and their answers, the link's states, and that it comes back by itself when
# the "printer" goes away and returns, and when the "board" halts and runs again; then the screen
# (RTXUI, headless): its boxes, the keys, a click on a button, an entry, S S, the link's states.
#
# No step waits for a time: each waits for the line that shows the state it needs (`--dump until=`,
# `--render until=`, waitLine), so a slow machine only takes longer. A line that never comes is a hang, ended by
# ctest's TIMEOUT; the "== step" lines say where. RTXUI_STRICT=1: a template or style RTXUI does not take aborts.
#
#   e2e_test.sh <psu302_fake> <psu302_tui> <work dir>
set -uo pipefail

fake=$1
tui=$2
work=$3
mkdir -p "$work"
sock=$work/duplex.0.sock
# a unix socket path holds 107 bytes
temp=""
if [ ${#sock} -gt 80 ]; then
    temp=$(mktemp -d)
    work=$temp
    sock=$work/duplex.0.sock
fi

failures=0
fail() {
    echo "FAIL: $*"
    failures=$((failures + 1))
}
expect() { # <file> <extended regex> <what>
    grep -qE "$2" "$1" || fail "$3 (no /$2/ in $1)"
}

fakePid=""
startFake() {
    rm -f "$sock"
    "$fake" "$sock" period=300 >>"$work/fake.log" 2>&1 &
    fakePid=$!
    until [ -S "$sock" ]; do sleep 0.05; done
}
lines() { wc -l <"$1" 2>/dev/null || echo 0; }
# <file> <extended regex> [N]: until a line of the (growing) file after its first N matches - N taken before the
# action whose effect is awaited, so a line from before it (the dump's first "link missing") cannot answer for it
waitLine() {
    until tail -n "+$((${3:-0} + 1))" "$1" 2>/dev/null | grep -qE "$2"; do sleep 0.05; done
}
# the board accepts on only once it has read its heatsink (a second after its boot)
warm() {
    dump "$work/warm.txt" until='^status .*heatsink=-?[0-9]'
}
stopFake() {
    [ -n "$fakePid" ] && kill "$fakePid" 2>/dev/null && wait "$fakePid" 2>/dev/null
    fakePid=""
}
trap stopFake EXIT

dump() { # <out file> <args...>
    local out=$1
    shift
    "$tui" --dump socket="$sock" "$@" >"$out" 2>&1
}
render() { # <out file> <args...>: the screen as text, exit code in $?
    local out=$1
    shift
    RTXUI_STRICT=1 "$tui" --render socket="$sock" "$@" >"$out" 2>&1
}

echo "== no socket: says so, exit 1"
rm -f "$sock"
dump "$work/missing.txt" seconds=1
[ $? -eq 1 ] || fail "exit code without a socket"
expect "$work/missing.txt" "cannot connect to" "the message without a socket"

echo "== a bad value is refused before anything is sent: exit 2"
dump "$work/bad.txt" fan=2000
[ $? -eq 2 ] || fail "exit code for fan=2000"
expect "$work/bad.txt" "0 .. 1000" "the message for fan=2000"

startFake
warm

echo "== setpoints and the output: 12 V, 0.5 A into 10 ohm is current limited"
dump "$work/on.txt" set=12,0.5 on \
    until='^status out=1 cc=1 cv=0 uV=50[0-9]{5} uA=500[0-9]{3} setUv=1(1999|2000)[0-9]{3} setUa=500[0-9]{3}'
[ $? -eq 0 ] || fail "exit code of set + on"
expect "$work/on.txt" "^link live" "link live"
[ "$(grep -c '^ack code=ok' "$work/on.txt")" -eq 2 ] || fail "two oks for set and on"
expect "$work/on.txt" "^status out=1 cc=1 cv=0 uV=50[0-9]{5} uA=500[0-9]{3} setUv=1(1999|2000)[0-9]{3} setUa=500[0-9]{3}" \
    "CC at 5 V, 0.5 A"

echo "== one setpoint keeps the other: 3 V into 10 ohm is 0.3 A, under the limit"
dump "$work/volts.txt" volts=3 until='^status out=1 cc=0 cv=1 uV=(29|30)[0-9]{5} uA=(29|30)[0-9]{4} '
expect "$work/volts.txt" "^sent set 3.0000 V, 0.50" "volts= kept the current limit"
expect "$work/volts.txt" "^status out=1 cc=0 cv=1 uV=(29|30)[0-9]{5} uA=(29|30)[0-9]{4} " "CV at 3 V"

echo "== store is refused while the output is on, works when off"
dump "$work/store.txt" store off store until='^calibration vOut=999330 .* stored=1'
expect "$work/store.txt" "^ack code=refused" "store refused while on"
expect "$work/store.txt" "^calibration vOut=999330 .* stored=1" "stored when off"

echo "== the fan, the calibration"
dump "$work/cal.txt" fan=400 cal=1000000,1000000,1000000,1000000,1000000 \
    until='^calibration vOut=1000000 ' until='fanPermille=400'
expect "$work/cal.txt" "fanPermille=400" "the fan at 400"
expect "$work/cal.txt" "^calibration vOut=1000000 iOut=1000000 vRead=1000000 iRead=1000000 vIn=1000000 stored=0" \
    "the new calibration, not stored"

echo "== the printer goes away and comes back: the link returns by itself"
dump "$work/away.txt" until='^link live' until='^link (missing|refused)' until='^link (waiting|live)' \
    until='^status out=0' &
dumpPid=$!
waitLine "$work/away.txt" '^link live'
mark=$(lines "$work/away.txt")
stopFake
waitLine "$work/away.txt" '^link (missing|refused)' "$mark"
startFake
wait $dumpPid
expect "$work/away.txt" "^link (missing|refused)" "the link noticed the printer was gone"
sed -n '/^link \(missing\|refused\)/,$p' "$work/away.txt" >"$work/away_after.txt"
expect "$work/away_after.txt" "^link (waiting|live)" "connected again"
expect "$work/away_after.txt" "^status out=0" "Statuses again, from a board that starts with the output off"

echo "== the board halts (the printer stays) and runs again"
dump "$work/halt.txt" until='^link live' until='^link silent' until='^link live' &
dumpPid=$!
waitLine "$work/halt.txt" '^link live'
mark=$(lines "$work/halt.txt")
kill -USR1 "$fakePid"
waitLine "$work/halt.txt" '^link silent' "$mark"
kill -USR1 "$fakePid"
wait $dumpPid
expect "$work/halt.txt" "^link silent" "silent while halted"
sed -n '/^link silent/,$p' "$work/halt.txt" >"$work/halt_after.txt"
expect "$work/halt_after.txt" "^link live" "live again"

echo "== a board reset with the output on: the next Status says off"
warm
dump "$work/reset.txt" set=5,1 on until='^status out=1' until='^status out=0' &
dumpPid=$!
waitLine "$work/reset.txt" '^status out=1'
kill -USR2 "$fakePid"
wait $dumpPid
expect "$work/reset.txt" "^status out=1" "on before the reset"
sed -n '/^status out=1/,$p' "$work/reset.txt" | grep -qE '^status out=0' || fail "off after the reset"

echo "== the screen: the boxes with a Status from a board just started"
stopFake
startFake
warm
render "$work/screen.txt" 130x40 until='^status .*heatsink=-?[0-9]'
[ $? -eq 0 ] || fail "exit code of the render"
expect "$work/screen.txt" "psu302 remote · ● live: .*duplex.0.sock" "the head with the link"
expect "$work/screen.txt" "─ OUTPUT " "the output box"
expect "$work/screen.txt" "output +✘ off +\(output and sense relay together\)" "the output off"
expect "$work/screen.txt" "regulates +○ CV  ○ CC" "the lamps"
expect "$work/screen.txt" "measured +0\.0000 V   0\.0000 A" "the readings, their columns kept"
expect "$work/screen.txt" "─ INPUT AND FAULTS " "the input box"
expect "$work/screen.txt" "input +2[34]\.[0-9]{3} V" "the 24 V input"
expect "$work/screen.txt" "faults +none" "no fault"
expect "$work/screen.txt" "status +[0-9]+\.[0-9] s ago" "the Status's age"
grep -q "pass stage" "$work/screen.txt" && fail "the pass stage while the output is off"
expect "$work/screen.txt" "─ HEAT " "the heat box"
expect "$work/screen.txt" "heatsink +[0-9]+ C" "the heatsink"
expect "$work/screen.txt" "fan +0\.0 %   0 rpm" "the fan"
expect "$work/screen.txt" "not reported yet" "no calibration before k or S S"
expect "$work/screen.txt" "last sent +-" "nothing sent"
expect "$work/screen.txt" "\[o\] output ON   \[x\] output OFF   \[v\] voltage   \[i\] current   \[f\] fan   \[k\] calibration   \[S\] \[S\] store calibration" \
    "the buttons"
expect "$work/screen.txt" "space output off at once   g ask for a Status   q quits" "the keys"

echo "== the screen: v and i send the setpoints, each keeps the other"
render "$work/keys.txt" until='^status ' keys='v5\r' until='setUv=(4999|5000)[0-9]{3} ' keys='i0.25\r' until='setUa=(24999|25000)[0-9] '
[ $? -eq 0 ] || fail "exit code of v and i"
expect "$work/keys.txt" "set +(4\.999[0-9]|5\.0000) V   0\.2500 A" "both setpoints shown"
expect "$work/keys.txt" "last answer +ok" "the board's ok"
expect "$work/keys.txt" "last sent +set (4\.999[0-9]|5\.0000) V, 0\.2500 A" "the current setpoint sent with the voltage kept"

echo "== the screen: a click on [o] switches on - 5 V into 10 ohm is current limited at 0.25 A"
render "$work/click.txt" until='^status ' click='[o] output ON' until='^status out=1 cc=1'
[ $? -eq 0 ] || fail "exit code of the click"
expect "$work/click.txt" "output +✔ ON " "the output on"
expect "$work/click.txt" "regulates +○ CV  ● CC" "CC lit"
expect "$work/click.txt" "measured +2\.(49|50)[0-9]{2} V   0\.2500 A" "2.5 V, 0.25 A"
expect "$work/click.txt" "pass stage +[0-9]+\.[0-9]{2} W in the darlingtons" "the pass stage while on"
expect "$work/click.txt" "last sent +output on" "the click's command"

echo "== the screen: the space bar switches off"
render "$work/space.txt" until='^status out=1' keys=' ' until='^status out=0'
[ $? -eq 0 ] || fail "exit code of the space bar"
expect "$work/space.txt" "output +✘ off" "the output off again"
expect "$work/space.txt" "last sent +output off" "the space bar's command"

echo "== the screen: an entry - its prompt, a refused value, Esc"
render "$work/entry.txt" until='^status ' keys='f2000\r'
expect "$work/entry.txt" "fan \(auto, or 0 \.\. 1000 per mille\): 2000_  Enter sends, Esc cancels  fan: auto, or 0 \.\. 1000 per mille" \
    "the fan entry says why 2000 is refused"
grep -qE "last sent +-" "$work/entry.txt" || fail "a refused entry sent something"
render "$work/esc.txt" until='^status ' keys='v12' keys='\e'
expect "$work/esc.txt" "space output off at once" "Esc closed the entry"
grep -q "voltage setpoint" "$work/esc.txt" && fail "the entry still open after Esc"

echo "== the screen: S arms the store, the button stores, k starts from the calibration in use"
render "$work/armed.txt" until='^status out=0' keys='S'
expect "$work/armed.txt" "press S again to write the calibration to flash, any other key cancels" "S armed"
expect "$work/armed.txt" "\[S\] again: into the flash" "the button armed"
render "$work/stored.txt" until='^status out=0' click='[S] [S] store calibration' click='[S] again: into the flash' \
    until='^calibration vOut=999330 .* stored=1' keys='k'
[ $? -eq 0 ] || fail "exit code of the store by clicks"
expect "$work/stored.txt" "vOut +999330" "the calibration shown"
expect "$work/stored.txt" "= flash" "stored"
expect "$work/stored.txt" "last answer +calibration, stored" "the board's answer"
expect "$work/stored.txt" "calibration vOut iOut vRead iRead vIn \(ppm\): 999330 [0-9]+ [0-9]+ [0-9]+ [0-9]+_" \
    "k starts from the calibration in use"

echo "== the screen: a halted board is silent"
kill -USR1 "$fakePid"
render "$work/silent.txt" until='^link silent'
[ $? -eq 0 ] || fail "exit code while halted"
expect "$work/silent.txt" "connected to .*duplex.0.sock, but the board is silent" "silent"
expect "$work/silent.txt" "no Status from the board" "no Status"
kill -USR1 "$fakePid"

echo "== the screen without --render: RTXUI_HEADLESS draws the first frame, q quits"
printf 'q' | RTXUI_STRICT=1 RTXUI_HEADLESS=130x30 "$tui" "$sock" >"$work/headless.txt" 2>&1
[ $? -eq 0 ] || fail "exit code of the headless screen"
expect "$work/headless.txt" "psu302 remote" "the headless screen's head"
expect "$work/headless.txt" "\[o\] output ON" "the headless screen's buttons"

stopFake

echo "== the screen without a board: says so, exit 1"
# wide: the head line carries the socket's whole path, which is as long as the build directory's
RTXUI_STRICT=1 "$tui" --render socket="$work/none.sock" 250x20 >"$work/none.txt" 2>&1
[ $? -eq 1 ] || fail "exit code of a render without a socket"
expect "$work/none.txt" "no socket at .*none.sock - is \`just log psu302\` running\?" "the message without a socket"
expect "$work/none.txt" "no Status from the board" "no Status without a socket"

echo "== no path given: the first psu302_* printer of the log directory, not another firmware's"
logs=$work/rtt_log
mkdir -p "$logs/blink_sanitize" "$logs/psu302_sanitize"
"$fake" "$logs/blink_sanitize/duplex.0.sock" >>"$work/fake.log" 2>&1 &
blinkPid=$!
sock=$logs/psu302_sanitize/duplex.0.sock
startFake
PSU302_RTT_LOG_DIR=$logs "$tui" --dump until='^status ' >"$work/default.txt" 2>&1
[ $? -eq 0 ] || fail "exit code with the default socket"
expect "$work/default.txt" "^link live .*/psu302_sanitize/duplex.0.sock" "found the psu302 printer"
stopFake
kill $blinkPid && wait $blinkPid 2>/dev/null
PSU302_RTT_LOG_DIR=$logs "$tui" --dump seconds=1 >"$work/nodefault.txt" 2>&1
expect "$work/nodefault.txt" "cannot connect to .*/psu302_\\*/duplex.0.sock" "the pattern when none runs"

if [ $failures -ne 0 ]; then
    echo "$failures FAILED - the outputs are in $work"
    exit 1
fi
[ -n "$temp" ] && rm -rf "$temp"
echo "all passed"
