# NPU status, control and testing page

2026 turtle2a &lt;354865938+turtle2a@users.noreply.github.com&gt;

`xgs_armada_status.php` is a pfSense page (URL `/xgs_armada_status.php`, privilege "Status: XGS NPU (Armada)"). `install.sh` copies it to `/usr/local/www/`.

Sections:

- **Coprocessor**: driver and build, handshake, data path stage, ports, frames received and sent, drops. The heading says "all up" or lists what is wrong.
- **Live frame rates**: frames a second received from and sent to the NPU and dropped, with the highest rate seen, refreshed every second. There is no Mbit/s figure: the driver keeps no byte counters. A full 1 Gbit/s TCP stream is about 90,000 frames a second.
- **Ports**: faceplate name, interface, the pfSense interface it is assigned to, and whether it is open, has link and is promiscuous.
- **Control and testing**:
  1. Idle poll interval, 1 to 100 ms, set live (until the next restart).
  2. Test record: press Collect, then start your test. It runs `scripts/tests/xgs-collect.sh` for the seconds given and leaves `xgs_collect_<label>_<date>.tar.gz` in `/var/tmp/xgs-tests`. The record holds addresses and firewall rules of the firewall: remove them before you post any of it.
- **Recent test records**: the newest 6 files in `/var/tmp/xgs-tests`.
- **Diagnostics**: the driver's status as it reports it.

NPU flow offload is not in this driver yet, so the page has no offload switches or offload tests. They belong here once it is ported; contributions are welcome.

Status: the page and its display are tested on an XGS 126; the Set and Collect buttons are not yet.

## From the shell

The driver reports its state in one sysctl:

    /sbin/sysctl -n dev.xgs_armada.0.status

| Line | Meaning |
| --- | --- |
| `build=` | build of the loaded module, handshake and heartbeat state |
| `mvmgmt:` | the control link to the NPU |
| `datapath:` | `stage=6` and `err=0` when everything is up; `ports=`; frame counters `rx`, `tx`, and the drop counters `rx_notag`, `rx_down`, `rx_badcookie`, `tx_drop` |
| `boot_hold=` | 1 while the start-up is still waiting for the ports |
| `rxqN:`, `txq:` | ring positions and frames per receive queue |
| `mvpN:` | per port: faceplate name, `open`, `promisc`, `link` |

Messages from the driver:

    /sbin/dmesg | /usr/bin/grep xgs_armada

The idle poll interval can be changed live (default 1 ms):

    /sbin/sysctl hw.xgs_armada.poll_idle_ms=1
