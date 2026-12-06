#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Shows whether traffic through the firewall takes the host path (every packet through
# pfSense) or is forwarded by the NPU (fast path). Read-only.
#
# Usage: npu-path-check.sh [seconds]     default 20
# Run it together with iperf3, or the result means nothing:
#   1. on a LAN host, start a transfer that lasts longer than the check, e.g.
#        iperf3 -c <WAN-side iperf3 server> -t 40
#   2. while it runs, on the firewall:
#        /bin/sh npu-path-check.sh 20
# Fast path = high throughput in iperf3 with almost no packets seen by pfSense here.
# Result goes to the screen and to /var/tmp/xgs-tests (XGS_LOG_DIR to change).
set -u
SECS=${1:-20}
case $SECS in ''|*[!0-9]*) echo "usage: $0 [seconds]" >&2; exit 64 ;; esac
SYSCTL=${SYSCTL:-/sbin/sysctl}
NETSTAT=${NETSTAT:-/usr/bin/netstat}
D=dev.xgs_armada.0
LOG_DIR=${XGS_LOG_DIR:-/var/tmp/xgs-tests}
mkdir -p "$LOG_DIR" 2>/dev/null && LOG="$LOG_DIR/npu-path-check-$(date +%Y%m%d-%H%M%S).log" || LOG=/dev/null
$SYSCTL -n $D.status >/dev/null 2>&1 || { echo "xgs_armada is not loaded" >&2; exit 1; }

pkts() {	# "name rx tx" per mvp port
	$NETSTAT -ibn | awk '$1 ~ /^mvp[0-9]+$/ && $3 ~ /^<Link/ { print $1, $5, $(NF - 3) }'
}
st() { $SYSCTL -n $D.status | grep "^$1" | tr ' ' '\n' | grep "^$2=" | cut -d= -f2; }
cpu() { $SYSCTL -n kern.cp_time | awk '{ print $1 + $2 + $3 + $4, $1 + $2 + $3 + $4 + $5 }'; }
conns() { $SYSCTL -n $D.status | grep -c '^fp_conn.* created=1 dead=0'; }

{
	echo "npu-path-check: $(date '+%F %T') build $(st build= build), sampling ${SECS}s"
	echo "  iperf3 must be running through the firewall now, e.g. on a LAN host: iperf3 -c <WAN-side server> -t $((SECS + 20))"
	en=$(st fp: enable); act=$(st fp: active)
	echo "  NPU offload: enable=${en:-?} active=${act:-?} (hw.xgs_armada.fp_enable in /boot/loader.conf.local)"
	b=$(pkts); bc=$(cpu); bcr=$(st fp_prog: create | cut -d'(' -f1)
	sleep "$SECS"
	a=$(pkts); ac=$(cpu); acr=$(st fp_prog: create | cut -d'(' -f1)
	total=$(printf '%s\n%s\n' "$b" "$a" | awk -v s="$SECS" '
		{ if ($1 in rx) { drx = $2 - rx[$1]; dtx = $3 - tx[$1]; t += drx
			if (drx + dtx > 0) printf "  %-6s rx +%d (%d pps)  tx +%d (%d pps)\n", $1, drx, drx / s, dtx, dtx / s }
		  else { rx[$1] = $2; tx[$1] = $3 } }
		END { print "TOTAL " t + 0 }')
	echo "$total" | grep -v '^TOTAL'
	rxp=$(echo "$total" | awk '/^TOTAL/ { print $2 }')
	echo "$bc $ac" | awk '{ d = $4 - $2; printf "  cpu busy: %d%%\n", d ? 100 * ($3 - $1) / d : 0 }'
	echo "  connections held by the NPU now: $(conns)   handed over during the check: $(( ${acr:-0} - ${bcr:-0} ))"
	echo "  dropped by the driver since start-up: transmit $(st datapath: tx_drop), receive $(( $(st datapath: rx_down) + $(st datapath: rx_badcookie) ))"
	pps=$((rxp / SECS))
	echo "  packets seen by pfSense: $rxp in ${SECS}s ($pps pps)"
	if [ "$pps" -gt 5000 ]; then
		echo "RESULT: HOST PATH - the traffic is passing through pfSense on the firewall."
	elif [ "$pps" -gt 50 ]; then
		echo "RESULT: light traffic through pfSense; if the hosts report high throughput, the NPU is forwarding it (FAST PATH)."
	else
		echo "RESULT: almost nothing through pfSense; with traffic flowing between the hosts this is the FAST PATH (or no traffic was running)."
	fi
} 2>&1 | tee "$LOG"
[ "$LOG" = /dev/null ] || echo "log: $LOG"
