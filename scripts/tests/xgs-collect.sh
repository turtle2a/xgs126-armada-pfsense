#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Collect a test record from a pfSense box with the xgs_armada driver: system, driver, network,
# firewall and logs (kernel, boot, system, firewall, DHCP), with a timeline of the driver's
# counters, its rings, host CPU and the pf states of the test connection. Read-only.
#
# Usage: [LABEL=run] [SECS=20] [IVAL=1] [PORT=5201] /bin/sh xgs-collect.sh
#   Start it, then start iperf3 from a LAN client through the firewall straight away.
# Output: /var/tmp/xgs-tests/xgs_collect_<LABEL>_<MMDD_HHMMSS>.tar.gz  (download it; it holds
#   addresses, MACs and firewall rules of this box: scrub before publishing any of it).
LABEL=${LABEL:-run}
SECS=${SECS:-20}
IVAL=${IVAL:-1}
PORT=${PORT:-5201}
D=dev.xgs_armada.0
S=/sbin/sysctl
case "$SECS$IVAL$PORT" in '' | *[!0-9]*) echo "SECS, IVAL and PORT must be numbers" >&2; exit 2 ;; esac
case "$LABEL" in *[!A-Za-z0-9_-]* | '') echo "LABEL: letters, digits, - and _ only" >&2; exit 2 ;; esac
[ "$IVAL" -ge 1 ] && [ "$SECS" -ge "$IVAL" ] || { echo "need IVAL >= 1 and SECS >= IVAL" >&2; exit 2; }
$S -n $D.status >/dev/null 2>&1 || { echo "xgs_armada is not loaded" >&2; exit 1; }
BASE=/var/tmp/xgs-tests
NAME=xgs_collect_${LABEL}_$(/bin/date +%m%d_%H%M%S)
O=$BASE/$NAME
/bin/mkdir -p "$O" || exit 1

# run <file> <title> <command...>: append the command and its output
run() {
	_out=$O/$1; _title=$2; shift 2
	{ echo "### $_title"; echo "\$ $*"; "$@" 2>&1; echo; } >> "$_out"
}
shrun() {
	_out=$O/$1; _title=$2; shift 2
	{ echo "### $_title"; echo "\$ $*"; /bin/sh -c "$*" 2>&1; echo; } >> "$_out"
}

echo "xgs-collect: writing $O (LABEL=$LABEL SECS=$SECS IVAL=$IVAL PORT=$PORT)"

# ---- once: system
run 01_system.txt "date" /bin/date
run 01_system.txt "kernel" /usr/bin/uname -a
shrun 01_system.txt "pfSense version" "/bin/cat /etc/version /etc/version.patch 2>/dev/null"
run 01_system.txt "uptime" /usr/bin/uptime
run 01_system.txt "modules" /sbin/kldstat
run 01_system.txt "module file" /sbin/sha256 /boot/modules/xgs_armada.ko
shrun 01_system.txt "NPU on the PCI bus" "/usr/sbin/pciconf -lv | /usr/bin/grep -B1 -A4 -i -E '7080|11ab'"
shrun 01_system.txt "loader settings" "/usr/bin/grep -E 'xgs_armada|hw\\.xgs' /boot/loader.conf.local /boot/loader.conf 2>/dev/null"
run 01_system.txt "CPU, timer" $S hw.model hw.ncpu kern.hz
shrun 01_system.txt "top" "/usr/bin/top -bSH -d 1 20"

# ---- once: driver
run 02_driver.txt "settings (hw.xgs_armada)" $S hw.xgs_armada
run 02_driver.txt "status" $S -n $D.status

# ---- once: network
run 03_net.txt "interfaces" /sbin/ifconfig -a
shrun 03_net.txt "bridges and learned addresses" "for b in \$(/sbin/ifconfig -g bridge); do echo \"== \$b\"; /sbin/ifconfig \$b addr; done"
run 03_net.txt "interface counters" /usr/bin/netstat -ibnd
run 03_net.txt "routes" /usr/bin/netstat -rn -f inet
run 03_net.txt "arp" /usr/sbin/arp -an
run 03_net.txt "mbufs" /usr/bin/netstat -m
shrun 03_net.txt "netisr" "/usr/bin/netstat -Q 2>/dev/null"
shrun 03_net.txt "bridge filter settings" "$S net.link.bridge 2>/dev/null | /usr/bin/grep -E 'pfil|inherit|member'"
shrun 03_net.txt "interfaces in the pfSense configuration" "/usr/bin/grep -n -E '<(wan|lan|opt[0-9]+)>|<if>|<descr>|<ipaddr>|<subnet>|<bridgeif>|<members>' /cf/conf/config.xml | /usr/bin/head -120"

# ---- once: firewall
run 04_pf.txt "pf info" /sbin/pfctl -si
run 04_pf.txt "nat rules" /sbin/pfctl -sn
run 04_pf.txt "filter rules" /sbin/pfctl -sr
run 04_pf.txt "state limits and timeouts" /sbin/pfctl -st
shrun 04_pf.txt "scrub and options" "/usr/bin/grep -n -i -E 'scrub|set (optimization|limit|skip)|random-id|modulate' /tmp/rules.debug 2>/dev/null | /usr/bin/head -40"

# ---- once: messages before
shrun 05_dmesg_before.txt "driver messages" "/sbin/dmesg | /usr/bin/grep -i -E 'xgs_armada|mvp[0-9]|mvmgmt|bridge[0-9]'"
/sbin/dmesg > "$O/.dmesg_before"
shrun 06_tcp_before.txt "tcp counters" "/usr/bin/netstat -s -p tcp | /usr/bin/grep -i -E 'retrans|out-of-order|duplicate|dropped'"

# ---- timeline: one file per sample, each a consistent snapshot
# the driver's counters as name=value lines: totals from the datapath line, frames per rx ring
counters() {
	$S -n $D.status 2>/dev/null | /usr/bin/awk '
	/^datapath:/ { for (i = 1; i <= NF; i++) if ($i ~ /^(rx|rx_notag|rx_down|rx_badcookie|tx|tx_drop|keepalives)=[0-9]+$/) print $i }
	/^rxq[0-9]+:/ { q = $1; sub(":", "", q); for (i = 1; i <= NF; i++) if ($i ~ /^pkts=[0-9]+$/) { split($i, a, "="); print q "_pkts=" a[2] } }'
}
PREV=$(counters)
N=$((SECS / IVAL))
i=0
# busiest threads once a second for the whole run (the first display has no rates)
/usr/bin/top -bSHz -s 1 -d $((SECS + 2)) 12 > "$O/11_top_timeline.txt" 2>&1 &
TOPPID=$!
echo "xgs-collect: READY - start iperf3 from the LAN client now ($SECS s, $N samples)"
while [ "$i" -lt "$N" ]; do
	i=$((i + 1))
	SF=10_sample_$(printf '%03d' "$i").txt
	run "$SF" "time" /bin/date "+%H:%M:%S"
	NOW=$(counters)
	{
		echo "### driver counters that moved since the last sample ($IVAL s)"
		echo "$NOW" | while IFS='=' read -r k v; do
			o=$(echo "$PREV" | /usr/bin/grep "^$k=" | /usr/bin/cut -d= -f2)
			d=$((v - ${o:-0}))
			[ "$d" -ne 0 ] && echo "[$k] +$d (now $v)"
		done
		echo
	} >> "$O/$SF"
	PREV=$NOW
	run "$SF" "status" $S -n $D.status
	run "$SF" "host CPU counters (user nice sys intr idle)" $S -n kern.cp_time kern.cp_times
	shrun "$SF" "pf states of port $PORT (with sequence and window detail)" "/sbin/pfctl -ss -vv | /usr/bin/grep -A3 -E ':$PORT( |\$)' | /usr/bin/head -60"
	shrun "$SF" "interface packet counts" "/usr/bin/netstat -ibnd | /usr/bin/grep -E '^(Name|mvp|bridge|ue)' | /usr/bin/grep -E 'Link|Name'"
	/bin/sleep "$IVAL"
done

# ---- after
wait "$TOPPID" 2>/dev/null
/sbin/dmesg > "$O/.dmesg_after"
{
	echo "### messages since the start"
	/usr/bin/diff "$O/.dmesg_before" "$O/.dmesg_after" | /usr/bin/grep '^> ' | /usr/bin/cut -c3-
	echo
} >> "$O/20_dmesg_new.txt"
/bin/rm -f "$O/.dmesg_before" "$O/.dmesg_after"
run 21_driver_after.txt "status" $S -n $D.status
run 21_driver_after.txt "interface counters" /usr/bin/netstat -ibnd
run 21_driver_after.txt "mbufs" /usr/bin/netstat -m
shrun 21_driver_after.txt "tcp counters" "/usr/bin/netstat -s -p tcp | /usr/bin/grep -i -E 'retrans|out-of-order|duplicate|dropped'"
run 21_driver_after.txt "top" /usr/bin/top -bSH -d 1 20

# ---- logs, taken at the end so they cover the run
shrun 30_dmesg_full.txt "kernel messages (whole buffer)" "/sbin/dmesg"
shrun 31_dmesg_boot.txt "boot messages" "/bin/cat /var/log/dmesg.boot 2>/dev/null | /usr/bin/tail -n 600"
taillog() {
	if [ -r "$2" ]; then
		shrun "$1" "$2 (last $3 lines)" "/usr/bin/tail -n $3 $2"
	else
		{ echo "### $2"; echo "not present"; echo; } >> "$O/$1"
	fi
}
taillog 32_system_log.txt /var/log/system.log 500
taillog 33_filter_log.txt /var/log/filter.log 300
taillog 34_dhcp_log.txt /var/log/dhcpd.log 300
taillog 35_php_errors.txt /tmp/PHP_errors.log 100
taillog 36_resolver_log.txt /var/log/resolver.log 100
shrun 37_test_logs.txt "test logs in $BASE" "/bin/ls -l $BASE | /usr/bin/tail -n 40"

cd "$BASE" && /usr/bin/tar -czf "$NAME.tar.gz" "$NAME" && /bin/rm -rf "$NAME"
/bin/chmod 600 "$BASE/$NAME.tar.gz" 2>/dev/null
echo "xgs-collect: done: $BASE/$NAME.tar.gz"
/bin/ls -l "$BASE/$NAME.tar.gz"
