#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Recovery: keeps the xgs_armada driver from loading at the next start-up, or allows it again.
#   xgs-armada-module-ctl.sh status
#   xgs-armada-module-ctl.sh disable
#   xgs-armada-module-ctl.sh enable
# Only the xgs_armada_load line of /boot/loader.conf.local is changed; a dated copy of the
# file is kept beside it. The running driver is not touched. Run as root.
LC=/boot/loader.conf.local
KO=/boot/modules/xgs_armada.ko

state() {
	if /usr/bin/grep -q '^xgs_armada_load="YES"' "$LC" 2>/dev/null; then echo enabled; else echo disabled; fi
}

setline() {
	[ "$(/usr/bin/id -u)" -eq 0 ] || { echo "run as root" >&2; exit 1; }
	/usr/bin/touch "$LC"
	BK="$LC.xgs-module-ctl-$(/bin/date +%Y%m%d-%H%M%S)"
	/bin/cp -p "$LC" "$BK" || { echo "cannot back up $LC; nothing changed" >&2; exit 1; }
	TMP=$(/usr/bin/mktemp "$LC.XXXXXX") || { echo "cannot write next to $LC; nothing changed" >&2; exit 1; }
	/usr/bin/grep -v '^xgs_armada_load=' "$BK" > "$TMP"
	[ "$1" = YES ] && echo 'xgs_armada_load="YES"' >> "$TMP"
	/bin/cat "$TMP" > "$LC"
	/bin/rm -f "$TMP"
	echo "copy of the previous file: $BK"
}

case "${1:-}" in
status)
	echo "at start-up: $(state)"
	if /sbin/kldstat -q -n xgs_armada 2>/dev/null; then echo "now: loaded"; else echo "now: not loaded"; fi
	[ -f "$KO" ] && echo "module file: $KO" || echo "module file: missing ($KO)"
	;;
disable)
	setline NO
	echo "xgs_armada will not load at the next start-up. The mvpN ports will be missing then:"
	echo "pfSense stops at the interface assignment prompt if any are still assigned."
	;;
enable)
	[ -f "$KO" ] || { echo "$KO is missing: run install.sh instead" >&2; exit 1; }
	setline YES
	echo "xgs_armada loads at the next start-up."
	;;
*)
	echo "usage: $0 status|disable|enable" >&2; exit 2 ;;
esac
