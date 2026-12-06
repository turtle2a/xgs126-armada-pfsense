#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Read-only health check of the xgs_armada driver, and a before/after counter comparison.
#   npu-check.sh            check the driver (run before every test)
#   npu-check.sh start      save a counter snapshot
#   npu-check.sh stop       compare with the snapshot and print a verdict
# Changes nothing on the NPU. Run as root.
D=dev.xgs_armada.0
SNAP=/tmp/xgs_armada_snap
SYSCTL=/sbin/sysctl
KO=/boot/modules/xgs_armada.ko
HERE=$(cd "$(dirname "$0")" && pwd)

line() { $SYSCTL -n $D.status 2>/dev/null | /usr/bin/grep "^$1"; }
val() { echo "$1" | /usr/bin/tr ' ' '\n' | /usr/bin/grep "^$2=" | /usr/bin/cut -d= -f2; }
counters() {
	line datapath: | /usr/bin/tr ' ' '\n' | /usr/bin/grep -E '^(rx|rx_notag|rx_down|rx_badcookie|tx|tx_drop)=[0-9]+$'
}

fail=0
ok() { echo "  [ ok ] $*"; }
bad() { echo "  [FAIL] $*"; fail=$((fail + 1)); }

check() {
	echo "xgs_armada check"
	if /sbin/kldstat -q -n xgs_armada 2>/dev/null; then ok "driver loaded"; else bad "driver not loaded"; return; fi
	B=$(line build=); DP=$(line datapath:)
	ok "build $(val "$B" build)"
	[ "$(val "$B" hs_ok)" = 1 ] && ok "handshake with the NPU" || bad "no handshake with the NPU"
	[ "$(val "$B" heartbeat)" = 1 ] && ok "heartbeat running" || bad "heartbeat not running"
	[ "$(val "$DP" stage)" = 6 ] && ok "data path up (stage 6)" || bad "data path at stage $(val "$DP" stage) of 6, err=$(val "$DP" err)"
	[ "$(val "$DP" ports)" -gt 0 ] 2>/dev/null && ok "$(val "$DP" ports) ports" || bad "no ports"
	[ "$(val "$DP" tx_drop)" = 0 ] && ok "no frames dropped on transmit" || bad "$(val "$DP" tx_drop) frames dropped on transmit since start-up"
	rb=$(($(val "$DP" rx_notag) + $(val "$DP" rx_down) + $(val "$DP" rx_badcookie)))
	[ "$rb" = 0 ] && ok "no frames dropped on receive" || echo "  [note] $rb frames dropped on receive since start-up (no tag, port down or bad buffer)"
	up=$($SYSCTL -n $D.status | /usr/bin/grep -c -E '^mvp[0-9]+: .* ext .*open=1 .*link=1')
	ok "$up faceplate port(s) open with link"
	if [ -f "$KO" ] && [ -f "$HERE/../../driver/prebuilt/xgs_armada.ko.sha256" ]; then
		[ "$(/sbin/sha256 -q "$KO")" = "$(/bin/cat "$HERE/../../driver/prebuilt/xgs_armada.ko.sha256")" ] &&
			ok "installed module matches the pinned checksum" || bad "installed module differs from the pinned checksum"
	fi
	/usr/bin/grep -q '^xgs_armada_load="YES"' /boot/loader.conf.local 2>/dev/null &&
		ok "loaded at start-up (loader.conf.local)" || bad "not set to load at start-up"
	FP=$(line fp:)
	if [ "$(val "$FP" enable)" = 1 ] && [ "$(val "$FP" active)" = 1 ]; then
		ok "NPU flow offload on (connections held now: $($SYSCTL -n $D.status | /usr/bin/grep -c '^fp_conn.* created=1 dead=0'))"
	elif [ "$(val "$FP" enable)" = 1 ]; then
		bad "NPU flow offload switched on but not accepted by the NPU (dmesg | grep fp:)"
	else
		echo "  [note] NPU flow offload off: traffic goes through pfSense (scripts/npu-offload.sh enable)"
	fi
	[ "$fail" -eq 0 ] && echo "RESULT: PASS" || echo "RESULT: FAIL ($fail)"
	[ "$fail" -eq 0 ]
}

case "${1:-}" in
'')
	check; exit $? ;;
start)
	counters > "$SNAP" && echo "snapshot saved: $SNAP" ;;
stop)
	[ -r "$SNAP" ] || { echo "no snapshot: run '$0 start' first" >&2; exit 2; }
	counters | while IFS='=' read -r k v; do
		o=$(/usr/bin/grep "^$k=" "$SNAP" | /usr/bin/cut -d= -f2)
		echo "$k +$((v - ${o:-0}))"
	done > "$SNAP.diff"
	/bin/cat "$SNAP.diff"
	d=$(/usr/bin/awk '$1 != "rx" && $1 != "tx" { s += $2 } END { print s + 0 }' "$SNAP.diff")
	r=$(/usr/bin/awk '$1 == "rx" { print $2 + 0 }' "$SNAP.diff")
	/bin/rm -f "$SNAP.diff"
	if [ "$r" -lt 1000 ]; then echo "VERDICT: NO TRAFFIC (under 1000 frames since the snapshot)"; exit 3
	elif [ "$d" -gt 0 ]; then echo "VERDICT: FAIL - $d frames dropped in the driver"; exit 1
	else echo "VERDICT: PASS - no drops in the driver"; exit 0; fi ;;
*)
	echo "usage: $0 [start|stop]" >&2; exit 2 ;;
esac
