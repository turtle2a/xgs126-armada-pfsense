# Install Requirements

2026 turtle2a &lt;354865938+turtle2a@users.noreply.github.com&gt;

For the XGS 126 (Armada NPU, PCI `11ab:7080`) with pfSense CE 2.9.2.

## Before you start

**Mandatory, before anything else:**

- **A USB Ethernet adapter** supported by FreeBSD. It is the only network port that works before the driver is installed, and it stays the management port afterwards.

  | | |
  | --- | --- |
  | Adapter used for all testing | ASIX AX88772A chipset, USB 2.0, 100 Mbit/s |
  | USB ID | `0b95:772a` |
  | FreeBSD driver | `axe` (in the pfSense kernel, nothing to install); the interface is `ue0` |

  FreeBSD supports far fewer adapters than Linux. Only the adapter above is tested. To see what an adapter is, plug it into a Linux PC and run `lsusb`.
- **A donor PC install.** pfSense CE is installed onto the drive in a donor PC (any x86-64 machine with a screen), and the USB adapter, the serial console and SSH are set up there, before the drive goes into the appliance. The drive can be the appliance's own drive in a USB holder, or a USB stick. The appliance has no video output, so this cannot be skipped.
- **A serial console cable** and a terminal program (PuTTY, minicom, screen) with two profiles, both 8N1 with no flow control: 38400 for the appliance BIOS, 115200 for pfSense.
- Internet access on the management network, for the pfSense upgrade and for fetching this project.

Nothing works without the first two.

## 1. Get pfSense CE onto the appliance (mandatory)

The XGS 126 has no video output, so the installer cannot be used on it directly. Use a donor PC (any x86-64 machine with a screen). This is the same method as for Linux on this appliance, and how the tested install was made.

**Step 1. Take the NVMe drive out of the appliance and put it in a USB NVMe caddy.** Another SSD or NVMe drive, or a USB stick, can be used in the same way.

**Step 2. Plug the caddy into the donor PC and install pfSense CE on the drive.**

- Start the donor PC from the pfSense CE installer USB stick and install onto the drive in the caddy.
- If the donor PC has disks of its own, check that the target shown is the drive in the caddy; unplugging the donor's own disks first is the safe way.

Then start the donor PC from the caddy drive and, still on the donor PC:

1. Plug in the USB Ethernet adapter and connect it to your management switch: see the [Network Schematic](../Network%20and%20Ports/Network%20Schematic%20Readme.md).
2. In the pfSense console menu, assign the adapter (`ue0`) as LAN and give it a fixed address with option 2 (Set interface(s) IP address). Use a fixed address on the management PC too. Fixed addresses work without a DHCP server and stay reachable as a failsafe.
3. From the management PC, open the web interface on that address. Under System > Advanced > Admin Access enable the serial terminal at 115200, make the serial console the primary console, and enable SSH. Under System > General Setup set DNS.
4. Check that the web interface and SSH answer over the adapter.

**Step 3. Fit the drive back into the appliance, plug in the USB Ethernet adapter and the serial cable, and power on.** The appliance is then reachable over the adapter and the serial console. Use the 38400 profile if you need the BIOS to choose the boot drive, then the 115200 profile for pfSense.

For testing, the drive can also stay in the USB caddy: plug the caddy into the appliance and it starts from it. Changing to another system is then easy: power off, pull one USB drive out and plug the other in.

To see the serial settings a running pfSense uses (read-only):

    /bin/kenv | /usr/bin/grep -i -E 'console|comconsole|boot_serial'

## 2. Bring pfSense to 2.9.2

The prebuilt module is for pfSense CE 2.9.2 only. If the installer image is older, upgrade in steps (System > Update, choosing the next release each time) until the version is 2.9.2. If the upgrade fails in the web interface, run it from SSH and restart after each step:

    pkg-static update -f
    pkg-static clean -ay; pkg-static install -fy pkg pfSense-repo pfSense-upgrade
    pkg-static upgrade -f
    /sbin/shutdown -r now

Check:

    /bin/cat /etc/version
    /sbin/sysctl -n kern.osreldate

The second line must print `1600018`. The driver's installer refuses any other value.

## 3. Get the project onto the appliance

Steps 2 and 3 can be done on the donor PC or on the appliance. Step 4, the driver's installer, only works on the appliance, where the NPU is.

Either on the firewall, with internet access through the USB adapter:

    pkg install -y git
    cd /home
    git clone https://github.com/turtle2a/xgs126-armada-pfsense.git

or clone it on another PC and copy the folder to `/home/xgs126-armada-pfsense` with SFTP. Only a `git clone` on the appliance supports the Updates page.

## 4. Install the driver

    cd /home/xgs126-armada-pfsense
    /bin/sh ./preflight.sh
    /bin/sh ./install.sh

`preflight.sh` is optional and changes nothing. Then power the appliance fully off and on (later restarts can be ordinary reboots), and go on with [What to expect](../README.md#what-to-expect) in the README.

## Take care

- Until a WAN port is assigned the appliance reaches the internet only through the USB adapter. Once a WAN is assigned, leave the adapter's interface without a gateway.
- To change an address from the console later, use option 2. Option 1 (Assign Interfaces) drops every interface it is not told about: the WAN, the LAN ports and a LAN bridge.
- Keep the serial console to hand whenever you change interface assignments.
