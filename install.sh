#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
#
# Installs the xgs_armada driver on pfSense CE and sets it to load at every start-up.
# Run as root on the firewall, from this folder: /bin/sh ./install.sh
set -eu
TOP=$(cd "$(dirname "$0")" && pwd)

/bin/sh "${TOP}/driver/install.sh" --boot
echo "${TOP}" > /usr/local/etc/xgs_armada.path
install -m 0644 "${TOP}/lan_bridge/xgs_lan_bridge.php" /usr/local/www/xgs_lan_bridge.php
install -m 0644 "${TOP}/repo_update/xgs_repo_update.php" /usr/local/www/xgs_repo_update.php
install -m 0644 "${TOP}/npu-status-testing/xgs_armada_status.php" /usr/local/www/xgs_armada_status.php

# Boot guard: pfSense runs /etc/rc.custom_boot_early before its check for missing interfaces.
GUARD=/etc/rc.custom_boot_early
if [ ! -e "${GUARD}" ] || grep -q 'XGS-BOOT-GUARD' "${GUARD}"; then
	install -m 0755 "${TOP}/boot_guard/rc.custom_boot_early" "${GUARD}"
	echo "boot guard installed: ${GUARD} (an assigned NPU port that is missing no longer stops the start-up)"
else
	echo "WARNING: ${GUARD} exists and is not ours; boot guard not installed"
fi
chmod +x "${TOP}"/install.sh "${TOP}"/uninstall.sh "${TOP}"/preflight.sh "${TOP}"/repo-update.sh "${TOP}"/driver/*.sh "${TOP}"/scripts/*.sh "${TOP}"/scripts/tests/*.sh 2>/dev/null || true

echo
echo "At a start-up with a newly installed module, it waits for the NPU (up to a minute) and the"
echo "front ports appear as mvp1 to mvp4 and mvp6 to mvp15. Check with:"
echo "  /sbin/sysctl -n dev.xgs_armada.0.status"
echo "Then assign them in pfSense (Interfaces > Assignments). Faceplate to interface:"
echo "  Port 1-8 = mvp6-mvp13, Port 9 = mvp1, Port 10 = mvp3, Port 11 = mvp4, Port 12 = mvp2,"
echo "  F1 = mvp15, F2 = mvp14"
echo "NPU status page: https://<firewall>/xgs_armada_status.php (state, ports, live rates, test record)"
echo "Updates page: https://<firewall>/xgs_repo_update.php (git clone installs only)"
echo "LAN bridge page: https://<firewall>/xgs_lan_bridge.php (bridges chosen ports into one LAN with DHCP)"
