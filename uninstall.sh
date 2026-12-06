#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
#
# Removes what install.sh put on the firewall. The pfSense configuration and this project
# folder are not touched: unassign the mvpN ports in pfSense first, or the next start-up
# stops to ask for interface assignment.
set -u

LC=/boot/loader.conf.local
KO=/boot/modules/xgs_armada.ko
YES=0

usage()
{
	echo "usage: /bin/sh uninstall.sh [--yes]"
	echo "  --yes  do not ask for confirmation"
}

for a in "$@"; do
	case "$a" in
	--yes|-y) YES=1 ;;
	--help|-h) usage; exit 0 ;;
	*) echo "unknown option: $a"; usage; exit 2 ;;
	esac
done

[ "$(id -u)" -eq 0 ] || { echo "run as root"; exit 1; }

echo "This removes the xgs_armada driver, its boot setting and the three GUI pages."
echo "If the LAN bridge page made a bridge, press Remove the bridge on that page first."
echo "The mvpN ports disappear at the next power-off and on. Unassign them in pfSense"
echo "first (Interfaces > Assignments), and keep the USB Ethernet adapter or the serial"
echo "console as your way in."
ASSIGNED=$(grep -c '<if>mvp[0-9]*</if>' /cf/conf/config.xml 2>/dev/null)
if [ "${ASSIGNED:-0}" -gt 0 ]; then
	echo "WARNING: ${ASSIGNED} pfSense interface(s) are still assigned to mvpN ports."
fi
if [ "${YES}" -ne 1 ]; then
	printf "Continue? [y/N] "
	read ans || ans=""
	case "${ans}" in
	y|Y|yes|YES) ;;
	*) echo "nothing removed"; exit 0 ;;
	esac
fi

if [ -f "${LC}" ] && grep -q -E '^(xgs_armada_load=|hw\.xgs_armada\.)' "${LC}"; then
	BK="${LC}.xgs-uninstall-$(date +%Y%m%d-%H%M%S)"
	cp -p "${LC}" "${BK}" || { echo "cannot back up ${LC}; nothing removed"; exit 1; }
	TMP=$(mktemp "${LC}.XXXXXX") || { echo "cannot write next to ${LC}; nothing removed"; exit 1; }
	grep -v -E '^(xgs_armada_load=|hw\.xgs_armada\.)' "${BK}" > "${TMP}"
	cat "${TMP}" > "${LC}"
	rm -f "${TMP}"
	echo "loader lines removed from ${LC} (copy kept: ${BK})"
else
	echo "no xgs_armada lines in ${LC}"
fi

for f in "${KO}" "${KO}.previous" /usr/local/etc/xgs_armada.path \
    /usr/local/www/xgs_lan_bridge.php /usr/local/www/xgs_repo_update.php \
    /usr/local/www/xgs_armada_status.php \
    /usr/local/etc/xgs_lan_bridge.json; do
	if [ -e "$f" ]; then
		rm -f "$f" && echo "removed: $f"
	fi
done

if /sbin/kldstat -q -n xgs_armada 2>/dev/null; then
	echo "the module stays loaded until the appliance is powered off: the NPU holds its rings"
fi
echo
echo "Not removed: the pfSense configuration and this project folder."
echo "Power the appliance fully off and on to finish."
