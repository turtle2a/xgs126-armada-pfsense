#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Quick throughput check: no packet captures, a few samples of the driver's counters over the
# window. Usage: /bin/sh npu-quick.sh [seconds=30] [samples=3]
# Start iperf3 on the LAN client when READY shows. Prints the host CPU per sample, frames/s
# received from and sent to the NPU, and drops. These are the frames that pass through pfSense
# (the host path). With NPU flow offload on, an offloaded transfer hardly shows here: use
# npu-path-check.sh for the fast-path verdict. Read-only: changes nothing. Run as root.
SECS=${1:-30}
N=${2:-3}
D=dev.xgs_armada.0
SYSCTL=${SYSCTL:-/sbin/sysctl}
case "$SECS$N" in '' | *[!0-9]*) echo "usage: $0 [seconds] [samples]" >&2; exit 2 ;; esac
[ "$N" -ge 1 ] && [ "$SECS" -ge "$N" ] || { echo "need samples >= 1 and seconds >= samples" >&2; exit 2; }
$SYSCTL -n $D.status >/dev/null 2>&1 || { echo "FAIL: xgs_armada is not loaded" >&2; exit 1; }

dp_val() { $SYSCTL -n $D.status | /usr/bin/grep '^datapath:' | /usr/bin/tr ' ' '\n' | /usr/bin/grep "^$1=" | /usr/bin/cut -d= -f2; }
STAGE=$(dp_val stage)
[ "$STAGE" = 6 ] || { echo "FAIL: data path is at stage $STAGE of 6 (err=$(dp_val err))" >&2; exit 1; }
FPON=$($SYSCTL -n $D.status | /usr/bin/grep '^fp:' | /usr/bin/tr ' ' '\n' | /usr/bin/grep -c -E '^(enable|active)=1$')
echo "npu-quick v2 (host CPU per sample; frames through pfSense; NPU offload $([ "$FPON" = 2 ] && echo on || echo off))"
echo "settings: stage=$STAGE ports=$(dp_val ports) queues=$(dp_val queues) poll_idle_ms=$($SYSCTL -n hw.xgs_armada.poll_idle_ms)"

# -> "rx tx tx_drop rx_bad"
snap() {
	$SYSCTL -n $D.status | /usr/bin/awk '/^datapath:/ {
		for (i = 1; i <= NF; i++) { split($i, a, "="); v[a[1]] = a[2] }
		print v["rx"] + 0, v["tx"] + 0, v["tx_drop"] + 0, v["rx_notag"] + v["rx_down"] + v["rx_badcookie"] + 0 }'
}
# -> one line: the all-cores counters, then each core's (user nice sys intr idle, five apiece)
cpusnap() { echo "$($SYSCTL -n kern.cp_time) $($SYSCTL -n kern.cp_times)"; }
# two cpusnap lines -> "all-cores% busiest-core% cpuN"
hostcpu() {
	printf '%s\n%s\n' "$1" "$2" | /usr/bin/awk '
	NR==1 { for (i = 1; i <= NF; i++) o[i] = $i; next }
	{
		mx = 0; who = "cpu0"; all = 0
		for (g = 0; g * 5 + 5 <= NF; g++) {
			t = 0
			for (j = 1; j <= 5; j++) { d[j] = $(g * 5 + j) - o[g * 5 + j]; t += d[j] }
			if (t <= 0) continue
			p = (t - d[5]) * 100 / t
			if (g == 0) all = p
			else if (p >= mx) { mx = p; who = "cpu" (g - 1) }
		}
		printf "%d %d %s\n", all, mx, who
	}'
}

STEP=$((SECS / N))
set -- $(snap); r0=$1; t0=$2; d0=$3; b0=$4; R=$r0; T=$t0; LOW=-1
C0=$(cpusnap); CP=$C0
START=$(/bin/date +%s); TP=$START
echo "READY: start iperf3 on the LAN client now (${SECS}s, $N samples)"
i=1
while [ "$i" -le "$N" ]; do
	left=$((START + i * STEP - $(/bin/date +%s))); [ "$left" -gt 0 ] && /bin/sleep "$left"
	set -- $(snap); now=$(/bin/date +%s); el=$((now - TP)); [ "$el" -gt 0 ] || el=1; TP=$now
	dr=$((($1 - R) / el)); dt=$((($2 - T) / el)); R=$1; T=$2; D3=$3; B4=$4
	[ "$LOW" -lt 0 ] || [ "$dr" -lt "$LOW" ] && LOW=$dr
	CN=$(cpusnap); set -- $(hostcpu "$CP" "$CN"); CP=$CN
	echo "sample $i/$N (+$((now - START))s): HOST CPU $1% (busiest core $3 $2%)  |  frames/s rx=$dr tx=$dt"
	i=$((i + 1))
done
set -- $(hostcpu "$C0" "$CP"); hall=$1; hmax=$2; hwho=$3
tr=$((R - r0)); tt=$((T - t0)); td=$((D3 - d0)); tb=$((B4 - b0))
echo "LOAD over the window: HOST CPU ${hall}% (busiest core $hwho ${hmax}%)"
echo "frames: rx=$tr tx=$tt dropped on transmit=$td dropped on receive=$tb"
if [ "$tr" -lt $((SECS * 1000)) ] && [ "$FPON" = 2 ]; then
	echo "VERDICT: FAST PATH or no traffic - NPU offload is on and under 1000 frames/s passed through pfSense."
	echo "         If iperf3 reported full speed, the NPU carried it. Confirm with npu-path-check.sh."; exit 0
elif [ "$tr" -lt $((SECS * 1000)) ]; then
	echo "VERDICT: NO TRAFFIC (under 1000 frames/s seen; was iperf3 started?)"; exit 3
elif [ "$td" -gt 0 ] || [ "$tb" -gt 0 ]; then
	echo "VERDICT: FAIL - the driver dropped frames (transmit $td, receive $tb)"; exit 1
else
	echo "VERDICT: PASS - host path, no drops in the driver (lowest sample $LOW frames/s)"
	[ "$FPON" = 2 ] && echo "         NPU offload is on, yet this traffic went through pfSense: see npu-path-check.sh"
	exit 0
fi
