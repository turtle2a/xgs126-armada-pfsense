# TODO

2026 turtle2a &lt;354865938+turtle2a@users.noreply.github.com&gt;

- NPU flow offload: not ported. All traffic goes through the host CPU.
- Download direction: an occasional dip of about a second in an iperf3 run, with retransmits (three of seven runs); cause not found. Check first whether it is the sender's BBR congestion control (`iperf3 -C cubic`), as seen on Linux.
- Interrupts (MSI-X) in place of polling.
- Jumbo frames: port MTU is fixed at 1500.
- Per-address unicast and multicast receive filters.
- Action on a missed NPU keep-alive.
- Media and speed reporting per port (`ifconfig` shows no media line).
- Test the SFP ports F1 and F2 with a module, VLANs, IPv6, several clients, long runs.
- Test a restart after `uninstall.sh` (the removal itself is tested), the Updates page and `repo-update.sh` on the appliance.
- Test whether an ordinary reboot is enough straight after installing a new module (only a full power-off is tested there).
- NPU status page: add the offload switches and offload tests once the driver has offload.
- Test `scripts/xgs-armada-module-ctl.sh disable` and `enable` on the appliance.
- Build instructions for other pfSense versions (`fetch-sources.sh`, `driver/Makefile`).
- Other Armada models: none tested.
