<?php
// SPDX-License-Identifier: GPL-2.0
//
// 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
//
// Used by uninstall.sh: takes the NPU ports out of the pfSense configuration, so the firewall
// does not wait for interfaces that are gone once the driver is removed.
//   php -f uninstall_config.php <port name, without the number> [--dry-run]
// Removed: what the XGS LAN bridge page made; every optional interface (OPTn) on an NPU port,
// on a VLAN of one, or on a bridge left without members, with its DHCP server and its firewall
// rules; the NPU ports in other bridges; VLANs on NPU ports. WAN or LAN on an NPU port goes
// the same way, with its gateway and NAT rules, as long as one interface on another port is
// left for pfSense to start with; if none would be left they stay and that is reported. The
// configuration is copied to /root first. --dry-run only lists what would go.
// Exit: 0 done, 3 done but WAN or LAN is still on an NPU port, 1 nothing changed.

require_once("config.inc");
require_once("util.inc");

const XUC_MARK = "XGS LAN bridge";

function xuc_get($path, $default = null) {
	if (function_exists("config_get_path")) {
		return config_get_path($path, $default);
	}
	global $config;
	$node = $config;
	foreach (explode("/", $path) as $k) {
		if (!is_array($node) || !array_key_exists($k, $node)) {
			return $default;
		}
		$node = $node[$k];
	}
	return $node;
}

function xuc_set($path, $value) {
	if (function_exists("config_set_path")) {
		config_set_path($path, $value);
		return;
	}
	global $config;
	$node = &$config;
	foreach (explode("/", $path) as $k) {
		if (!isset($node[$k]) || !is_array($node[$k])) {
			$node[$k] = array();
		}
		$node = &$node[$k];
	}
	$node = $value;
}

function xuc_del($path) {
	if (function_exists("config_del_path")) {
		config_del_path($path);
		return;
	}
	global $config;
	$keys = explode("/", $path);
	$last = array_pop($keys);
	$node = &$config;
	foreach ($keys as $k) {
		if (!isset($node[$k]) || !is_array($node[$k])) {
			return;
		}
		$node = &$node[$k];
	}
	unset($node[$last]);
}

function xuc_list($path) {
	$v = xuc_get($path, array());
	return is_array($v) ? $v : array();
}

$prefix = (string)($argv[1] ?? "");
$dry = in_array("--dry-run", $argv, true);
if (!preg_match('/^[a-z]{2,12}$/', $prefix)) {
	fwrite(STDERR, "usage: php -f uninstall_config.php <port name, without the number> [--dry-run]\n");
	exit(1);
}
$isport = function ($ifn) use ($prefix) {
	return (bool)preg_match('/^' . $prefix . '\d+(\.\d+)*$/', (string)$ifn);
};
$done = array();

/* 1. VLANs on NPU ports */
$keep = array();
foreach (xuc_list("vlans/vlan") as $v) {
	if (is_array($v) && $isport($v["if"] ?? "")) { $done[] = "VLAN " . ($v["vlanif"] ?? "?"); continue; }
	$keep[] = $v;
}
xuc_set("vlans/vlan", $keep);

/* 2. interfaces on NPU ports */
$gone = array();	/* interface key => port */
$fixed = array();
foreach (xuc_list("interfaces") as $key => $ifc) {
	if (!is_array($ifc) || !$isport($ifc["if"] ?? "")) {
		continue;
	}
	if ($key === "wan" || $key === "lan") {
		$fixed[$key] = (string)$ifc["if"];
	} else {
		$gone[$key] = (string)$ifc["if"];
	}
}

/* 3. bridges: take the NPU ports out; a bridge left with no member goes, with its interface */
$keep = array();
$deadbr = array();
foreach (xuc_list("bridges/bridged") as $b) {
	if (!is_array($b)) { $keep[] = $b; continue; }
	$members = array_values(array_filter(explode(",", (string)($b["members"] ?? "")), "strlen"));
	$left = array_values(array_filter($members, function ($m) use ($gone, $fixed) {
		return !isset($gone[$m]) && !isset($fixed[$m]);
	}));
	if (count($left) === count($members)) { $keep[] = $b; continue; }
	if (count($left) === 0) {
		$deadbr[(string)($b["bridgeif"] ?? "")] = true;
		$done[] = "bridge " . ($b["bridgeif"] ?? "?");
		continue;
	}
	$b["members"] = implode(",", $left);
	$keep[] = $b;
	$done[] = "the NPU ports in bridge " . ($b["bridgeif"] ?? "?");
}
xuc_set("bridges/bridged", $keep);
foreach (xuc_list("interfaces") as $key => $ifc) {
	if (!is_array($ifc) || !isset($deadbr[(string)($ifc["if"] ?? "")])) {
		continue;
	}
	if ($key === "wan" || $key === "lan") {
		$fixed[$key] = (string)$ifc["if"];
	} else {
		$gone[$key] = (string)$ifc["if"];
	}
}

/*
 * WAN and LAN on an NPU port go too, when an interface on another port is left to start
 * with. With none left pfSense asks for the assignment whatever is done here.
 */
$left = 0;
foreach (xuc_list("interfaces") as $key => $ifc) {
	if (is_array($ifc) && !isset($gone[$key]) && !isset($fixed[$key])) {
		$left++;
	}
}
if ($left > 0) {
	foreach ($fixed as $key => $ifn) {
		$gone[$key] = $ifn;
	}
	$fixed = array();
}

/* 4. the interfaces themselves, their DHCP servers, rules, gateways and NAT rules */
foreach ($gone as $key => $ifn) {
	$descr = strtoupper((string)xuc_get("interfaces/" . $key . "/descr", $key));
	xuc_del("interfaces/" . $key);
	xuc_del("dhcpd/" . $key);
	xuc_del("dhcpdv6/" . $key);
	$done[] = "interface " . $descr . " (" . $key . ", " . $ifn . ")";
}
if (count($gone) > 0) {
	$n = 0;
	$keep = array();
	foreach (xuc_list("filter/rule") as $r) {
		if (is_array($r) && isset($r["interface"]) && isset($gone[(string)$r["interface"]])) { $n++; continue; }
		$keep[] = $r;
	}
	if ($n > 0) { xuc_set("filter/rule", $keep); $done[] = $n . " firewall rule(s) of those interfaces"; }

	foreach (array("nat/rule" => "port forward(s)", "nat/outbound/rule" => "outbound NAT rule(s)") as $path => $what) {
		$n = 0;
		$keep = array();
		foreach (xuc_list($path) as $r) {
			if (is_array($r) && isset($r["interface"]) && isset($gone[(string)$r["interface"]])) { $n++; continue; }
			$keep[] = $r;
		}
		if ($n > 0) { xuc_set($path, $keep); $done[] = $n . " " . $what . " of those interfaces"; }
	}

	$n = 0;
	$keep = array();
	$gwgone = array();
	foreach (xuc_list("gateways/gateway_item") as $gw) {
		if (is_array($gw) && isset($gw["interface"]) && isset($gone[(string)$gw["interface"]])) {
			$gwgone[(string)($gw["name"] ?? "")] = true;
			$n++;
			continue;
		}
		$keep[] = $gw;
	}
	if ($n > 0) { xuc_set("gateways/gateway_item", $keep); $done[] = $n . " gateway(s) of those interfaces"; }
	foreach (array("gateways/defaultgw4", "gateways/defaultgw6") as $path) {
		$cur = (string)xuc_get($path, "");
		if ($cur === "" || $cur === "-") {
			continue;
		}
		$onport = false;
		foreach ($gone as $key => $ifn) {
			if (stripos($cur, $key . "_") === 0 || stripos($cur, strtoupper($key) . "_") === 0) {
				$onport = true;
			}
		}
		if (isset($gwgone[$cur]) || $onport) {
			xuc_set($path, "");
			$done[] = "the default gateway setting " . $cur . " (now automatic)";
		}
	}
}

/* 5. what else the LAN bridge page made, by its marks, once its bridge is gone */
$pagebridge = false;
foreach (xuc_list("bridges/bridged") as $b) {
	if (is_array($b) && ($b["descr"] ?? "") === XUC_MARK) {
		$pagebridge = true;
	}
}
if (!$pagebridge) {
	$n = 0;
	$keep = array();
	foreach (xuc_list("filter/rule") as $r) {
		if (is_array($r) && ($r["descr"] ?? "") === XUC_MARK . ": clients out") { $n++; continue; }
		$keep[] = $r;
	}
	if ($n > 0) { xuc_set("filter/rule", $keep); $done[] = "the LAN bridge page's firewall rule"; }
	$n = 0;
	$keep = array();
	foreach (xuc_list("sysctl/item") as $it) {
		if (is_array($it) && ($it["descr"] ?? "") === XUC_MARK) { $n++; continue; }
		$keep[] = $it;
	}
	if ($n > 0) { xuc_set("sysctl/item", $keep); $done[] = "the LAN bridge page's bridge filter settings"; }
	$n = 0;
	$keep = array();
	foreach ((array)xuc_get("system/shellcmd", array()) as $c) {
		if (is_string($c) && strpos($c, "# " . XUC_MARK) !== false) { $n++; continue; }
		$keep[] = $c;
	}
	if ($n > 0) {
		if (count($keep) > 0) { xuc_set("system/shellcmd", $keep); } else { xuc_del("system/shellcmd"); }
		$done[] = "the LAN bridge page's start-up command";
	}
}

foreach ($done as $d) {
	echo ($dry ? "would take out: " : "taken out of the configuration: ") . $d . "\n";
}
foreach ($fixed as $key => $ifn) {
	echo strtoupper($key) . " is on " . $ifn . " and no interface on another port would be left: it stays as it is.\n";
}
if (count($fixed) > 0) {
	echo "At the next start-up without the driver, pfSense will stop on the console and ask for\n";
	echo "the interface assignment. Answer it there, or assign " . strtoupper(implode(" and ", array_keys($fixed))) .
	    " to another port now\n(Interfaces > Assignments) before you restart.\n";
} elseif (!isset(xuc_list("interfaces")["wan"]) && count($done) > 0) {
	echo "There is no WAN now: the firewall has no internet connection until you assign one\n";
	echo "(Interfaces > Assignments).\n";
}
if (count($done) === 0) {
	echo "nothing of the NPU ports to take out of the configuration\n";
	exit(count($fixed) > 0 ? 3 : 0);
}
if ($dry) {
	exit(count($fixed) > 0 ? 3 : 0);
}
$backup = "/root/config.xml.xgs-uninstall-" . date("Ymd-His");
if (!@copy("/cf/conf/config.xml", $backup)) {
	fwrite(STDERR, "the configuration could not be copied to " . $backup . "; nothing was changed\n");
	exit(1);
}
@chmod($backup, 0600);
write_config("XGS uninstall: " . $prefix . " ports taken out of the configuration");
echo "configuration before the change: " . $backup . "\n";
exit(count($fixed) > 0 ? 3 : 0);
