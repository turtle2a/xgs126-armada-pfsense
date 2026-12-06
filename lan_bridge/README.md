<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# XGS LAN bridge page

`xgs_lan_bridge.php` is a pfSense page (URL `/xgs_lan_bridge.php`, privilege
"Interfaces: XGS LAN bridge"). `install.sh` copies it to `/usr/local/www/`.

pfSense serves DHCP only on an interface that has an address, and each
hardware port would need its own subnet. This page puts the NPU ports you
choose into one bridge. The bridge has the address and the DHCP server, so a
client on any of those ports gets an address from the same LAN.

## Install

The page comes with the project. On the firewall, as root:

- New install: follow [Install](../README.md#install) in
  the main README; `/bin/sh ./install.sh` copies the page with everything
  else.
- Existing install, from the project folder (a git clone):

      /usr/local/bin/git pull
      /bin/sh ./install.sh

- Only the page, leaving the driver as it is:

      /usr/bin/install -m 0644 lan_bridge/xgs_lan_bridge.php /usr/local/www/

There is no menu entry: open it by its address,
`https://<firewall>/xgs_lan_bridge.php`. The `admin` user can open it; for
another user add the privilege "Interfaces: XGS LAN bridge" (System > User
Manager).

To remove it: **Remove the bridge** on the page first, then
`/bin/rm /usr/local/www/xgs_lan_bridge.php`, or run `uninstall.sh`.

## Use

1. Open `https://<firewall>/xgs_lan_bridge.php`.
2. Tick the ports that go to clients; they are shown by faceplate name,
   for example `Port 2 (mvp7)`. A port already used by
   another pfSense interface (the WAN, for example) is greyed out.
3. Set the bridge address (default `10.4.4.10/28`) and the DHCP range
   (default `10.4.4.1` to `10.4.4.9`), or untick the DHCP server.
4. Press **Apply**. It takes some seconds.

**Remove the bridge**, or Apply with no port ticked, takes out what the page
made and nothing else.

## What to expect afterwards

After Apply, and after every reboot, pfSense shows what the page made:

- each ticked port as an interface `XGSLANP<n>` (for example `XGSLANP2` for
  `mvp7`), enabled, with no address;
- the bridge under Interfaces > Bridges, and as the interface `XGSLAN` with
  the address;
- the same in the console menu and under Status > Interfaces.

You do not need to set these up in Interfaces > Assignments: the page has
done it. Leave the `XGSLANP<n>` interfaces as they are.

Still yours to set up, as on any pfSense install:

- **Outbound NAT.** Check Firewall > NAT > Outbound. In manual mode, add a
  rule for the bridge's subnet (`10.4.4.0/28` by default) out of the WAN;
  the page shows a reminder. Automatic mode is expected to cover the new
  subnet by itself; the test box used manual mode, so that is not tested.
- **Firewall rules.** The page adds one pass rule on `XGSLAN` so its
  clients can reach anywhere. Add, tighten or remove rules on the `XGSLAN`
  tab (Firewall > Rules) as you would for any LAN. The member interfaces
  need no rules.

## What Apply writes

All of it goes into the pfSense configuration, so the firewall, NAT and the
DHCP server know the bridge and it is rebuilt at every start-up:

| Item | In pfSense |
| --- | --- |
| Each ticked port | interface `XGSLANP<n>`, enabled, no address |
| The bridge | Interfaces > Bridges, description "XGS LAN bridge" |
| The LAN | interface `XGSLAN` on the bridge, with the address |
| DHCP server | Services > DHCP Server > XGSLAN, with the range |
| Firewall rule | on XGSLAN: its clients to anywhere, "XGS LAN bridge: clients out" |
| Bridge address | the first ticked port's MAC, stored on XGSLAN and set again by a start-up command marked "XGS LAN bridge" |
| System tunables | `net.link.bridge.pfil_member=0`, `net.link.bridge.pfil_bridge=1` (filter on the bridge, not on each member), unless already set |

More settings (DNS servers, lease time, more rules) are on the usual pfSense
pages under the interface XGSLAN. Outbound NAT covers the bridge's subnet in
automatic mode; in manual mode add a rule yourself.

The configuration is copied to `/root/xgs-lan-bridge-config-<date>.xml`
before every change; the newest 5 are kept. The management port and the WAN
are never offered and never changed.

## Take care

- Every ticked port carries clients: the driver opens bridge members fully.
  The bridge takes the first ticked port's hardware address, so clients keep
  the same gateway address across restarts.
- The page keeps the last applied settings in
  `/usr/local/etc/xgs_lan_bridge.json`. The console menu's Assign Interfaces
  (option 1) drops every interface it is not told about, the bridge with
  them. Open the page afterwards: it shows the earlier settings filled in,
  and Apply makes the bridge again. To change only an address from the
  console use option 2.
- Tick only ports that go to clients. Two ticked ports cabled to the same
  switch make a loop, and the page does not switch spanning tree on.
- A ticked port cabled to another network joins that network to the bridge,
  with its DHCP server.
- The address must not overlap another interface's subnet; the page refuses
  it, and a DHCP range that is outside the subnet or holds the bridge's own
  address.

Status: tested on an XGS 126 with 13 ports in the bridge and a client on Port 2; the kept settings are under test.
