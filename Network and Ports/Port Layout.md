# Port layout

2026 turtle2a &lt;354865938+turtle2a@users.noreply.github.com&gt;

Port numbers are the numbers printed on the faceplate of the XGS 126.

The installer adds the driver only. It assigns no roles and no addresses: every `mvpN` port is an unassigned interface until you set it up in pfSense or tick it on the LAN bridge page. A port's LED stays dark until then.

| Faceplate port | pfSense name | Role |
| --- | --- | --- |
| Port 1 | `mvp6` | None until assigned |
| Port 2 | `mvp7` | None until assigned |
| Port 3 | `mvp8` | None until assigned |
| Port 4 | `mvp9` | None until assigned |
| Port 5 | `mvp10` | None until assigned |
| Port 6 | `mvp11` | None until assigned |
| Port 7 | `mvp12` | None until assigned |
| Port 8 | `mvp13` | None until assigned |
| Port 9 | `mvp1` | None until assigned |
| Port 10 | `mvp3` | None until assigned |
| Port 11 | `mvp4` | None until assigned |
| Port 12 | `mvp2` | None until assigned |
| F1 (SFP) | `mvp15` | Not tested |
| F2 (SFP) | `mvp14` | Not tested |
| USB Ethernet adapter | `ue0` | Management |

Internal, do not assign: `mvp0`, `mvp5`, `mvmgmt0`.

The names come from the NPU at start-up. To see them on your appliance:

    /sbin/sysctl -n dev.xgs_armada.0.status | /usr/bin/grep '^mvp'

Used in the tests: WAN on Port 10, a client on Port 2.
