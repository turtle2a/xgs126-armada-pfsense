#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
#
# Removes what install.sh put on the firewall, and takes the mvpN ports out of the pfSense
# configuration (the LAN bridge made on the XGS LAN bridge page, optional interfaces on mvpN
# ports, their DHCP servers and rules, and WAN or LAN on an mvpN port), so the firewall does
# not wait for them at the next
# start-up. The configuration is copied to /root first; --keep-config leaves it alone. This
# project folder is not touched.
set -u

LC=/boot/loader.conf.local
KO=/boot/modules/xgs_armada.ko
YES=0
KEEPCFG=0

usage()
{
	echo "usage: /bin/sh uninstall.sh [--yes] [--keep-config]"
	echo "  --yes          do not ask for confirmation"
	echo "  --keep-config  do not take the mvpN ports out of the pfSense configuration"
}

for a in "$@"; do
	case "$a" in
	--yes|-y) YES=1 ;;
	--keep-config) KEEPCFG=1 ;;
	--help|-h) usage; exit 0 ;;
	*) echo "unknown option: $a"; usage; exit 2 ;;
	esac
done

[ "$(id -u)" -eq 0 ] || { echo "run as root"; exit 1; }

echo "This removes the xgs_armada driver, its boot setting and the three GUI pages."
echo "The mvpN ports disappear at the next start-up, so they are also taken out of the"
echo "pfSense configuration: the LAN bridge of the bridge page and optional interfaces on"
echo "mvpN ports, with their DHCP servers and rules, and WAN or LAN if it is on an mvpN"
echo "port. A copy of the configuration is kept in /root. Keep the USB Ethernet adapter or"
echo "the serial console as your way in."
if [ "${YES}" -ne 1 ]; then
	printf "Continue? [y/N] "
	read ans || ans=""
	case "${ans}" in
	y|Y|yes|YES) ;;
	*) echo "nothing removed"; exit 0 ;;
	esac
fi

# The NPU ports go out of the pfSense configuration too, so the firewall does not wait for
# them at the next start-up. Done first, while the pfSense tools are certain to be there.
TOP=$(cd "$(dirname "$0")" && pwd)
PHP=/usr/local/bin/php
if [ "${KEEPCFG}" -eq 1 ]; then
	echo "pfSense configuration left as it is (--keep-config)"
elif [ ! -x "${PHP}" ] || [ ! -f "${TOP}/uninstall_config.php" ] || [ ! -f /etc/inc/config.inc ]; then
	echo "WARNING: cannot clean the pfSense configuration (php or uninstall_config.php missing)."
	echo "Unassign the mvpN ports in Interfaces > Assignments before you restart."
else
	"${PHP}" -f "${TOP}/uninstall_config.php" mvp
	rc=$?
	if [ "${rc}" -eq 1 ]; then
		echo "WARNING: the pfSense configuration was not changed. Unassign the mvpN ports in"
		echo "Interfaces > Assignments before you restart."
	fi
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

if [ -f /etc/rc.custom_boot_early ] && grep -q 'XGS-BOOT-GUARD' /etc/rc.custom_boot_early; then
	rm -f /etc/rc.custom_boot_early && echo "removed: /etc/rc.custom_boot_early (boot guard)"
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
echo "Not removed: this project folder."
echo "Power the appliance fully off and on to finish."
