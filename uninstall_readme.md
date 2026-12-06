# Uninstall

2026 turtle2a &lt;354865938+turtle2a@users.noreply.github.com&gt;

`uninstall.sh` removes what `install.sh` put on the firewall.

> **Status:** tested on an XGS 126 up to the restart: everything listed below was removed, and `install.sh` put it back. The restart without the driver is not tested. Take a pfSense configuration backup first.

## Before you start

- The `mvpN` ports disappear once the driver is removed. If a pfSense interface is still assigned to one, the next start-up stops at the interface assignment prompt. Unassign them first; the script warns if any are left.
- Use the serial console or the USB Ethernet adapter, not an `mvpN` port.
- If you made a LAN bridge on the LAN bridge page, remove it there first (**Remove the bridge**).

## Run

As root on the firewall, from the project folder:

    /bin/sh ./uninstall.sh

`--yes` skips the confirmation. Then power the appliance off and on.

## What is removed

| Item | Action |
| --- | --- |
| `/boot/modules/xgs_armada.ko`, `xgs_armada.ko.previous` | deleted |
| `/boot/loader.conf.local` | only the `xgs_armada_load` and `hw.xgs_armada.*` lines; a dated copy is kept beside it |
| `/usr/local/etc/xgs_armada.path` | deleted |
| `/usr/local/www/xgs_lan_bridge.php`, `xgs_repo_update.php`, `xgs_armada_status.php` | deleted |
| `/usr/local/etc/xgs_lan_bridge.json` | deleted (the bridge page's kept settings) |

The module stays loaded until the power-off.

## What is not removed

- The pfSense configuration, including interface assignments and a LAN bridge.
- Other lines in `/boot/loader.conf.local`.
- Packages you installed (`git`, `iperf3`).
- A Shellcmd entry for `startup_scripts/startup.sh`, if you added one: delete it in the GUI.
- The project folder.
