#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# NPU flow offload (fast path) on or off at start-up, and its state now.
#   npu-offload.sh status
#   npu-offload.sh enable      on from the next restart (the default after install.sh)
#   npu-offload.sh disable     off from the next restart: traffic goes through pfSense
# Only the hw.xgs_armada.fp_enable line of /boot/loader.conf.local is changed; a dated copy
# of the file is kept beside it. Run as root.
LC=/boot/loader.conf.local
SYSCTL=/sbin/sysctl

boot_state() {
	v=$(/usr/bin/sed -n 's/^hw\.xgs_armada\.fp_enable="\{0,1\}\([0-9]*\)"\{0,1\}.*/\1/p' "$LC" 2>/dev/null | /usr/bin/tail -1)
	case "$v" in 1) echo enabled ;; 0) echo disabled ;; *) echo "not set (off)" ;; esac
}

setline() {
	[ "$(/usr/bin/id -u)" -eq 0 ] || { echo "run as root" >&2; exit 1; }
	/usr/bin/touch "$LC"
	BK="$LC.xgs-offload-$(/bin/date +%Y%m%d-%H%M%S)"
	/bin/cp -p "$LC" "$BK" || { echo "cannot back up $LC; nothing changed" >&2; exit 1; }
	TMP=$(/usr/bin/mktemp "$LC.XXXXXX") || { echo "cannot write next to $LC; nothing changed" >&2; exit 1; }
	/usr/bin/grep -v '^hw\.xgs_armada\.fp_enable=' "$BK" > "$TMP"
	echo "hw.xgs_armada.fp_enable=\"$1\"" >> "$TMP"
	/bin/cat "$TMP" > "$LC"
	/bin/rm -f "$TMP"
	echo "copy of the previous file: $BK"
}

case "${1:-}" in
status|show)
	echo "at start-up: $(boot_state)"
	if st=$($SYSCTL -n dev.xgs_armada.0.status 2>/dev/null); then
		fp=$(echo "$st" | /usr/bin/grep '^fp:')
		en=$(echo "$fp" | /usr/bin/tr ' ' '\n' | /usr/bin/grep '^enable=' | /usr/bin/cut -d= -f2)
		ac=$(echo "$fp" | /usr/bin/tr ' ' '\n' | /usr/bin/grep '^active=' | /usr/bin/cut -d= -f2)
		if [ "$en" = 1 ] && [ "$ac" = 1 ]; then echo "now: on"
		elif [ "$en" = 1 ]; then echo "now: switched on, but the NPU did not accept it (see dmesg | grep fp:)"
		else echo "now: off"; fi
		echo "connections held by the NPU: $(echo "$st" | /usr/bin/grep -c '^fp_conn.* created=1 dead=0')"
		echo "$st" | /usr/bin/grep '^fp_prog:'
	else
		echo "now: driver not loaded"
	fi
	;;
enable)
	setline 1
	echo "NPU offload is on from the next restart: /sbin/shutdown -r now"
	;;
disable)
	setline 0
	echo "NPU offload is off from the next restart: /sbin/shutdown -r now"
	;;
*)
	echo "usage: $0 status|enable|disable" >&2; exit 2 ;;
esac
