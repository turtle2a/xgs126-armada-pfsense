# Tunables used for testing, and for high performance

SPDX-License-Identifier: GPL-2.0

2026 turtle2a &lt;354865938+turtle2a@users.noreply.github.com&gt;

These are the pfSense settings that were changed from their defaults for all the test runs in the [commissioning and performance results](../Commissioning%20and%20Performance%20Results/README.md), on an appliance with no IDS. They are recommended for high performance under load from many users and streams. They are not set by `install.sh` and the driver does not need them; they are listed so the results can be repeated, and anyone who wants them can set them by hand: the first table under System > Advanced > System Tunables, the second in `/boot/loader.conf.local` (read at the next boot). Back up the pfSense configuration first (Diagnostics > Backup & Restore). Their effect has not been measured one by one.

System > Advanced > System Tunables:

| Tunable | Default | Used |
| --- | --- | --- |
| `hw.intr_storm_threshold` | 0 | 1500 |
| `net.inet.ip.intr_queue_maxlen` | 1000 | 3096 |
| `kern.ipc.maxsockbuf` | 4262144 | 1100231784 |
| `net.inet.tcp.sendbuf_max` | 8388608 | 16777216 |
| `net.inet.tcp.recvbuf_max` | 8388608 | 16777216 |
| `net.inet.tcp.sendspace` | 65228 | 2097152 |
| `net.inet.tcp.recvspace` | 65228 | 4194304 |
| `net.inet.udp.recvspace` | 42080 | 12848576 |
| `kern.random.fortuna.minpoolsize` | 64 | 192 |
| `kern.random.harvest.mask` | 351 | 292 |

Boot loader file:

| Tunable | Default | Used |
| --- | --- | --- |
| `net.isr.maxthreads` | 4 | -1 (one per CPU) |
| `net.isr.defaultqlimit` | 256 | 2048 |
| `net.inet.tcp.soreceive_stream` | 0 | 1 |
| `net.inet.tcp.syncache.bucketlimit` | | 100 |

Change the socket buffer settings together: `net.inet.udp.recvspace` and the TCP sizes must not be larger than `kern.ipc.maxsockbuf`, or new sockets on the firewall fail.
