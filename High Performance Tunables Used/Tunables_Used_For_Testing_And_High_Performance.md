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



| Tunable | Default | Used |

net.isr.bindthreads="1"  | 0 | 1 |


* Only benefits Armada NPU Appliance tested (xgs126) ,works in conjunction with net.isr.maxthreads="-1"


* With the standard pfsense install this is not enabled.


# Bind Threads OFF ;

[ ID] Interval           Transfer     Bitrate         Retr

[  5]   0.00-20.00  sec  1.84 GBytes   792 Mbits/sec   40             sender

[  5]   0.00-20.00  sec  1.84 GBytes   790 Mbits/sec                  receiver


# Bind Threads OFF ; Multi Thread - 10 Threads ;


[ ID] Interval           Transfer     Bitrate         Retr

[  5]   0.00-20.00  sec  2.16 GBytes   928 Mbits/sec   16             sender

[  5]   0.00-20.00  sec  2.16 GBytes   927 Mbits/sec                  receiver



# Bind Threads ON ;

[ ID] Interval           Transfer     Bitrate         Retr

[  5]   0.00-20.00  sec  2.13 GBytes   913 Mbits/sec   18             sender

[  5]   0.00-20.00  sec  2.12 GBytes   912 Mbits/sec                  receiver



# Bind Threads ON ; Multi Thread - 10 Threads ;


[ ID] Interval           Transfer     Bitrate         Retr

[  5]   0.00-20.00  sec  2.19 GBytes   940 Mbits/sec    0             sender

[  5]   0.00-20.00  sec  2.19 GBytes   939 Mbits/sec                  receiver



* net.isr.bindthreads="1" tested on the Octeon xgs2300 appliance with currently developed driver ,results indicated a degraded performance outcome.

 
# UDP Performance - Bind threads ON/OFF


* Note trade-off and orthogonal results compared with tcp results.


# BIND THREADS - ON ;

-Shapers on (lan and wan) ,IDS both on 


iperf3 -c 10.10.10.2 -B 192.168.1.10 -p 5201 -t 10 -u -R P 10 -C cubic

[ ID] Interval           Transfer     Bitrate         Jitter    Lost/Total Datagrams
 
- - - - - - - - - - - - - - - - - - - - - - - - -
[ ID] Interval           Transfer     Bitrate         Jitter    Lost/Total Datagrams
[  5]   0.00-10.00  sec  1.25 MBytes  1.05 Mbits/sec  0.000 ms  0/906 (0%)  sender
[  5]   0.00-10.00  sec  1.25 MBytes  1.05 Mbits/sec  0.025 ms  0/906 (0%)  receiver

iperf Done.



# BIND THREADS - OFF ;


-Shapers On (lan and wan) ,IDS both on


iperf3 -c 10.10.10.2 -B 192.168.1.10 -p 5201 -t 10 -u -R P 10 -C cubic

Reverse mode, remote host 10.10.10.2 is sending


[ ID] Interval           Transfer     Bitrate         Jitter    Lost/Total Datagrams
 
- - - - - - - - - - - - - - - - - - - - - - - - -
[ ID] Interval           Transfer     Bitrate         Jitter    Lost/Total Datagrams
[  5]   0.00-10.00  sec  1.25 MBytes  1.05 Mbits/sec  0.000 ms  0/906 (0%)  sender
[  5]   0.00-10.00  sec  1.25 MBytes  1.05 Mbits/sec  0.005 ms  0/906 (0%)  receiver

iperf Done.

