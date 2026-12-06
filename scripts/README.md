<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Scripts

| Here | Contents |
| --- | --- |
| `xgs-armada-module-ctl.sh` | Recovery: driver off or on at start-up. Explained below. |
| `tests/` | Test scripts: [tests/README.md](tests/README.md). |

Run as root with `/bin/sh`; usage is at the top of each file.

On pfSense the network is set up in the web interface, not by scripts: ports are assigned under Interfaces > Assignments, the LAN bridge with its DHCP server on the [LAN bridge page](../lan_bridge/README.md), NAT and firewall rules under Firewall. So there are no port, NAT or DHCP scripts here as there are in the Linux project.

## Recovery: keep the driver from loading

| Run | What happens |
| --- | --- |
| `xgs-armada-module-ctl.sh status` | Shows whether the driver loads at start-up and whether it is loaded now. |
| `xgs-armada-module-ctl.sh disable` | The driver is not loaded at the next start-up. The `mvpN` ports are then missing: unassign them in pfSense first, or the start-up stops at the interface assignment prompt. |
| `xgs-armada-module-ctl.sh enable` | Puts it back. |

Only the `xgs_armada_load` line of `/boot/loader.conf.local` is changed, and a dated copy of the file is kept beside it. For one start-up only, without changing a file: stop at the loader prompt on the serial console and type `set xgs_armada_load=NO`, then `boot`.

`status` tested on an XGS 126; `disable` and `enable` not yet run on the appliance.

## The other scripts

| Script | What it does |
| --- | --- |
| `tests/npu-check.sh` | Health check of the driver. Read-only. |
| `tests/npu-quick.sh` | Host CPU and frame rates while iperf3 runs, with a verdict. Read-only. |
| `tests/xgs-collect.sh` | Gathers a full test record while a test runs. Read-only. |
| `../driver/install.sh` | Used by `install.sh`: checks the prebuilt module and puts it in `/boot/modules`. |

In the main folder: `install.sh`, `uninstall.sh`, `preflight.sh` (hardware check, changes nothing) and `repo-update.sh` (update from GitHub); see the [README](../README.md) and [Uninstall](../uninstall_readme.md).

See also [Port Layout](../Network%20and%20Ports/Port%20Layout.md).
