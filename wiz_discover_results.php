<?php
// Runs discovery and returns the results table as an HTML fragment for the
// About page (plugin.php?plugin=fpp-plugin-smarthome-tools&page=wiz_discover_results.php&nopage=1).
//   sweep=1    also probe every address of this box's own networks
//   range=...  also probe these addresses (192.168.20.0/24, 10.0.0.20-80, ...)
require_once "common.php";
require_once __DIR__ . "/wiz_discover_common.php";

header("Content-Type: text/html; charset=utf-8");
header("Cache-Control: no-store");

function wizH($v) {
    return htmlspecialchars((string)$v, ENT_QUOTES, 'UTF-8');
}

if (!function_exists('socket_create')) {
    echo "<p>Discovery needs PHP's sockets extension, which is missing on this system.</p>\n";
    return;
}

set_time_limit(60);
$sweepHosts = array();
$notes = array();
if (!empty($_GET['sweep'])) {
    $sweepHosts = wizLocalSweepHosts();
}
if (isset($_GET['range']) && trim($_GET['range']) !== '') {
    $r = wizParseRanges($_GET['range']);
    if ($r['error'] !== '') {
        $notes[] = $r['error'];
    }
    $sweepHosts = array_values(array_unique(array_merge($sweepHosts, $r['hosts'])));
}

$found = wizDiscover(count($sweepHosts) > 0 ? 3.0 : 2.0, null, $sweepHosts);
if (isset($found['error'])) {
    echo "<p>" . wizH($found['error']) . "</p>\n";
    return;
}
$cfgFile = $settings['configDirectory'] . "/plugin.wiz.json";
$cfg = file_exists($cfgFile) ? json_decode(file_get_contents($cfgFile), true) : array();
if (!is_array($cfg)) {
    $cfg = array();
}
wizMatchConfig($found, $cfg);
$missing = wizMissingEntries($found, $cfg);

foreach ($notes as $n) {
    echo "<p class='warning'>" . wizH($n) . "</p>\n";
}
$how = count($sweepHosts) > 0
    ? " (broadcast, plus " . count($sweepHosts) . " address" . (count($sweepHosts) == 1 ? "" : "es") . " one by one)"
    : " (broadcast)";
if (count($found) == 0) {
    echo "<p>No WiZ devices answered" . wizH($how) . ". If yours are on another subnet or VLAN, or your Wi-Fi drops broadcasts, " .
         "tick <b>Scan addresses one by one</b> or enter their range and run discovery again. Also check that local communication " .
         "is allowed in the WiZ app's settings.</p>\n";
} else {
    echo "<p>Found " . count($found) . " device" . (count($found) == 1 ? '' : 's') . wizH($how) . ".</p>\n";
    $learn = array();
    echo "<table class='fppSelectableRowTable' style='width:100%'><thead><tr class='fppTableHeader'>";
    foreach (array('IP', 'Name (from config)', 'Kind', 'Module', 'Firmware', 'MAC', 'Room', 'Use Plugin Type', '', '') as $h) {
        echo "<th>" . $h . "</th>";
    }
    echo "</tr></thead><tbody>\n";
    foreach ($found as $d) {
        echo "<tr>";
        foreach (array($d['ip'], $d['configName'], $d['class'], $d['module'], $d['fw'], $d['mac'], $d['roomId'], wizTypeLabel($d['code'])) as $v) {
            echo "<td>" . wizH($v) . "</td>";
        }
        echo "<td><input type='button' class='buttons genericButton' value='Identify' data-ip='" . wizH($d['ip']) .
             "' onclick='WizIdentify(this);' title='Blink this device, then put it back as it was' /></td><td>";
        if (count($d['moved']) > 0) {
            echo "Moved from " . wizH(implode(', ', $d['moved'])) . "<br>";
            echo "<input type='button' class='buttons genericButton' value='Update IP' data-mac='" . wizH($d['mac']) .
                 "' data-ip='" . wizH($d['ip']) . "' onclick='WizUpdateMovedDevice(this);' />";
        } elseif ($d['entry'] !== null) {
            echo "<input type='text' size='12' class='wizNewName' placeholder='Name' /> ";
            echo "<input type='button' class='buttons genericButton' value='Add' data-entry='" .
                 wizH(json_encode($d['entry'])) . "' onclick='WizAddDiscoveredDevice(this);' />";
        } else {
            echo "Added";
        }
        if ($d['learn']) {
            $learn[] = array('ip' => $d['ip'], 'mac' => $d['mac']);
        }
        echo "</td></tr>\n";
    }
    echo "</tbody></table>\n";
    if (count($learn) > 0) {
        echo "<p>" . count($learn) . " configured device" . (count($learn) == 1 ? " doesn't" : "s don't") .
             " have a MAC address saved yet. With it, the plugin finds a device again when your router gives it a new IP. " .
             "<input type='button' class='buttons genericButton' value='Remember MAC addresses' data-learn='" .
             wizH(json_encode($learn)) . "' onclick='WizLearnMacs(this);' /></p>\n";
    }
    echo "<p>WiZ devices don't store their app names locally, so give each one a name here (Identify blinks it so you can tell which is which). " .
         "Names work in place of IPs in the plugin's commands. Added devices get start channel 0 (commands only); set one on the Config page to drive a device from a sequence.</p>\n";
}
if (count($missing) > 0) {
    $list = array();
    foreach ($missing as $e) {
        $list[] = wizH($e['ip'] . (isset($e['name']) && $e['name'] !== '' ? " (" . $e['name'] . ")" : ''));
    }
    echo "<p><b>Not found:</b> " . implode(', ', array_unique($list)) . ". These configured devices didn't answer; " .
         "they may be off or on another network (try the address scan).</p>\n";
}
