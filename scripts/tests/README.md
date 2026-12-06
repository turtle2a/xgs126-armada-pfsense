<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Test scripts

Run as root with `/bin/sh`; usage is at the top of each file. All are read-only: they change no setting on the firewall or the NPU. This driver has no NPU flow offload yet, so every figure is the host path.

## For users

`npu-quick.sh` and `xgs-collect.sh` need iperf3 running through the firewall while they run:

1. On the firewall: `/bin/sh npu-quick.sh 30 3`
2. When it prints READY, on a LAN host: `iperf3 -c <WAN-side iperf3 server> -t 30`

If the sending host uses the BBR congestion control, iperf3 shows a one-second dip about every 10 s. That is BBR, not the appliance. For a steady reading add `-C cubic` to the iperf3 command.

Traffic that starts on the firewall itself does not test forwarding: run the iperf3 client on a LAN host.

| Script | What it does |
| --- | --- |
| `npu-check.sh` | Health check: driver loaded, handshake, data path up, ports, drops, module checksum, loaded at start-up. Prints `RESULT: PASS` or `FAIL`. Run it before a test. |
| `npu-check.sh start` / `stop` | Saves the driver's counters, then shows what moved and a verdict. Put a test between the two. |
| `npu-quick.sh [seconds] [samples]` | Host CPU, frames a second in and out, drops, and a verdict. Default 30 s, 3 samples. |
| `xgs-collect.sh` | A full test record: system, driver, network, firewall, logs, and a once-a-second timeline of counters, rings and busiest threads. Leaves one `.tar.gz` in `/var/tmp/xgs-tests`. |

A record to attach to a report (tcsh is the root shell on pfSense, so settings go through `env`):

    env LABEL=mytest SECS=30 /bin/sh xgs-collect.sh

The same record can be started from the NPU status page (`/xgs_armada_status.php`, Collect). It holds addresses, hardware addresses and firewall rules of your firewall: remove them before you post any of it.

## Verdicts

| Verdict | Meaning |
| --- | --- |
| `PASS` | Traffic seen and the driver dropped nothing. |
| `FAIL` | The driver dropped frames; the line says how many and where. |
| `NO TRAFFIC` | Under 1000 frames a second: the test was not running, or not through the firewall. |

Status: all three tested on an XGS 126.
