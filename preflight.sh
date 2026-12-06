#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
#
# XGS125/126 pfSense CE preflight. Read-only: reports what it finds and
# changes nothing on the system. Run as root on the appliance.
set -u

PATH=/sbin:/bin:/usr/sbin:/usr/bin:/usr/local/sbin:/usr/local/bin
export PATH

warn=0
say()  { printf '%s\n' "$*"; }
ok()   { printf '  [ ok ] %s\n' "$*"; }
note() { printf '  [warn] %s\n' "$*"; warn=$((warn + 1)); }

say "XGS125/126 pfSense preflight (read-only)"
say ""

say "System"
if [ "$(/usr/bin/uname -s)" = "FreeBSD" ]; then
    ok "FreeBSD $(/bin/freebsd-version -k 2>/dev/null || /usr/bin/uname -r)"
else
    note "not FreeBSD: $(/usr/bin/uname -s)"
fi
say "  arch:  $(/sbin/sysctl -n hw.machine_arch 2>/dev/null)"
say "  model: $(/sbin/sysctl -n hw.model 2>/dev/null)"
say "  cpus:  $(/sbin/sysctl -n hw.ncpu 2>/dev/null)"
say "  mem:   $(/sbin/sysctl -n hw.physmem 2>/dev/null) bytes"
if [ -r /etc/version ]; then
    say "  pfSense: $(/bin/cat /etc/version)"
else
    note "/etc/version not found (not pfSense?)"
fi
[ "$(/usr/bin/id -u)" = "0" ] && ok "running as root" || note "not root; some checks may be empty"

say ""
say "Console"
say "  loader console: $(/bin/kenv console 2>/dev/null || echo unknown)"
say "  boot_serial:    $(/bin/kenv boot_serial 2>/dev/null || echo unset)"
if [ -r /boot/loader.conf.local ]; then
    ok "/boot/loader.conf.local present"
    /usr/bin/grep -E '^(console|boot_serial|boot_multicons|comconsole_speed)' /boot/loader.conf.local | /usr/bin/sed 's/^/    /'
else
    note "/boot/loader.conf.local missing"
fi
say "  serial devices: $(/bin/ls /dev/cua* 2>/dev/null | /usr/bin/tr '\n' ' ')"

say ""
say "Network interfaces"
say "  $(/sbin/ifconfig -l)"
if /sbin/ifconfig -l | /usr/bin/tr ' ' '\n' | /usr/bin/grep -Eq '^(ue|cdce|axe|axge|ure|mue|smsc)[0-9]'; then
    ok "USB Ethernet adapter present"
else
    note "no USB Ethernet adapter seen; without one there may be no web UI access"
fi

say ""
say "USB devices"
/usr/sbin/usbconfig list 2>/dev/null | /usr/bin/sed 's/^/  /' || note "usbconfig unavailable"

say ""
say "PCI devices"
if /usr/sbin/pciconf -l >/dev/null 2>&1; then
    /usr/sbin/pciconf -l | /usr/bin/awk '{print "  " $1}' | /usr/bin/head -40
    if /usr/sbin/pciconf -l | /usr/bin/grep -q 'chip=0x708011ab'; then
        ok "Armada NPU (11ab:7080) present"
        if /sbin/kldstat -q -n xgs_armada 2>/dev/null; then
            ok "xgs_armada driver loaded"
        else
            say "  xgs_armada driver not loaded yet"
        fi
    else
        note "no Armada NPU (11ab:7080): the xgs_armada driver does not apply"
    fi
    kver=$(/sbin/sysctl -n kern.osreldate 2>/dev/null)
    if [ "${kver}" = "1600018" ]; then
        ok "kernel version ${kver} matches the prebuilt module"
    else
        note "kernel version ${kver}: the prebuilt module is for 1600018 (pfSense CE 2.9.2)"
    fi
else
    note "pciconf found no PCI bus"
fi

say ""
say "Storage"
say "  $(/sbin/sysctl -n kern.disks 2>/dev/null)"

say ""
say "Network access"
if /usr/bin/host -W 3 pkg.pfsense.org >/dev/null 2>&1; then
    ok "DNS resolves pkg.pfsense.org"
else
    note "DNS lookup of pkg.pfsense.org failed (set DNS in System > General Setup)"
fi

say ""
say "Done: ${warn} warning(s). Nothing was changed."
exit 0
