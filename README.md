# XGS 126 pfSense CE Driver and Install Tools (Armada NPU)

2026 turtle2a &lt;354865938+turtle2a@users.noreply.github.com&gt;

A FreeBSD kernel driver, `xgs_armada`, for the Marvell Armada network processor (PCI `11ab:7080`) in the Sophos XGS 126, with the scripts and pages to install and use it on pfSense CE. It makes the faceplate ports usable in pfSense as ordinary interfaces named `mvpN`.

It is a port of the Linux driver in [xgs126-armada-linux](https://github.com/turtle2a/xgs126-armada-linux). For the larger OCTEON based models see [xgs-octeon-pfsense](https://github.com/turtle2a/xgs-octeon-pfsense).

This is not a Sophos, Netgate or Marvell product, and it is not supported by them. It is alpha software: use it on a test appliance, not on a firewall you depend on.

## Hardware Compatibility

| Appliance | NPU | Status |
| --- | --- | --- |
| XGS 126 | Armada, `11ab:7080` | Tested, pfSense CE 2.9.2 |
| Other Armada models (XGS 87, 107, 116, 136, 138 and the w variants) | Armada | Not tested |

The full list is in [docs/compatible-appliances.md](docs/compatible-appliances.md) and [appliances/](appliances/README.md).

The prebuilt module is for pfSense CE 2.9.2 only (`kern.osreldate` 1600018). The installer checks this and the module's checksum, and refuses to install on a mismatch.

## Status

Release `v1.0.0-alpha`. Tested on one XGS 126; see [Commissioning and Performance Results](Commissioning%20and%20Performance%20Results/README.md).

| Works | Result |
| --- | --- |
| All 14 faceplate ports appear as `mvpN`, link state and LEDs | Tested on Port 2 and Port 10 |
| Driver loads at start-up; the start-up waits for the ports | Tested |
| WAN by DHCP, LAN with DHCP server, NAT to the internet | Tested |
| LAN bridge page: several ports as one LAN | Tested with 13 ports, client on Port 2 |
| NPU flow offload (fast path): established TCP connections forwarded by the NPU | Tested: 941 Mbit/s each way with pfSense seeing about 2 packets a second, CPU idle |
| Throughput through the firewall and NAT, one TCP stream | about 940 Mbit/s each way, with offload on or off |

| Not there yet | |
| --- | --- |
| NPU flow offload beyond the tested case | Up to 8 connections at a time; UDP, port forwards, several clients and long runs are not tested; IPv6 and traffic between two LAN ports are not offloaded |
| Interrupts | The rings are polled (every 1 ms when idle) |
| Jumbo frames | Port MTU is fixed at 1500 |
| Per-address receive filters | Each open port takes all multicast |
| SFP ports F1 and F2 | Present, not tested with a module |
| VLANs, IPv6, long runs, more than one client | Not tested |
| Unloading the module | Not possible once the NPU is set up: restart instead |

## Before you start (mandatory)

- **A USB Ethernet adapter.** After pfSense is installed the appliance has no working network port until this driver is installed, and the adapter stays your management port afterwards. The adapter used for all testing has the ASIX AX88772A chipset (USB ID `0b95:772a`, FreeBSD driver `axe`, interface `ue0`). FreeBSD supports far fewer adapters than Linux: check yours before you start.
- **A donor PC install.** pfSense CE is installed onto the drive in a donor PC (any x86-64 machine with a screen), and the USB adapter, the serial console and SSH are set up there, before the drive goes into the appliance. This is the same method as for Linux on this appliance: the appliance's own NVMe drive in a USB caddy, or another drive or USB stick. The appliance has no video output, so this cannot be skipped.
- **A serial console cable** and a terminal program with two profiles: 38400 8N1 for the appliance BIOS, 115200 8N1 for pfSense.

Nothing works without the first two. The steps are in [docs/install-requirements.md](docs/install-requirements.md); the cabling is in [Network Schematic](Network%20and%20Ports/Network%20Schematic%20Readme.md).

## Install

1. On the donor PC, install pfSense CE onto the drive and bring it to 2.9.2: [docs/install-requirements.md](docs/install-requirements.md).
2. Still on the donor PC, set up the USB Ethernet adapter as the management interface with a fixed address, switch on the serial console and SSH, and check that the web interface and SSH answer on the adapter. Then move the drive to the appliance.
3. Get the project onto the appliance, in `/home/xgs126-armada-pfsense`:

       pkg install -y git
       cd /home
       git clone https://github.com/turtle2a/xgs126-armada-pfsense.git

   Or clone it on the donor PC and copy the folder over with SFTP.
4. Optional, changes nothing: `/bin/sh ./preflight.sh` reports what it finds.
5. Install, as root, from the project folder:

       /bin/sh ./install.sh

6. Restart: `/sbin/shutdown -r now`.

### What to expect

- The start-up pauses while the NPU starts (20 s to about a minute), then continues by itself.
- `/sbin/sysctl -n dev.xgs_armada.0.status` shows `datapath: stage=6` and `ports=16`.
- `/sbin/ifconfig -l` lists `mvmgmt0` and `mvp0` to `mvp15`. Leave `mvmgmt0`, `mvp0` and `mvp5` alone: they are internal.
- A port's LED stays dark until the port is assigned and enabled in pfSense, or is in the LAN bridge.

### Ports

| Faceplate | pfSense name |
| --- | --- |
| Port 1 to Port 8 | `mvp6` to `mvp13` |
| Port 9 | `mvp1` |
| Port 10 | `mvp3` |
| Port 11 | `mvp4` |
| Port 12 | `mvp2` |
| F1, F2 (SFP) | `mvp15`, `mvp14` |

More in [Port Layout](Network%20and%20Ports/Port%20Layout.md).

### Assign the ports

In the pfSense web interface, Interfaces > Assignments: pick the port for WAN, add ports for LANs, enable them. Changing assignments can cut your SSH session and change the default gateway: keep the serial console to hand, and leave the USB adapter's interface without a gateway.

### LAN bridge: one LAN with DHCP on several ports

pfSense serves DHCP only on an interface with an address, so by default each port is its own network. The page `https://<firewall>/xgs_lan_bridge.php` makes one LAN out of the ports you tick: a bridge with an address, a DHCP server and a pass rule, all in the pfSense configuration. See [lan_bridge/README.md](lan_bridge/README.md).

### NPU status and testing page

`https://<firewall>/xgs_armada_status.php` shows the driver's state, the ports, live frame rates and drops, lets you set the idle poll interval, and has a button that gathers a test record while you run a test. If you test this project, that record is the most useful thing to attach to a report. See [npu-status-testing/README.md](npu-status-testing/README.md).

### Test scripts

In `scripts/tests/`, all read-only: `npu-check.sh` (is the driver healthy), `npu-path-check.sh` (is a running transfer on the host path or the fast path), `npu-quick.sh` (host CPU and frame rates during an iperf3 run, with a verdict), `xgs-collect.sh` (a full test record). See [scripts/tests/README.md](scripts/tests/README.md) and, for the other scripts, [scripts/README.md](scripts/README.md).

### NPU flow offload (fast path)

`install.sh` switches it on. The NPU then forwards established connections between its ports by itself: pfSense handles the start of each connection (firewall rules, NAT, routing) and the NPU carries the rest, at full speed with the firewall's CPU idle. Up to 8 connections are held by the NPU at a time; the others go through pfSense as before.

    /bin/sh scripts/npu-offload.sh status
    /bin/sh scripts/npu-offload.sh disable      # off from the next restart
    /bin/sh scripts/npu-offload.sh enable

The NPU status page has the same switch and shows the connections the NPU holds. To see which path a running transfer takes:

    /bin/sh scripts/tests/npu-path-check.sh 20

Things to know while it is on:

- pfSense's own counters, traffic graphs and packet captures do not see the packets the NPU forwards.
- A firewall rule change does not reach a connection the NPU already holds until that connection ends or is taken back (after 5 minutes unseen by pfSense, by default).
- If something misbehaves, switch it off first and try again; then please report it with a test record.

### Updates

With a `git clone` install, `https://<firewall>/xgs_repo_update.php` shows the installed release and pulls a newer one. If it says the update is blocked (files in the project folder were changed or added by hand), press **Force update**: it sets those files aside in the git stash, deletes nothing, then pulls and installs. Not yet tested on this appliance.

## Boot loader

`install.sh` adds one line to `/boot/loader.conf.local`: `xgs_armada_load="YES"`. Optional settings are listed in [boot_loader/loader.conf.local](boot_loader/loader.conf.local).

**Recovery:** if the start-up hangs, stop at the loader prompt on the serial console and type `set xgs_armada_load=NO` then `boot`.

## Start-up commands (optional)

`startup_scripts/startup.sh` is optional and is not part of the tested setup. The installer does not install or run it, and the driver works without it. It is a per-interface option script (hardware offload options off on `mvpN`, `ue0`, `ix`, `igc`, `igb`, `em` and `lo0`) kept as an example.

To run it at boot it needs the pfSense **Shellcmd** package, which must be installed **first** (`pfSense-pkg-Shellcmd`, from System > Package Manager > Available Packages). Add an entry of type `shellcmd` with `/bin/sh` and the full path to the script. Without the package, run it by hand once the interfaces are up. Automation this way is untested.

## Boot guard

pfSense stops at start-up and asks for the interface assignment when an assigned interface is missing, and answering that drops the others. `install.sh` installs a small guard, `/etc/rc.custom_boot_early`, that makes an empty stand-in for an assigned `mvpN` port that is not there (driver removed, drive started in another appliance), so pfSense starts normally and you set things up afterwards in the web interface. See [boot_guard/README.md](boot_guard/README.md).

## Uninstall

    /bin/sh ./uninstall.sh

It also takes the `mvpN` ports out of the pfSense configuration (the LAN bridge, optional interfaces on `mvpN` ports, their DHCP servers and rules), after saving a copy in `/root`, so the firewall does not wait for them at the next start-up. WAN or LAN on an `mvpN` port is taken out too, as long as an interface on another port is left to start with; the firewall then has no WAN until you assign one. See [uninstall_readme.md](uninstall_readme.md).

## Vulnerabilities

See [vulnerabilities/docs/vulnerability-mitigation.md](vulnerabilities/docs/vulnerability-mitigation.md).

## Layout

| Path | Content |
| --- | --- |
| `driver/` | `xgs_armada.c`, the prebuilt module with its checksum and kernel version, `install.sh` |
| `scripts/` | `npu-offload.sh` (NPU offload on or off), `xgs-armada-module-ctl.sh` (recovery: driver off or on at start-up) and `tests/`: `npu-check.sh` (health check), `npu-path-check.sh` (host path or fast path), `npu-quick.sh` (throughput check), `xgs-collect.sh` (test record) |
| `install.sh`, `uninstall.sh`, `uninstall_config.php`, `preflight.sh` | install, remove (with its configuration clean-up), read-only check |
| `lan_bridge/` | the LAN bridge page |
| `repo_update/`, `repo-update.sh` | the Updates page and its script |
| `boot_loader/` | loader settings |
| `boot_guard/` | keeps pfSense from stopping at start-up when an assigned NPU port is missing |
| `startup_scripts/` | optional per-interface option script, an example |
| `Network and Ports/` | port table and cabling during installation |
| `Commissioning and Performance Results/` | test and throughput results of the bring-up; the captured output is in `results/` |
| `npu-status-testing/` | the NPU status, control and testing page |
| `docs/`, `appliances/` | requirements and the appliance list |
| `vulnerabilities/` | known risks and what is done about them |
| `fetch-sources.sh` | fetches the kernel sources for building the module yourself |

## TODO

See [TODO.md](TODO.md).

## License

GPL-2.0. See [LICENSE](LICENSE), [Credits](Credits.md) and [Contributions](Contributions.md).
