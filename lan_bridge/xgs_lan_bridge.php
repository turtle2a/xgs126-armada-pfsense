<?php
// SPDX-License-Identifier: GPL-2.0
//
// 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
//
// LAN bridge for the NPU ports. The ports picked here become members of one bridge; the bridge
// carries the LAN address and the DHCP server. Everything is written to the pfSense
// configuration, so the firewall, NAT and the DHCP server know the bridge and it is rebuilt at
// every start-up. The WAN and the onboard management port are never offered and never changed.

##|+PRIV
##|*IDENT=page-interfaces-xgs-lan-bridge
##|*NAME=Interfaces: XGS LAN bridge
##|*DESCR=Allow access to the XGS LAN bridge page.
##|*MATCH=xgs_lan_bridge.php*
##|-PRIV

require_once("guiconfig.inc");
require_once("interfaces.inc");
require_once("filter.inc");
require_once("services.inc");

const XLB_BR_DESCR = "XGSLAN";			/* the bridge's interface name in pfSense */
const XLB_MEMBER_DESCR = "XGSLANP";		/* + port number: a member port */
const XLB_MARK = "XGS LAN bridge";		/* description of the bridge, rule and tunables made here */
const XLB_BACKUP_DIR = "/root";
const XLB_SAVED = "/usr/local/etc/xgs_lan_bridge.json";	/* the last applied settings */
const XLB_BACKUP_KEEP = 5;
const XLB_DEF_ADDR = "10.4.4.10";
const XLB_DEF_PREFIX = 28;
const XLB_DEF_FROM = "10.4.4.1";
const XLB_DEF_TO = "10.4.4.9";

function xlb_run($cmd, &$rc = null) {
	$out = array();
	exec($cmd . " 2>&1", $out, $rc);
	return trim(implode("\n", $out));
}

/* the configuration, by path; the array itself on a release without the path functions */
function xlb_get($path, $default = null) {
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

function xlb_set($path, $value) {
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

function xlb_del($path) {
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

function xlb_list($path) {
	$v = xlb_get($path, array());
	return is_array($v) ? $v : array();
}

/* the driver's front ports as interface => faceplate name, in faceplate order */
function xlb_port_names() {
	static $names = null;
	if ($names !== null) {
		return $names;
	}
	$names = array();
	$status = xlb_run("/sbin/sysctl -n dev.xgs_armada.0.status");
	if (preg_match_all('/^(mvp\d+): tag=\S+ (\S+) ext\b/m', $status, $m, PREG_SET_ORDER)) {
		foreach ($m as $row) {
			$names[$row[1]] = $row[2];
		}
	}
	uasort($names, function ($a, $b) {
		$ka = preg_match('/^Port(\d+)$/', $a, $ma) ? (int)$ma[1] : 1000;
		$kb = preg_match('/^Port(\d+)$/', $b, $mb) ? (int)$mb[1] : 1000;
		return $ka !== $kb ? $ka - $kb : strnatcmp($a, $b);
	});
	return $names;
}

function xlb_ports() {
	return array_keys(xlb_port_names());
}

function xlb_port_label($port) {
	$names = xlb_port_names();
	if (!isset($names[$port])) {
		return $port;
	}
	$name = preg_replace(array('/^Port(\d+)$/', '/^Port(F\d+)$/'), array('Port $1', '$1'), $names[$port]);
	return $name . " (" . $port . ")";
}

/* what this page has made: the bridge's interface key, its name, the member keys and ports */
function xlb_state() {
	$st = array("brkey" => "", "brif" => "", "members" => array());
	foreach (xlb_list("interfaces") as $key => $ifc) {
		if (!is_array($ifc)) {
			continue;
		}
		$descr = (string)($ifc["descr"] ?? "");
		$ifn = (string)($ifc["if"] ?? "");
		if ($descr === XLB_BR_DESCR && preg_match('/^bridge\d+$/', $ifn)) {
			$st["brkey"] = $key;
			$st["brif"] = $ifn;
		} elseif (preg_match('/^' . XLB_MEMBER_DESCR . '\d+$/', $descr) && preg_match('/^mvp\d+$/', $ifn)) {
			$st["members"][$key] = $ifn;
		}
	}
	return $st;
}

/* ports another pfSense interface already uses (the WAN, or one the operator assigned) */
function xlb_ports_taken($st) {
	$taken = array();
	foreach (xlb_list("interfaces") as $key => $ifc) {
		if (!is_array($ifc) || isset($st["members"][$key])) {
			continue;
		}
		$ifn = (string)($ifc["if"] ?? "");
		if (preg_match('/^mvp\d+$/', $ifn)) {
			$taken[$ifn] = strtoupper((string)($ifc["descr"] ?? $key));
		}
	}
	return $taken;
}

/* a port's own address, "" when it cannot be read */
function xlb_port_mac($port) {
	if (!preg_match('/^mvp\d+$/', $port)) {
		return "";
	}
	if (preg_match('/^\s*ether\s+([0-9a-f]{2}(:[0-9a-f]{2}){5})\s*$/mi', xlb_run("/sbin/ifconfig " . escapeshellarg($port)), $m)) {
		return strtolower($m[1]);
	}
	return "";
}

function xlb_free_opt($used) {
	for ($n = 1; $n < 256; $n++) {
		if (!isset($used["opt" . $n])) {
			return "opt" . $n;
		}
	}
	return "";
}

function xlb_free_bridge() {
	$used = array();
	foreach (xlb_list("bridges/bridged") as $b) {
		if (is_array($b) && isset($b["bridgeif"])) {
			$used[$b["bridgeif"]] = true;
		}
	}
	foreach (preg_split('/\s+/', xlb_run("/sbin/ifconfig -l"), -1, PREG_SPLIT_NO_EMPTY) as $ifn) {
		$used[$ifn] = true;
	}
	for ($n = 0; $n < 256; $n++) {
		if (!isset($used["bridge" . $n])) {
			return "bridge" . $n;
		}
	}
	return "";
}

function xlb_backup() {
	$dst = XLB_BACKUP_DIR . "/xgs-lan-bridge-config-" . date("Ymd-His") . ".xml";
	if (!@copy("/cf/conf/config.xml", $dst)) {
		return "";
	}
	@chmod($dst, 0600);
	$old = glob(XLB_BACKUP_DIR . "/xgs-lan-bridge-config-*.xml");
	if (is_array($old)) {
		rsort($old);
		foreach (array_slice($old, XLB_BACKUP_KEEP) as $f) {
			@unlink($f);
		}
	}
	return $dst;
}

/* takes what this page made out of the configuration; nothing is written or applied here */
function xlb_unconfigure($st) {
	$rules = array();
	foreach (xlb_list("filter/rule") as $r) {
		if (is_array($r) && ($r["descr"] ?? "") === XLB_MARK . ": clients out") {
			continue;
		}
		$rules[] = $r;
	}
	xlb_set("filter/rule", $rules);

	$bridges = array();
	foreach (xlb_list("bridges/bridged") as $b) {
		if (is_array($b) && ($b["descr"] ?? "") === XLB_MARK) {
			continue;
		}
		$bridges[] = $b;
	}
	xlb_set("bridges/bridged", $bridges);

	$items = array();
	foreach (xlb_list("sysctl/item") as $it) {
		if (is_array($it) && ($it["descr"] ?? "") === XLB_MARK) {
			continue;
		}
		$items[] = $it;
	}
	xlb_set("sysctl/item", $items);

	$cmds = array();
	foreach ((array)xlb_get("system/shellcmd", array()) as $c) {
		if (is_string($c) && strpos($c, "# " . XLB_MARK) !== false) {
			continue;
		}
		$cmds[] = $c;
	}
	if (count($cmds) > 0) {
		xlb_set("system/shellcmd", $cmds);
	} else {
		xlb_del("system/shellcmd");
	}

	if ($st["brkey"] !== "") {
		xlb_del("dhcpd/" . $st["brkey"]);
		xlb_del("interfaces/" . $st["brkey"]);
	}
	foreach ($st["members"] as $key => $ifn) {
		xlb_del("interfaces/" . $key);
	}
}

function xlb_destroy($brif) {
	if (!preg_match('/^bridge\d+$/', $brif)) {
		return;
	}
	xlb_run("/sbin/ifconfig " . escapeshellarg($brif) . " destroy");
}

function xlb_reload_services() {
	if (function_exists("system_setup_sysctl")) {
		system_setup_sysctl();
	}
	if (function_exists("services_dhcpd_configure")) {
		services_dhcpd_configure();
	}
	filter_configure();
}

/* returns an error text, or "" when the address and range are usable */
function xlb_check($addr, $prefix, $from, $to, $dhcp, $st) {
	if (!is_ipaddrv4($addr)) {
		return gettext("The bridge address is not an IPv4 address.");
	}
	if ($prefix < 8 || $prefix > 30) {
		return gettext("The prefix length must be between 8 and 30.");
	}
	$mask = (0xffffffff << (32 - $prefix)) & 0xffffffff;
	$a = ip2long($addr) & 0xffffffff;
	$net = $a & $mask;
	$bcast = $net | (~$mask & 0xffffffff);
	if ($a === $net || $a === $bcast) {
		return gettext("The bridge address is the network or the broadcast address of its subnet.");
	}
	foreach (xlb_list("interfaces") as $key => $ifc) {
		if (!is_array($ifc) || $key === $st["brkey"] || !is_ipaddrv4($ifc["ipaddr"] ?? "")) {
			continue;
		}
		$op = (int)($ifc["subnet"] ?? 32);
		$om = $op > 0 ? (0xffffffff << (32 - $op)) & 0xffffffff : 0;
		$oa = ip2long($ifc["ipaddr"]) & 0xffffffff;
		if (($oa & $mask) === $net || ($a & $om) === ($oa & $om)) {
			return sprintf(gettext("The subnet overlaps the one of %s (%s/%d)."), strtoupper((string)($ifc["descr"] ?? $key)), $ifc["ipaddr"], $op);
		}
	}
	if (function_exists("get_interface_ip")) {
		$wip = get_interface_ip("wan");
		if (is_ipaddrv4($wip) && ((ip2long($wip) & 0xffffffff) & $mask) === $net) {
			return sprintf(gettext("The subnet contains the WAN address %s."), $wip);
		}
	}
	if (!$dhcp) {
		return "";
	}
	if (!is_ipaddrv4($from) || !is_ipaddrv4($to)) {
		return gettext("The DHCP range needs two IPv4 addresses.");
	}
	$f = ip2long($from) & 0xffffffff;
	$t = ip2long($to) & 0xffffffff;
	if ($f > $t) {
		return gettext("The DHCP range starts after it ends.");
	}
	if ($f <= $net || $t >= $bcast) {
		return gettext("The DHCP range is not inside the bridge's subnet.");
	}
	if ($a >= $f && $a <= $t) {
		return gettext("The DHCP range contains the bridge's own address.");
	}
	return "";
}

function xlb_apply($ports, $addr, $prefix, $from, $to, $dhcp, &$msg) {
	$st = xlb_state();
	$backup = xlb_backup();
	if ($backup === "") {
		$msg = gettext("The configuration could not be copied aside; nothing was changed.");
		return false;
	}
	$oldbr = $st["brif"];
	xlb_unconfigure($st);

	$brif = $oldbr !== "" ? $oldbr : xlb_free_bridge();
	if ($brif === "") {
		$msg = gettext("No bridge name is free; nothing was changed.");
		return false;
	}
	$used = xlb_list("interfaces");
	$memberkeys = array();
	foreach ($ports as $port) {
		$key = xlb_free_opt($used);
		if ($key === "") {
			$msg = gettext("No interface slot is free; nothing was changed.");
			return false;
		}
		$ifc = array("descr" => XLB_MEMBER_DESCR . substr($port, 3), "if" => $port, "enable" => "", "spoofmac" => "");
		$used[$key] = $ifc;
		xlb_set("interfaces/" . $key, $ifc);
		$memberkeys[] = $key;
	}
	$brkey = xlb_free_opt($used);
	if ($brkey === "") {
		$msg = gettext("No interface slot is free; nothing was changed.");
		return false;
	}
	/*
	 * A new bridge gets a random address each time it is made, at every start-up too. It is
	 * given the first port's address instead, stored and set again at the end of each start-up,
	 * so clients keep the same gateway address.
	 */
	$mac = xlb_port_mac($ports[0]);
	xlb_set("interfaces/" . $brkey, array("descr" => XLB_BR_DESCR, "if" => $brif, "enable" => "",
	    "ipaddr" => $addr, "subnet" => (string)$prefix, "spoofmac" => $mac));
	if ($mac !== "") {
		$cmds = (array)xlb_get("system/shellcmd", array());
		$cmds[] = "/sbin/ifconfig " . $brif . " ether " . $mac . " # " . XLB_MARK;
		xlb_set("system/shellcmd", $cmds);
	}

	$bridge = array("members" => implode(",", $memberkeys), "descr" => XLB_MARK, "bridgeif" => $brif);
	$bridges = xlb_list("bridges/bridged");
	$bridges[] = $bridge;
	xlb_set("bridges/bridged", $bridges);

	if ($dhcp) {
		xlb_set("dhcpd/" . $brkey, array("range" => array("from" => $from, "to" => $to), "enable" => ""));
	}

	$rules = xlb_list("filter/rule");
	$rules[] = array("type" => "pass", "interface" => $brkey, "ipprotocol" => "inet",
	    "tracker" => (string)time(), "source" => array("network" => $brkey),
	    "destination" => array("any" => ""), "descr" => XLB_MARK . ": clients out",
	    "created" => array("time" => (string)time(), "username" => "xgs_lan_bridge.php"));
	xlb_set("filter/rule", $rules);

	/* filter on the bridge, not on each member port */
	$items = xlb_list("sysctl/item");
	foreach (array("net.link.bridge.pfil_member" => "0", "net.link.bridge.pfil_bridge" => "1") as $name => $value) {
		$found = false;
		foreach ($items as $i => $it) {
			if (is_array($it) && ($it["tunable"] ?? "") === $name) {
				$found = true;
			}
		}
		if (!$found) {
			$items[] = array("tunable" => $name, "value" => $value, "descr" => XLB_MARK);
		}
	}
	xlb_set("sysctl/item", $items);

	write_config(XLB_MARK . ": " . implode(" ", $ports) . " on " . $brif . " " . $addr . "/" . $prefix);

	if ($oldbr !== "") {
		xlb_destroy($oldbr);
	}
	foreach ($memberkeys as $key) {
		interface_configure($key);
	}
	if (function_exists("interface_bridge_configure")) {
		interface_bridge_configure($bridge, count($bridges) - 1);
	}
	interface_configure($brkey);
	if ($mac !== "") {
		xlb_run("/sbin/ifconfig " . escapeshellarg($brif) . " ether " . escapeshellarg($mac));
	}
	xlb_reload_services();
	xlb_saved_write($ports, $addr, $prefix, $from, $to, $dhcp);

	$msg = sprintf(gettext("%s made of %s, address %s/%d%s. The configuration before the change is in %s."),
	    $brif, implode(" ", $ports), $addr, $prefix,
	    $dhcp ? sprintf(gettext(", DHCP %s to %s"), $from, $to) : gettext(", no DHCP server"), $backup);
	return true;
}

/*
 * The last applied settings are kept outside the pfSense configuration: the console menu's
 * "Assign Interfaces" drops every interface it is not told about, the bridge with them.
 */
function xlb_saved_write($ports, $addr, $prefix, $from, $to, $dhcp) {
	$data = array("ports" => array_values($ports), "addr" => $addr, "prefix" => (int)$prefix,
	    "from" => $from, "to" => $to, "dhcp" => (bool)$dhcp);
	@file_put_contents(XLB_SAVED, json_encode($data) . "\n");
	@chmod(XLB_SAVED, 0600);
}

function xlb_saved_read() {
	if (!is_readable(XLB_SAVED)) {
		return null;
	}
	$d = json_decode((string)file_get_contents(XLB_SAVED), true);
	if (!is_array($d) || !isset($d["ports"], $d["addr"], $d["prefix"]) || !is_array($d["ports"]) ||
	    !is_ipaddrv4((string)$d["addr"])) {
		return null;
	}
	return $d;
}

function xlb_remove(&$msg) {
	$st = xlb_state();
	if ($st["brkey"] === "" && count($st["members"]) === 0) {
		if (is_file(XLB_SAVED)) {
			@unlink(XLB_SAVED);
			$msg = gettext("There is no LAN bridge in the configuration; the kept settings of the earlier one are discarded.");
			return false;
		}
		$msg = gettext("There is no LAN bridge from this page; nothing was changed.");
		return false;
	}
	$backup = xlb_backup();
	if ($backup === "") {
		$msg = gettext("The configuration could not be copied aside; nothing was changed.");
		return false;
	}
	xlb_unconfigure($st);
	write_config(XLB_MARK . ": removed");
	xlb_destroy($st["brif"]);
	xlb_reload_services();
	@unlink(XLB_SAVED);
	$msg = sprintf(gettext("The LAN bridge is removed. The configuration before the change is in %s."), $backup);
	return true;
}

$msg = "";
$msgclass = "info";
$all = xlb_ports();
$st = xlb_state();
$taken = xlb_ports_taken($st);

$f_ports = array_values($st["members"]);
$f_addr = XLB_DEF_ADDR;
$f_prefix = XLB_DEF_PREFIX;
$f_from = XLB_DEF_FROM;
$f_to = XLB_DEF_TO;
$f_dhcp = true;
if ($st["brkey"] !== "") {
	$f_addr = (string)xlb_get("interfaces/" . $st["brkey"] . "/ipaddr", XLB_DEF_ADDR);
	$f_prefix = (int)xlb_get("interfaces/" . $st["brkey"] . "/subnet", XLB_DEF_PREFIX);
	$d = xlb_get("dhcpd/" . $st["brkey"], null);
	$f_dhcp = is_array($d) && isset($d["enable"]);
	if (is_array($d) && isset($d["range"]["from"], $d["range"]["to"])) {
		$f_from = (string)$d["range"]["from"];
		$f_to = (string)$d["range"]["to"];
	}
}

/* the bridge was made here once and is gone from the configuration: offer its settings again */
$lost = false;
if ($st["brkey"] === "" && $_SERVER["REQUEST_METHOD"] !== "POST" && ($sv = xlb_saved_read()) !== null) {
	$lost = true;
	$f_ports = array();
	foreach ($sv["ports"] as $p) {
		$p = (string)$p;
		if (in_array($p, $all, true) && !isset($taken[$p])) {
			$f_ports[] = $p;
		}
	}
	$f_addr = (string)$sv["addr"];
	$f_prefix = (int)$sv["prefix"];
	$f_from = (string)($sv["from"] ?? XLB_DEF_FROM);
	$f_to = (string)($sv["to"] ?? XLB_DEF_TO);
	$f_dhcp = !empty($sv["dhcp"]);
}

if ($_SERVER["REQUEST_METHOD"] === "POST") {
	$action = (string)($_POST["action"] ?? "");
	if ($action === "remove") {
		$msgclass = xlb_remove($msg) ? "success" : "warning";
	} elseif ($action === "apply") {
		$f_ports = array();
		foreach ((array)($_POST["ports"] ?? array()) as $p) {
			$p = (string)$p;
			if (in_array($p, $all, true) && !isset($taken[$p]) && !in_array($p, $f_ports, true)) {
				$f_ports[] = $p;
			}
		}
		$f_addr = trim((string)($_POST["addr"] ?? ""));
		$f_prefix = (int)($_POST["prefix"] ?? 0);
		$f_from = trim((string)($_POST["from"] ?? ""));
		$f_to = trim((string)($_POST["to"] ?? ""));
		$f_dhcp = isset($_POST["dhcp"]);
		if (count($f_ports) === 0) {
			$msgclass = xlb_remove($msg) ? "success" : "warning";
		} else {
			$err = xlb_check($f_addr, $f_prefix, $f_from, $f_to, $f_dhcp, $st);
			if ($err !== "") {
				$msg = $err . " " . gettext("Nothing was changed.");
				$msgclass = "danger";
			} else {
				$msgclass = xlb_apply($f_ports, $f_addr, $f_prefix, $f_from, $f_to, $f_dhcp, $msg) ? "success" : "danger";
			}
		}
	}
	$st = xlb_state();
	$taken = xlb_ports_taken($st);
	if ($msgclass === "success") {
		$f_ports = array_values($st["members"]);
	}
}

$live = $st["brif"] !== "" ? xlb_run("/sbin/ifconfig " . escapeshellarg($st["brif"])) : "";
$natmode = (string)xlb_get("nat/outbound/mode", "automatic");

$pgtitle = array(gettext("Interfaces"), gettext("XGS LAN bridge"));
include("head.inc");
?>

<?php if ($msg !== ""): ?>
<div class="alert alert-<?=$msgclass?>"><?=htmlspecialchars($msg)?></div>
<?php endif; ?>

<div class="alert alert-info">
	<?=gettext("Tick the NPU ports that should share one LAN. They become members of a bridge; the bridge has the address and the DHCP server, so a client on any ticked port gets an address. The WAN and the management port are not changed.")?>
</div>

<?php if ($lost): ?>
<div class="alert alert-warning">
	<?=gettext("The LAN bridge made here earlier is no longer in the pfSense configuration. The console menu's Assign Interfaces does that: it drops every interface it is not told about. The earlier settings are filled in below: press Apply to make the bridge again.")?>
</div>
<?php endif; ?>

<?php if ($st["brkey"] !== "" && $natmode !== "automatic" && $natmode !== "hybrid"): ?>
<div class="alert alert-warning"><?=gettext("Outbound NAT is not in automatic mode: add an outbound NAT rule for the bridge's subnet yourself (Firewall > NAT > Outbound).")?></div>
<?php endif; ?>

<form method="post" action="xgs_lan_bridge.php">
<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=gettext("LAN bridge")?></h2></div>
	<div class="panel-body table-responsive">
		<table class="table table-striped table-hover">
			<tbody>
				<tr>
					<td style="width:25%"><?=gettext("Ports in the bridge")?></td>
					<td>
<?php foreach ($all as $p): ?>
<?php if (isset($taken[$p])): ?>
						<label style="margin-right:14px;color:#999"><input type="checkbox" disabled> <?=htmlspecialchars(xlb_port_label($p))?> (<?=htmlspecialchars($taken[$p])?>)</label>
<?php else: ?>
						<label style="margin-right:14px"><input type="checkbox" name="ports[]" value="<?=htmlspecialchars($p)?>"<?=in_array($p, $f_ports, true) ? " checked" : ""?>> <?=htmlspecialchars(xlb_port_label($p))?></label>
<?php endif; ?>
<?php endforeach; ?>
<?php if (count($all) === 0): ?>
						<?=gettext("No front port found: is the xgs_armada driver loaded?")?>
<?php endif; ?>
					</td>
				</tr>
				<tr>
					<td><?=gettext("Bridge address")?></td>
					<td>
						<input type="text" name="addr" size="16" value="<?=htmlspecialchars($f_addr)?>"> /
						<input type="number" name="prefix" min="8" max="30" style="width:5em" value="<?=(int)$f_prefix?>">
					</td>
				</tr>
				<tr>
					<td><?=gettext("DHCP server on the bridge")?></td>
					<td>
						<label><input type="checkbox" name="dhcp"<?=$f_dhcp ? " checked" : ""?>> <?=gettext("on")?></label>
						&nbsp; <?=gettext("range")?>
						<input type="text" name="from" size="16" value="<?=htmlspecialchars($f_from)?>"> <?=gettext("to")?>
						<input type="text" name="to" size="16" value="<?=htmlspecialchars($f_to)?>">
					</td>
				</tr>
			</tbody>
		</table>
		<button class="btn btn-primary btn-sm" name="action" value="apply"><?=gettext("Apply")?></button>
		<button class="btn btn-danger btn-sm" name="action" value="remove" onclick="return confirm('<?=gettext("Remove the LAN bridge?")?>')"><?=gettext("Remove the bridge")?></button>
		<span class="help-block"><?=gettext("Apply with no port ticked also removes the bridge. Other settings of the bridge (DNS, lease time, more rules) are on the usual pfSense pages under the interface XGSLAN.")?></span>
	</div>
</div>
</form>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=gettext("Now")?></h2></div>
	<div class="panel-body">
<?php if ($st["brkey"] === ""): ?>
		<?=gettext("No LAN bridge from this page.")?>
<?php else: ?>
		<p><?=htmlspecialchars(sprintf(gettext("%s is interface %s (%s); members: %s"), $st["brif"], XLB_BR_DESCR, $st["brkey"], implode(" ", $st["members"])))?></p>
		<pre><?=htmlspecialchars($live)?></pre>
<?php endif; ?>
	</div>
</div>

<?php include("foot.inc"); ?>
