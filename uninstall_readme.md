# Uninstall

2026 turtle2a &lt;354865938+turtle2a@users.noreply.github.com&gt;

`uninstall.sh` removes what `install.sh` put on the firewall.

> **Status:** tested on an XGS 126 up to the restart: everything listed below was removed, and `install.sh` put it back. The configuration clean-up is new and checked off the appliance only, and the restart without the driver is not tested. Take a pfSense configuration backup first.

## Before you start

- The `mvpN` ports disappear once the driver is removed, so the script also takes them out of the pfSense configuration: see below.
- Use the serial console or the USB Ethernet adapter, not an `mvpN` port.
- If WAN is on an `mvpN` port it is taken out too, and the firewall has no internet connection afterwards until you assign a WAN again.

## Run

As root on the firewall, from the project folder:

    /bin/sh ./uninstall.sh

`--yes` skips the confirmation. `--keep-config` leaves the pfSense configuration alone. Then power the appliance off and on.

## What is removed

| Item | Action |
| --- | --- |
| `/boot/modules/xgs_armada.ko`, `xgs_armada.ko.previous` | deleted |
| `/boot/loader.conf.local` | only the `xgs_armada_load` and `hw.xgs_armada.*` lines; a dated copy is kept beside it |
| `/usr/local/etc/xgs_armada.path` | deleted |
| `/etc/rc.custom_boot_early` | deleted, if it is this project's boot guard |
| `/usr/local/www/xgs_lan_bridge.php`, `xgs_repo_update.php`, `xgs_armada_status.php` | deleted |
| `/usr/local/etc/xgs_lan_bridge.json` | deleted (the bridge page's kept settings) |

The module stays loaded until the power-off.

## The pfSense configuration

Once the driver is gone the `mvpN` ports no longer exist, and pfSense stops at start-up to ask for interface assignment if any is still in its configuration. So the script also takes them out (`uninstall_config.php`), after copying the configuration to `/root/config.xml.xgs-uninstall-<date>`:

| Taken out of the configuration | |
| --- | --- |
| The LAN bridge made on the LAN bridge page | its interface `XGSLAN`, the member interfaces `XGSLANP<n>`, its DHCP server, its firewall rule, its bridge filter settings and its start-up command |
| Optional interfaces (OPTn) on `mvpN` ports | with their DHCP servers and firewall rules |
| `mvpN` ports in bridges you made yourself | the port is taken out; a bridge left with no member is removed with its interface |
| VLANs on `mvpN` ports | with the interfaces on them |
| WAN or LAN on an `mvpN` port | with its gateway, firewall rules and NAT rules (see below) |

WAN or LAN on an `mvpN` port is taken out in the same way, with its gateway, its firewall rules and its NAT rules, as long as one interface on another port (the USB Ethernet adapter, for example) is left for pfSense to start with. The firewall then has no WAN until you assign one (Interfaces > Assignments). If no interface on another port would be left, WAN and LAN stay, the script says so, and pfSense will ask for the assignment on the console at the next start-up.

To see what would be taken out, without changing anything:

    /usr/local/bin/php -f uninstall_config.php mvp --dry-run

To put the configuration back: Diagnostics > Backup & Restore > Config History, or restore the copy in `/root`.

## What is not removed

- Everything in the pfSense configuration that is not on an `mvpN` port.
- Other lines in `/boot/loader.conf.local`.
- Packages you installed (`git`, `iperf3`).
- A Shellcmd entry for `startup_scripts/startup.sh`, if you added one: delete it in the GUI.
- The project folder.
