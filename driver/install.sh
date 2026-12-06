#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
#
# Installs the prebuilt xgs_armada module into /boot/modules. With --boot it is also loaded at
# every start-up. The module is not loaded or unloaded here: the NPU's handshake is one-shot,
# so a loaded module cannot be swapped: the new one starts at the next start-up (a reboot or
# a power-off and on).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
BOOT=0
[ "${1:-}" = "--boot" ] && BOOT=1
PRE=${HERE}/prebuilt/xgs_armada.ko
LC=/boot/loader.conf.local

[ "$(id -u)" -eq 0 ] || { echo "run as root" >&2; exit 1; }
[ -f "${PRE}" ] || { echo "missing ${PRE}" >&2; exit 1; }
/usr/sbin/pciconf -l | grep -qE 'chip=0x708011ab|vendor=0x11ab[[:space:]]+device=0x7080' ||
	{ echo "no Armada endpoint (11ab:7080) found; this is for the XGS 126 family" >&2; exit 1; }
echo "kernel : $(uname -v | cut -c1-70)"
RUNVER=$(/sbin/sysctl -n kern.osreldate)
PIN=$(cat "${PRE}.sha256" 2>/dev/null) || { echo "missing ${PRE}.sha256; refusing to install" >&2; exit 1; }
GOT=$(/sbin/sha256 -q "${PRE}")
[ -n "${PIN}" ] && [ "${GOT}" = "${PIN}" ] ||
	{ echo "hash mismatch: module ${GOT}, pinned ${PIN}; refusing to install" >&2; exit 1; }
echo "pin ok : ${GOT}"
BUILT=$(cat "${PRE}.kver" 2>/dev/null) || { echo "missing ${PRE}.kver; refusing to install" >&2; exit 1; }
[ "${BUILT}" = "${RUNVER}" ] ||
	{ echo "kernel mismatch: module built for ${BUILT}, running ${RUNVER}; refusing to install" >&2; exit 1; }
echo "kernel ok : ${RUNVER}"
install -d /boot/modules
SAME=0
[ -f /boot/modules/xgs_armada.ko ] && cmp -s "${PRE}" /boot/modules/xgs_armada.ko && SAME=1
if [ -f /boot/modules/xgs_armada.ko ] && [ "${SAME}" -eq 0 ]; then
	cp -p /boot/modules/xgs_armada.ko /boot/modules/xgs_armada.ko.previous
	echo "previous module kept: /boot/modules/xgs_armada.ko.previous"
fi
install -m 0555 "${PRE}" /boot/modules/xgs_armada.ko
echo "installed: /boot/modules/xgs_armada.ko"

if [ "${BOOT}" -eq 1 ]; then
	touch "${LC}"
	grep -q '^xgs_armada_load=' "${LC}" || echo 'xgs_armada_load="YES"' >> "${LC}"
	echo "loaded at boot: xgs_armada_load=\"YES\" in ${LC}"
	# NPU flow offload on by default; a line that is already there is the user's choice
	grep -q '^hw\.xgs_armada\.fp_enable=' "${LC}" || echo 'hw.xgs_armada.fp_enable="1"' >> "${LC}"
	echo "NPU offload at boot: $(grep '^hw\.xgs_armada\.fp_enable=' "${LC}" | tail -1) (scripts/npu-offload.sh to change)"
fi
if /sbin/kldstat -q -n xgs_armada 2>/dev/null; then
	if [ "${SAME}" -eq 1 ]; then
		echo "this module was already installed: the module file is unchanged"
		echo "No restart is needed if the appliance has been restarted since it was first installed."
		exit 0
	fi
	echo "a module is loaded now and stays until the next start-up"
fi
echo "Restart to start the installed module: /sbin/shutdown -r now"
