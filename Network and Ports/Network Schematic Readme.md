# Network schematic during installation (recommended)

2026 turtle2a &lt;354865938+turtle2a@users.noreply.github.com&gt;

See the [README](../README.md) for the requirements and the steps. The ports are listed in [Port Layout](Port%20Layout.md).

```
  management PC ----+
                    |
              [ LAN switch ]         management network, not the internet
                    |
        +-----------+------------------------------+
        |  USB Ethernet adapter (ue0)              |
        |                                          |
        |  XGS 126 (Armada NPU), pfSense CE        |
        |                                          |
        |  serial console ---- PC with a terminal  |
        |  faceplate ports (mvpN): no role until   |
        |  you assign them in pfSense              |
        +------------------------------------------+
```

- The appliance has no video output: install pfSense CE onto the drive in a donor PC and set up the USB Ethernet adapter, the serial console and SSH there before the drive goes into the appliance (mandatory).
- In the appliance only the USB Ethernet adapter works until the driver is installed. Give it a fixed address (not DHCP) in the pfSense console menu and use it for the web interface, SSH and copying the project over. Leave its gateway empty once a WAN port is assigned.
- Give the management PC a fixed address in the same network too.
- Connect the adapter to a switch on the network you use for management. Do not put it on a live internet (WAN) connection.
- The faceplate ports appear as `mvpN` only after the driver is installed and the appliance has been powered off and on. Connect a WAN only after you have assigned the port and set its firewall rules in pfSense.
- To change the adapter's address later use console menu option 2 (Set interface(s) IP address). Option 1 (Assign Interfaces) drops every interface it is not told about: the WAN, the LAN ports and a LAN bridge.
