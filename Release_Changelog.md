# Release Changelog

2026 turtle2a &lt;354865938+turtle2a@users.noreply.github.com&gt;

Newest entries first. Release-level changes only.

## v1.1.0-alpha

- **NPU flow offload (fast path).** The NPU forwards established IPv4 TCP and UDP connections between its ports by itself; pfSense handles the start of each connection and the NPU carries the rest. On by default after `install.sh`. Tested on an XGS 126: iperf3 through the firewall and NAT at 941 Mbit/s in each direction while pfSense saw about 2 packets a second and its CPU was idle.
- Up to 8 connections are held by the NPU at a time (`hw.xgs_armada.fp_max_flows`); a connection is taken back when it ends or after 5 minutes unseen by pfSense.
- `scripts/npu-offload.sh status|enable|disable`: the switch (it applies from the next restart). The NPU status page has the same switch and lists the connections the NPU holds.
- `scripts/tests/npu-path-check.sh [seconds]`: says whether a running transfer takes the host path or the fast path.
- `npu-check.sh` and `npu-quick.sh` report the offload state.
- A reboot is enough to start a newly installed module; the full power-off is no longer asked for.
- Not tested: UDP, port forwards, several clients, more than 8 connections at once, long runs. Not offloaded: IPv6, fragments, traffic between two LAN ports.

## v1.0.0-alpha

- First release: `xgs_armada`, a FreeBSD driver for the Armada NPU (`11ab:7080`) of the XGS 126, ported from the Linux driver of the xgs126-armada-linux project. Prebuilt for pfSense CE 2.9.2.
- The 14 faceplate ports appear as `mvpN` interfaces; the module loads at start-up and the start-up waits for the ports.
- `install.sh`, `uninstall.sh`, `preflight.sh` (read-only check), `scripts/xgs-armada-module-ctl.sh` (recovery), and test scripts in `scripts/tests/`: `npu-check.sh` (health check), `npu-quick.sh` (throughput check), `xgs-collect.sh` (test record).
- LAN bridge page (`/xgs_lan_bridge.php`): several ports as one LAN with DHCP. Every ticked port carries clients. The page keeps its last settings and offers them again if the bridge is lost from the configuration.
- NPU status page (`/xgs_armada_status.php`): driver state, ports, live frame rates, idle poll setting, and a button that gathers a test record.
- Updates page (`/xgs_repo_update.php`) and `repo-update.sh`: not yet tested on this appliance.
- Tested on an XGS 126: WAN by DHCP, LAN bridge of 13 ports, NAT to the internet, iperf3 about 940 Mbit/s each way through the host. Open: an occasional one-second dip in the download direction.
- Not included: NPU flow offload, interrupts, jumbo frames. See [TODO.md](TODO.md).

Added after the first publication, not yet tested on an XGS 126:

- `uninstall.sh` also takes the `mvpN` ports out of the pfSense configuration (the LAN bridge, optional interfaces, WAN or LAN on an `mvpN` port, with their DHCP servers, rules, gateways and NAT rules), after saving a copy in `/root`, so the firewall does not stop at the next start-up. `--keep-config` leaves the configuration alone.
- Boot guard (`boot_guard/`, installed as `/etc/rc.custom_boot_early`): an assigned NPU port that is missing no longer stops the start-up at the interface assignment prompt.
- `repo-update.sh` says plainly when files changed by hand block an update, and how to set them aside.
- Updates page: new **Force update** button (`repo-update.sh --force`). When an update is blocked because files in the project folder were changed or added by hand, it sets them aside (git stash, nothing is deleted), then pulls and installs.
