# Boot guard

2026 turtle2a &lt;354865938+turtle2a@users.noreply.github.com&gt;

pfSense checks at every start-up that each assigned interface exists. If one is missing it stops on the console and asks for the interface assignment, and answering that drops every interface you do not enter again.

An NPU port can be missing for ordinary reasons: the driver was removed, the drive was started in another appliance, or the NPU did not answer. `rc.custom_boot_early` deals with that. `install.sh` copies it to `/etc/rc.custom_boot_early`, which pfSense runs before its check.

## What it does

For every `mvpN` or `octepN` port that is assigned in the pfSense configuration but not present, it makes an empty stand-in interface with that name. pfSense then starts normally:

- the management port and everything else work as before;
- the missing port shows "no carrier";
- you can log in and set things up in the web interface (WAN under Interfaces > Assignments, the LANs on the LAN bridge page).

The configuration is not changed. When the real port is there again at a later start-up, no stand-in is made and everything works as it did.

## What it does not do

- It makes no stand-in while the port's driver is attached to its NPU: the driver makes the ports itself, perhaps late, and is left to it.
- It does nothing for other interfaces. If the management interface in the configuration does not exist on this appliance (a drive moved between appliances with different management ports), set its address from the console menu, option 2.
- If `/etc/rc.custom_boot_early` already exists and is not this file, `install.sh` leaves it alone and says so.

## Check

    /bin/sh /etc/rc.custom_boot_early

With nothing missing it prints nothing. `uninstall.sh` removes the file.

Status: checked off the appliance only.
