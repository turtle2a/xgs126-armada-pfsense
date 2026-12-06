# Commissioning and performance results

SPDX-License-Identifier: GPL-2.0

Results of the first bring-up of the `xgs_armada` driver on a Sophos XGS 126 running pfSense CE 2.9.2 (kernel `kern.osreldate` 1600018), 6 December 2026. Each stage was a separate build of the module, loaded on the appliance and tested before the next stage was written. Hostnames, hardware addresses and site addresses are removed or replaced; the files in `results/` are treated the same way.

Test set-up: management over a USB Ethernet adapter, WAN on Port 10 (`mvp3`) by DHCP, a Linux client on Port 2 (`mvp7`), an iperf3 server on the WAN side.

## Acceleration and performance at a glance

| | Result |
| --- | --- |
| NPU flow offload (acceleration) | **Not available: 0% of traffic is forwarded by the NPU.** The driver does not switch it on; it is not ported yet. |
| Path taken by traffic | Host CPU, 100%. Measured: about 88,000 frames a second each way pass through the host during a full-rate iperf3 run, which is every frame of the stream. |
| Throughput through the firewall and NAT, one TCP stream | **Pass:** about 940 Mbit/s each way (942 up, 941 and 943 down over 20 s) |
| Host CPU at that rate | About 11% over all four cores; busiest core 16 to 33%; the driver's thread up to 40% of one core |
| Frames dropped by the driver at that rate | **Pass:** 0 on transmit, 0 on receive |
| Check scripts | **Pass:** `npu-check.sh` all ok; `npu-quick.sh` verdict PASS (host path, no drops) |
| Open | An occasional dip of about a second in the download direction, three of seven runs; cause not found |

For comparison, the Linux driver for the same appliance, with the NPU fast path on, gives about 942 Mbit/s with the host CPU idle. Here the rate is the same and the host does the work.

## Summary by stage

| Stage | What was added | Test | Result |
| --- | --- | --- | --- |
| p1 | Attach to the NPU, handshake, heartbeat | Module loads; status shows handshake done and the heartbeat counting | Pass |
| p2 | Control link to the NPU (`mvmgmt0`) | Link comes up; frames arrive from the NPU | Pass |
| p3 | Data queues, port agent, 16 port interfaces | Ports appear with faceplate names; a cabled port brought up shows `active` and lights its LED | Pass |
| p3 | (same build) | Ping from a port to the WAN gateway | Fail: frames sent, none received |
| p4 | Port registration with the NPU at each port's open | Ping from Port 10 to the WAN gateway | Pass: 10 of 10 |
| p5 | Loading at start-up; the start-up waits for the ports | Full power-off and on with nothing loaded by hand | Pass: ports present 21 s into the hold, no assignment prompt |
| p5 | Idle poll interval 1 ms (was 10 ms) | Ping from Port 10 to the WAN gateway | Pass: 0.6 to 1.0 ms (was 1.6 to 10 ms) |
| p5 | LAN bridge page | Bridge of 13 ports made by the page; client on Port 2 (not the first port) | Pass: DHCP lease, ping to the WAN gateway 2 ms, ping to a public address 5 to 6 ms through NAT |
| p5 | Throughput through the firewall and NAT | iperf3, one TCP stream, 10 s, client on Port 2 to the server on the WAN side | Pass with a fault: 857 Mbit/s up, 884 Mbit/s down, 846 of 2.29 million frames dropped on transmit (0.04%) |
| p6 | Transmit slots 64 to 1024 | The same iperf3 runs | Pass for the drops: 0 of 2.41 million frames dropped on transmit. 942 Mbit/s up with 0 retransmits; 843 Mbit/s down with one 1 s dip and 1949 retransmits (open fault) |
| p6 | Ordinary reboot | `shutdown -r now`, nothing done by hand | Pass: driver at stage 6 with 16 ports, management address, WAN lease and bridge all back |
| p6 | Test scripts `npu-check.sh`, `npu-quick.sh`, module control `status` | Run on the appliance during two download runs | Pass: check all ok; about 88,000 frames a second each way at 11% host CPU over all cores, no drops ([log](results/scripts_1206_1233.txt)) |
| p6 | NPU status page | Opened on the appliance | Pass: "all up", counters, live rates and all 16 port rows correct; Set and Collect buttons not tried |
| p6 | `uninstall.sh`, then `install.sh` | Run on the appliance, no restart in between | Pass: module, loader lines, path file, three pages and kept bridge settings removed, dated copy of the loader file kept, warning for 13 ports still assigned; reinstall put everything back |
| p6 | LAN bridge page keeps its last settings | Apply with 12 ports, then read the settings file | Pass |

## Details

### Ports

The driver lists 16 ports. Fourteen are on the faceplate; `mvp0` and `mvp5` are internal and are not offered by the LAN bridge page.

| Faceplate | Interface |
| --- | --- |
| Port 1 to Port 8 | `mvp6` to `mvp13` |
| Port 9 | `mvp1` |
| Port 10 | `mvp3` |
| Port 11 | `mvp4` |
| Port 12 | `mvp2` |
| F1 | `mvp15` |
| F2 | `mvp14` |

A port's LED stays dark until its interface is brought up, by assigning and enabling it in pfSense or by the LAN bridge page.

### Start-up (p5)

```
xgs_armada0: boot hold released after 21 s: port interfaces created
datapath: stage=6 err=0 () giu_ready=1 giu_link=1 ... enabled=1 nwa_ready=1 ports=16
```

### LAN bridge (p5)

Member `mvp7` after the page's Apply:

```
mvp7: flags=1008943<UP,BROADCAST,RUNNING,PROMISC,SIMPLEX,MULTICAST,LOWER_UP> metric 0 mtu 1500
    status: active
mvp7: tag=0x8200 Port2 ext open=1 promisc=1 link=1 lif=1(0/0)
```

### Throughput (p5)

```
[ ID] Interval           Transfer     Bitrate         Retr
[  5]   0.00-10.00  sec  1022 MBytes   857 Mbits/sec  237             sender
[  5]   0.00-10.00  sec  1018 MBytes   854 Mbits/sec                  receiver

Reverse mode
[  5]   0.00-10.00  sec  1.03 GBytes   884 Mbits/sec  146             sender
[  5]   0.00-10.00  sec  1.03 GBytes   881 Mbits/sec                  receiver
```

```
datapath: stage=6 err=0 () ... rx=2294121 rx_notag=0 rx_down=0 rx_badcookie=0 tx=2293285 tx_drop=846
```

### Throughput (p6)

```
[ ID] Interval           Transfer     Bitrate         Retr
[  5]   0.00-10.00  sec  1.10 GBytes   942 Mbits/sec    0             sender
[  5]   0.00-10.00  sec  1.09 GBytes   939 Mbits/sec                  receiver

Reverse mode
[  5]   6.00-7.00   sec   112 MBytes   941 Mbits/sec
[  5]   7.00-8.00   sec  4.62 MBytes  38.7 Mbits/sec
[  5]   8.00-9.00   sec   100 MBytes   844 Mbits/sec
[  5]   0.00-10.00  sec  1006 MBytes   843 Mbits/sec  1949             sender
[  5]   0.00-10.00  sec  1001 MBytes   839 Mbits/sec                  receiver
```

```
datapath: stage=6 err=0 () ... rx=2408533 rx_notag=0 rx_down=0 rx_badcookie=0 tx=2408645 tx_drop=0
```

Open fault: in three of the first five runs in the download direction, one interval dropped for about a second, with retransmits. The driver's counters showed no drop. It did not come back in two later 20 s runs:

```
[  5]   0.00-20.00  sec  2.19 GBytes   941 Mbits/sec   23             sender
[  5]   0.00-20.00  sec  2.20 GBytes   943 Mbits/sec   26             sender
```

In those two runs every second was between 928 and 941 Mbit/s, about 90,000 frames a second each way, with the driver's thread at up to 40% of one core and the network stack's at up to 37%. Timelines: [results/](results/). The cause of the earlier dips is not found.

All traffic in these runs went through the host: this build does not program the NPU's flow offload.

## Notes from commissioning

- Changing interface assignments in pfSense cut the SSH session on the USB adapter and left the firewall without a default route until the gateway was set again. Keep the serial console to hand when assigning ports.
- Each new build of the module was started with a full power-off and on. An ordinary reboot (`shutdown -r`) with the module already installed was tested once: the driver, the management port, the WAN lease and the LAN bridge all came back by themselves.
- Not yet tested: the SFP ports F1 and F2 with a module fitted, more than one client, IPv6, VLANs, long runs.

## Results files

`results/` holds extracts of captures made on the appliance with `scripts/tests/xgs-collect.sh` (per-second counters, ring state, busiest threads), with the same details removed.
