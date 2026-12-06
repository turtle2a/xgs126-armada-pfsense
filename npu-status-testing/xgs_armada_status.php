<?php
// SPDX-License-Identifier: GPL-2.0
//
// 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
//
// Status, control and testing page for the xgs_armada driver: the driver's state, the ports,
// live frame rates, the idle poll setting and a button that gathers a test record.

##|+PRIV
##|*IDENT=page-status-xgs-armada-npu
##|*NAME=Status: XGS NPU (Armada)
##|*DESCR=Allow access to the XGS Armada NPU status, control and testing page.
##|*MATCH=xgs_armada_status.php*
##|-PRIV

require_once("guiconfig.inc");

const XGS_LOGDIR = "/var/tmp/xgs-tests";
const XGS_PATHFILE = "/usr/local/etc/xgs_armada.path";

function xgs_run($cmd, &$rc = null) {
	$out = array();
	exec($cmd . " 2>&1", $out, $rc);
	return trim(implode("\n", $out));
}

function xgs_repo() {
	$p = is_readable(XGS_PATHFILE) ? trim((string)file_get_contents(XGS_PATHFILE)) : "";
	if ($p === "" || !is_dir($p . "/driver")) {
		$p = "/home/xgs126-armada-pfsense";
	}
	return $p;
}

/* name=value words of one status line */
function xgs_kv($line) {
	$kv = array();
	if (preg_match_all('/(\w+)=(\S+)/', $line, $m, PREG_SET_ORDER)) {
		foreach ($m as $w) {
			$kv[$w[1]] = $w[2];
		}
	}
	return $kv;
}

/* the status sysctl split up: raw text, the build and datapath words, one row per port */
function xgs_status() {
	$st = array("raw" => "", "ok" => false, "build" => array(), "dp" => array(), "ports" => array(),
	    "fp" => array(), "fpp" => array(), "conns" => array());
	$st["raw"] = xgs_run("/sbin/sysctl -n dev.xgs_armada.0.status", $rc);
	if ($rc !== 0) {
		return $st;
	}
	$st["ok"] = true;
	foreach (explode("\n", $st["raw"]) as $line) {
		if (strpos($line, "build=") === 0) {
			$st["build"] = xgs_kv($line);
		} elseif (strpos($line, "fp:") === 0) {
			$st["fp"] = xgs_kv($line);
		} elseif (strpos($line, "fp_prog:") === 0) {
			$st["fpp"] = xgs_kv($line);
			if (preg_match_all('/(\w+)=(\d+)\((-?\d+)\)/', $line, $m, PREG_SET_ORDER)) {
				foreach ($m as $w) {
					$st["fpp"][$w[1]] = $w[2];
					$st["fpp"][$w[1] . "_ret"] = $w[3];
				}
			}
		} elseif (preg_match('/^fp_conn(\d+): (.*)$/', $line, $m)) {
			$st["conns"][(int)$m[1]] = xgs_kv($m[2]);
		} elseif (strpos($line, "datapath:") === 0) {
			$st["dp"] = xgs_kv($line);
		} elseif (preg_match('/^(mvp\d+): tag=(\S+) (\S+) (ext|int)\b(.*)$/', $line, $m)) {
			$st["ports"][$m[1]] = array("tag" => $m[2], "name" => $m[3], "kind" => $m[4]) + xgs_kv($m[5]);
		}
	}
	return $st;
}

/* pfSense interfaces by port: mvp7 => "XGSLANP7" */
function xgs_assigned() {
	$as = array();
	if (function_exists("config_get_path")) {
		$ifs = config_get_path("interfaces", array());
	} else {
		global $config;
		$ifs = $config["interfaces"] ?? array();
	}
	foreach ((array)$ifs as $key => $ifc) {
		if (is_array($ifc) && isset($ifc["if"])) {
			$as[(string)$ifc["if"]] = strtoupper((string)($ifc["descr"] ?? $key));
		}
	}
	return $as;
}

function xgs_label($name) {
	return preg_replace(array('/^Port(\d+)$/', '/^Port(F\d+)$/'), array('Port $1', '$1'), $name);
}

$loaded = xgs_run("/sbin/kldstat -q -n xgs_armada && echo yes") === "yes";

if (isset($_GET["ajax"])) {
	$st = xgs_status();
	header("Content-Type: application/json");
	echo json_encode(array(
		"t" => microtime(true),
		"ok" => $st["ok"],
		"rx" => (int)($st["dp"]["rx"] ?? 0),
		"tx" => (int)($st["dp"]["tx"] ?? 0),
		"tx_drop" => (int)($st["dp"]["tx_drop"] ?? 0),
		"rx_bad" => (int)($st["dp"]["rx_notag"] ?? 0) + (int)($st["dp"]["rx_badcookie"] ?? 0) + (int)($st["dp"]["rx_down"] ?? 0),
		"stage" => (int)($st["dp"]["stage"] ?? 0)
	));
	exit;
}

$msg = "";
$msgclass = "info";
$repo = xgs_repo();

if ($_SERVER["REQUEST_METHOD"] === "POST") {
	$action = (string)($_POST["action"] ?? "");
	if ($action === "poll") {
		$ms = (int)($_POST["poll_ms"] ?? 0);
		if ($ms < 1 || $ms > 100) {
			$msg = gettext("Idle poll interval: 1 to 100 ms. Nothing was changed.");
			$msgclass = "danger";
		} else {
			$msg = xgs_run("/sbin/sysctl hw.xgs_armada.poll_idle_ms=" . $ms, $rc);
			$msgclass = $rc === 0 ? "success" : "danger";
			if ($rc === 0) {
				$msg .= " " . gettext("(until the next restart)");
			}
		}
	} elseif ($action === "fp_on" || $action === "fp_off") {
		$script = $repo . "/scripts/npu-offload.sh";
		if (!is_readable($script)) {
			$msg = sprintf(gettext("%s not found. Nothing was changed."), $script);
			$msgclass = "danger";
		} else {
			$msg = xgs_run("/bin/sh " . escapeshellarg($script) . " " . ($action === "fp_on" ? "enable" : "disable"), $rc);
			$msgclass = $rc === 0 ? "success" : "danger";
		}
	} elseif ($action === "collect") {
		$label = (string)($_POST["label"] ?? "");
		$secs = (int)($_POST["secs"] ?? 0);
		$script = $repo . "/scripts/tests/xgs-collect.sh";
		if (!preg_match('/^[A-Za-z0-9_-]{1,24}$/', $label)) {
			$msg = gettext("Label: 1 to 24 letters, digits, - or _. Nothing was started.");
			$msgclass = "danger";
		} elseif ($secs < 5 || $secs > 300) {
			$msg = gettext("Seconds: 5 to 300. Nothing was started.");
			$msgclass = "danger";
		} elseif (!is_readable($script)) {
			$msg = sprintf(gettext("%s not found. Nothing was started."), $script);
			$msgclass = "danger";
		} else {
			xgs_run("/usr/sbin/daemon -f /usr/bin/env LABEL=" . escapeshellarg($label) . " SECS=" . $secs .
			    " /bin/sh " . escapeshellarg($script));
			$msg = sprintf(gettext("Collecting for %d s: start your test now. The record will be %s/xgs_collect_%s_<date>.tar.gz."),
			    $secs, XGS_LOGDIR, $label);
			$msgclass = "success";
		}
	}
}

$st = xgs_status();
$dp = $st["dp"];
$assigned = xgs_assigned();
$poll_ms = xgs_run("/sbin/sysctl -n hw.xgs_armada.poll_idle_ms");
$fp = $st["fp"];
$fpp = $st["fpp"];
$fp_on = ($fp["enable"] ?? "0") === "1" && ($fp["active"] ?? "0") === "1";
$fp_boot = null;
if (is_readable("/boot/loader.conf.local") &&
    preg_match_all('/^hw\.xgs_armada\.fp_enable="?(\d)"?/m', (string)file_get_contents("/boot/loader.conf.local"), $m)) {
	$fp_boot = end($m[1]) === "1";
}
$held = 0;
foreach ($st["conns"] as $c) {
	if (($c["created"] ?? "0") === "1" && ($c["dead"] ?? "0") === "0") {
		$held++;
	}
}
$kver = xgs_run("/sbin/sysctl -n kern.osreldate");

$issues = array();
if (!$loaded) {
	$issues[] = gettext("driver xgs_armada not loaded");
} elseif (!$st["ok"]) {
	$issues[] = gettext("the driver's status cannot be read");
} else {
	if (($st["build"]["hs_ok"] ?? "0") !== "1") { $issues[] = gettext("no handshake with the NPU"); }
	if ((int)($dp["stage"] ?? 0) !== 6) { $issues[] = sprintf(gettext("data path at stage %s of 6"), $dp["stage"] ?? "?"); }
	if ((int)($dp["err"] ?? 0) !== 0) { $issues[] = sprintf(gettext("data path error %s"), $dp["err"]); }
	if ((int)($dp["ports"] ?? 0) === 0) { $issues[] = gettext("no ports"); }
	if ((int)($dp["tx_drop"] ?? 0) > 0) { $issues[] = sprintf(gettext("%s frames dropped on transmit"), $dp["tx_drop"]); }
	if (($fp["enable"] ?? "0") === "1" && ($fp["active"] ?? "0") !== "1") { $issues[] = gettext("NPU offload switched on but not accepted by the NPU"); }
	if ((int)($fpp["err"] ?? 0) > 0) { $issues[] = sprintf(gettext("%s offload commands refused"), $fpp["err"]); }
}

$ports = $st["ports"];
uasort($ports, function ($a, $b) {
	$ka = preg_match('/^Port(\d+)$/', $a["name"], $ma) ? (int)$ma[1] : ($a["kind"] === "ext" ? 1000 : 2000);
	$kb = preg_match('/^Port(\d+)$/', $b["name"], $mb) ? (int)$mb[1] : ($b["kind"] === "ext" ? 1000 : 2000);
	return $ka !== $kb ? $ka - $kb : strnatcmp($a["name"], $b["name"]);
});

$logs = glob(XGS_LOGDIR . "/*");
if (!is_array($logs)) {
	$logs = array();
}
usort($logs, function ($a, $b) { return filemtime($b) - filemtime($a); });
$logs = array_slice($logs, 0, 6);

$pgtitle = array(gettext("Status"), gettext("XGS NPU (Armada)"));
include("head.inc");
?>

<?php if ($msg !== ""): ?>
<div class="alert alert-<?=$msgclass?>"><?=htmlspecialchars($msg)?></div>
<?php endif; ?>

<?php
/* the big indicator: what offload is doing now, and what the next restart will do if that differs */
$fp_next = $fp_boot === null ? false : $fp_boot;
if (!$loaded || !$st["ok"]) {
	$ind_class = "danger";
	$ind_text = gettext("DRIVER NOT LOADED");
	$ind_sub = gettext("The xgs_armada driver is not running, so there are no NPU ports and no offload.");
} elseif ($fp_on) {
	$ind_class = "success";
	$ind_text = gettext("NPU OFFLOAD: ON");
	$ind_sub = sprintf(gettext("Fast path active. Connections held by the NPU now: %d."), $held);
} elseif (($fp["enable"] ?? "0") === "1") {
	$ind_class = "danger";
	$ind_text = gettext("NPU OFFLOAD: SWITCHED ON, NOT WORKING");
	$ind_sub = gettext("The NPU did not accept it. See the driver's messages: dmesg | grep fp:");
} else {
	$ind_class = "warning";
	$ind_text = gettext("NPU OFFLOAD: OFF");
	$ind_sub = gettext("All traffic goes through pfSense (host path).");
}
if ($loaded && $st["ok"] && $fp_next !== (($fp["enable"] ?? "0") === "1")) {
	$ind_sub .= " " . ($fp_next ? gettext("It will be ON after the next restart.") : gettext("It will be OFF after the next restart."));
}
?>
<div class="alert alert-<?=$ind_class?>" style="text-align:center;padding:14px">
	<div style="font-size:30px;font-weight:bold;letter-spacing:1px"><?=htmlspecialchars($ind_text)?></div>
	<div style="font-size:15px;margin-top:4px"><?=htmlspecialchars($ind_sub)?></div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=gettext("Coprocessor")?>
	<span style="font-size:13px;font-weight:normal">&nbsp;<?=count($issues) === 0 ? gettext("all up") : htmlspecialchars(implode("; ", $issues))?></span></h2></div>
	<div class="panel-body table-responsive">
		<table class="table table-striped table-condensed">
			<tbody>
				<tr><td style="width:30%"><?=gettext("Driver xgs_armada")?></td><td><?=$loaded ? gettext("loaded") : gettext("not loaded")?> &nbsp; <?=htmlspecialchars($st["build"]["build"] ?? "")?></td></tr>
				<tr><td><?=gettext("Kernel version")?></td><td><?=htmlspecialchars($kver)?></td></tr>
				<tr><td><?=gettext("NPU handshake, heartbeat")?></td><td><?=htmlspecialchars(($st["build"]["hs_ok"] ?? "-") . ", " . ($st["build"]["heartbeat"] ?? "-"))?></td></tr>
				<tr><td><?=gettext("Data path stage (6 = up)")?></td><td><?=htmlspecialchars($dp["stage"] ?? "-")?> &nbsp; err=<?=htmlspecialchars($dp["err"] ?? "-")?></td></tr>
				<tr><td><?=gettext("Ports, receive queues")?></td><td><?=htmlspecialchars(($dp["ports"] ?? "-") . ", " . ($dp["queues"] ?? "-"))?></td></tr>
				<tr><td><?=gettext("Frames received, sent")?></td><td><?=htmlspecialchars(($dp["rx"] ?? "-") . ", " . ($dp["tx"] ?? "-"))?></td></tr>
				<tr><td><?=gettext("Dropped: transmit; receive (no tag, port down, bad buffer)")?></td><td><?=htmlspecialchars(($dp["tx_drop"] ?? "-") . "; " . ($dp["rx_notag"] ?? "-") . ", " . ($dp["rx_down"] ?? "-") . ", " . ($dp["rx_badcookie"] ?? "-"))?></td></tr>
				<tr><td><?=gettext("NPU flow offload (fast path), now")?></td><td><?=$fp_on ? gettext("ON") : ((($fp["enable"] ?? "0") === "1") ? gettext("switched on, not accepted by the NPU") : gettext("OFF: all traffic goes through pfSense"))?> &nbsp; <?=sprintf(gettext("connections held by the NPU: %d"), $held)?></td></tr>
				<tr><td><?=gettext("NPU flow offload at start-up")?></td><td><?=$fp_boot === null ? gettext("not set (off)") : ($fp_boot ? gettext("on") : gettext("off"))?></td></tr>
			</tbody>
		</table>
	</div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=gettext("Live frame rates")?></h2></div>
	<div class="panel-body table-responsive">
		<table class="table table-striped table-condensed">
			<thead><tr><th></th><th><?=gettext("Total")?></th><th><?=gettext("Frames/s")?></th><th><?=gettext("Highest")?></th></tr></thead>
			<tbody>
				<tr><td><?=gettext("Received from the NPU")?></td><td id="c-rx">-</td><td id="r-rx">-</td><td id="x-rx">-</td></tr>
				<tr><td><?=gettext("Sent to the NPU")?></td><td id="c-tx">-</td><td id="r-tx">-</td><td id="x-tx">-</td></tr>
				<tr><td><?=gettext("Dropped on transmit")?></td><td id="c-td">-</td><td id="r-td">-</td><td id="x-td">-</td></tr>
				<tr><td><?=gettext("Dropped on receive")?></td><td id="c-rb">-</td><td id="r-rb">-</td><td id="x-rb">-</td></tr>
			</tbody>
		</table>
		<span class="help-block"><?=gettext("Refreshed every second. Frames in both directions of a connection are counted, data and acknowledgements alike; the driver keeps no byte counters, so there is no Mbit/s figure. A full 1 Gbit/s TCP stream is about 90,000 frames a second.")?></span>
	</div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=gettext("NPU flow offload (fast path)")?>
	<span style="font-size:13px;font-weight:normal">&nbsp;<?=$fp_on ? gettext("on") : gettext("off")?></span></h2></div>
	<div class="panel-body table-responsive">
		<table class="table table-striped table-condensed">
			<tbody>
				<tr><td style="width:30%"><?=gettext("Connections handed to the NPU / taken back")?></td><td><?=htmlspecialchars(($fpp["create"] ?? "-") . " / " . ($fpp["reclaim"] ?? "-"))?> &nbsp; <?=sprintf(gettext("at most %s at a time"), htmlspecialchars($fpp["max_flows"] ?? "-"))?></td></tr>
				<tr><td><?=gettext("Next hops, flow updates programmed")?></td><td><?=htmlspecialchars(($fpp["nhop"] ?? "-") . ", " . ($fpp["mflow"] ?? "-"))?></td></tr>
				<tr><td><?=gettext("Commands refused by the NPU")?></td><td><?=htmlspecialchars($fpp["err"] ?? "-")?></td></tr>
				<tr><td><?=gettext("Frames the NPU named a flow for; forwarded frames recognised")?></td><td><?=htmlspecialchars(($fp["rx_flow"] ?? "-") . "; " . ($fpp["tx_echo"] ?? "-"))?></td></tr>
				<tr><td><?=gettext("TCP connections left on the host path (their start was not seen)")?></td><td><?=htmlspecialchars($fpp["no_ws"] ?? "-")?></td></tr>
			</tbody>
		</table>
<?php if (count($st["conns"]) > 0): ?>
		<table class="table table-striped table-condensed">
			<thead><tr><th><?=gettext("Slot")?></th><th><?=gettext("Protocol")?></th><th><?=gettext("Held by the NPU")?></th><th><?=gettext("Directions seen")?></th><th><?=gettext("Egress ports (interface ids)")?></th><th><?=gettext("Last seen by pfSense")?></th></tr></thead>
			<tbody>
<?php foreach ($st["conns"] as $n => $c): ?>
				<tr>
					<td><?=(int)$n?></td>
					<td><?=($c["proto"] ?? "") === "6" ? "TCP" : (($c["proto"] ?? "") === "17" ? "UDP" : htmlspecialchars($c["proto"] ?? "-"))?></td>
					<td><?=($c["created"] ?? "0") === "1" && ($c["dead"] ?? "0") === "0" ? gettext("yes") : "-"?></td>
					<td><?=htmlspecialchars($c["dirs"] ?? "-")?></td>
					<td><?=htmlspecialchars($c["lif"] ?? "-")?></td>
					<td><?=htmlspecialchars($c["seen"] ?? "-")?></td>
				</tr>
<?php endforeach; ?>
			</tbody>
		</table>
<?php endif; ?>
		<form method="post" action="xgs_armada_status.php">
			<button class="btn btn-success btn-sm" name="action" value="fp_on"><?=gettext("Offload at start-up ON")?></button>
			<button class="btn btn-warning btn-sm" name="action" value="fp_off"><?=gettext("Offload at start-up OFF")?></button>
			<span class="help-block"><?=gettext("With offload on, the NPU forwards established TCP and UDP connections between its ports by itself and pfSense sees only their first packets, so the frame rates above stay low while a transfer runs at full speed. The switch writes hw.xgs_armada.fp_enable in /boot/loader.conf.local and applies from the next restart. To check a running transfer: scripts/tests/npu-path-check.sh.")?></span>
		</form>
	</div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=gettext("Ports")?></h2></div>
	<div class="panel-body table-responsive">
		<table class="table table-striped table-condensed">
			<thead><tr><th><?=gettext("Faceplate")?></th><th><?=gettext("Interface")?></th><th><?=gettext("pfSense interface")?></th><th><?=gettext("Open")?></th><th><?=gettext("Link")?></th><th><?=gettext("Promiscuous")?></th></tr></thead>
			<tbody>
<?php foreach ($ports as $ifn => $p): ?>
				<tr>
					<td><?=$p["kind"] === "ext" ? htmlspecialchars(xgs_label($p["name"])) : gettext("internal")?></td>
					<td><?=htmlspecialchars($ifn)?></td>
					<td><?=htmlspecialchars($assigned[$ifn] ?? "-")?></td>
					<td><?=($p["open"] ?? "0") === "1" ? gettext("yes") : "-"?></td>
					<td><?=($p["link"] ?? "0") === "1" ? gettext("up") : "-"?></td>
					<td><?=($p["promisc"] ?? "0") === "1" ? gettext("yes") : "-"?></td>
				</tr>
<?php endforeach; ?>
<?php if (count($ports) === 0): ?>
				<tr><td colspan="6"><?=gettext("No ports: is the driver loaded and the data path up?")?></td></tr>
<?php endif; ?>
			</tbody>
		</table>
		<span class="help-block"><?=gettext("A port is opened, and its LED lights, once it is assigned and enabled in pfSense or ticked on the LAN bridge page.")?></span>
	</div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=gettext("Control and testing")?></h2></div>
	<div class="panel-body">
		<form method="post" action="xgs_armada_status.php" class="form-inline" style="margin-bottom:12px">
			<b><?=gettext("1. Idle poll interval")?></b> &nbsp;
			<input type="number" class="form-control" name="poll_ms" min="1" max="100" style="width:6em" value="<?=htmlspecialchars($poll_ms)?>"> ms &nbsp;
			<button class="btn btn-primary btn-sm" name="action" value="poll"><?=gettext("Set")?></button>
			<span class="help-block"><?=gettext("How often the driver looks for frames while none arrive. 1 ms gives the lowest latency; a higher value uses less CPU when idle. For every start-up, put hw.xgs_armada.poll_idle_ms in /boot/loader.conf.local.")?></span>
		</form>
		<form method="post" action="xgs_armada_status.php" class="form-inline">
			<b><?=gettext("2. Test record")?></b> &nbsp;
			<?=gettext("label")?> <input type="text" class="form-control" name="label" size="12" value="<?=htmlspecialchars((string)($_POST["label"] ?? "run"))?>"> &nbsp;
			<?=gettext("seconds")?> <input type="number" class="form-control" name="secs" min="5" max="300" style="width:6em" value="<?=(int)($_POST["secs"] ?? 30)?>"> &nbsp;
			<button class="btn btn-primary btn-sm" name="action" value="collect"><?=gettext("Collect")?></button>
			<span class="help-block"><?=gettext("Runs scripts/tests/xgs-collect.sh: press Collect, then start your test (iperf3 from a LAN client through the firewall, for example). The record holds the driver's counters every second, the busiest threads, interfaces, firewall rules and logs. It contains addresses of this firewall: remove them before you post any of it.")?></span>
		</form>
	</div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=gettext("Recent test records")?></h2></div>
	<div class="panel-body">
<?php if (count($logs) === 0): ?>
		<?=sprintf(gettext("None in %s."), XGS_LOGDIR)?>
<?php else: ?>
		<pre><?php foreach ($logs as $f) { echo htmlspecialchars(date("Y-m-d H:i:s", filemtime($f)) . "  " . sprintf("%9d", filesize($f)) . "  " . $f) . "\n"; } ?></pre>
<?php endif; ?>
	</div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=gettext("Diagnostics: the driver's status as it reports it")?></h2></div>
	<div class="panel-body">
		<pre><?=htmlspecialchars($st["raw"] !== "" ? $st["raw"] : gettext("no output"))?></pre>
	</div>
</div>

<script>
//<![CDATA[
(function () {
	var prev = null, hi = {};
	var rows = {rx: "rx", tx: "tx", td: "tx_drop", rb: "rx_bad"};
	function set(id, v) { var e = document.getElementById(id); if (e) { e.textContent = v; } }
	function tick() {
		fetch("xgs_armada_status.php?ajax=1", {credentials: "same-origin"}).then(function (r) { return r.json(); }).then(function (s) {
			var dt = prev ? s.t - prev.t : 0;
			for (var k in rows) {
				var cur = s[rows[k]];
				set("c-" + k, cur);
				if (dt > 0) {
					var rate = Math.max(0, Math.round((cur - prev[rows[k]]) / dt));
					hi[k] = Math.max(hi[k] || 0, rate);
					set("r-" + k, rate);
					set("x-" + k, hi[k]);
				}
			}
			prev = s;
		}).catch(function () {});
	}
	tick();
	setInterval(tick, 1000);
})();
//]]>
</script>

<?php include("foot.inc"); ?>
