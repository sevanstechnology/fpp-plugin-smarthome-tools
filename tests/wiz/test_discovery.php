<?php
// Runs the PHP discovery against fake_wiz.py (127.0.0.1 = RGB bulb,
// 127.0.0.2 = plug). Usage: php test_discovery.php PORT
require __DIR__ . "/../../wiz_discover_common.php";
$failures = 0;
function check($cond, $what) { global $failures; if (!$cond) { $failures++; fwrite(STDERR, "  FAIL $what\n"); } }
$port = (int)$argv[1];

echo "discovery by probing addresses\n";
$found = wizDiscover(0.6, array('127.255.255.255'), array('127.0.0.1', '127.0.0.2', '127.0.0.3'), $port);
check(count($found) == 2, "two devices found");
check(array_keys($found) == array('127.0.0.1', '127.0.0.2'), "sorted by address");
$b = $found['127.0.0.1'];
check($b['mac'] == 'A8:BB:50:00:00:01' && $b['module'] == 'ESP01_SHRGB1C_31' && $b['fw'] == '1.31.0', "bulb fields");
check($b['class'] == 'RGB' && $b['code'] == 'rgb' && $b['roomId'] == '55', "bulb kind");
$p = $found['127.0.0.2'];
check($p['class'] == 'Plug' && $p['code'] == 'switch', "plug kind");

echo "no broadcast reaches loopback fakes, so nothing is found without the sweep\n";
check(count(wizDiscover(0.3, array('127.255.255.255'), array(), $port)) == 0, "broadcast only finds nothing here");

echo "classification\n";
check(wizClassify('ESP06_SHDW9_01') == 'Dimmable White' && wizTypeCode('Dimmable White') == 'white', "DW");
check(wizClassify('ESP05_SHTW_21') == 'Tunable White', "TW");
check(wizClassify('ESP10_SOCKET_06') == 'Plug', "socket");
check(wizClassify('') == 'Unknown' && wizTypeCode('Unknown') == 'rgb', "unknown defaults to RGB");

echo "ranges\n";
$r = wizParseRanges('10.0.0.1-3 10.0.0.9/32');
check($r['hosts'] == array('10.0.0.1', '10.0.0.2', '10.0.0.3', '10.0.0.9') && $r['error'] == '', "ranges");
check(wizParseRanges('10.0.0.0/8')['error'] != '', "huge range refused");

echo "matching with the config\n";
$cfg = array(
    array('ip' => '10.0.0.50', 'mac' => 'a8bb50000001', 'name' => 'Porch'),  // the bulb, at an old IP
    array('ip' => '127.0.0.2', 'name' => 'Tree'),                            // the plug, no MAC yet
    array('ip' => '10.0.0.77', 'name' => 'Gone'),
);
wizMatchConfig($found, $cfg);
check($found['127.0.0.1']['moved'] == array('10.0.0.50') && $found['127.0.0.1']['entry'] === null, "moved bulb");
check($found['127.0.0.1']['configName'] == 'Porch', "moved bulb keeps its name");
check($found['127.0.0.2']['learn'] && $found['127.0.0.2']['configured'] && $found['127.0.0.2']['entry'] === null, "plug learns its MAC");
$missing = wizMissingEntries($found, $cfg);
check(count($missing) == 1 && $missing[0]['name'] == 'Gone', "missing listed");
wizMatchConfig($found, array());
check($found['127.0.0.2']['entry']['devicetype'] == 'switch' && $found['127.0.0.2']['entry']['mac'] == 'A8:BB:50:00:00:02', "new plug entry");
check($found['127.0.0.1']['entry']['kelvin'] == 2700, "new bulb gets a default Kelvin");

echo "identify blinks and puts the bulb back\n";
wizRequest('127.0.0.1', '{"method":"test_reset"}', 0.3, 2, $port);
wizRequest('127.0.0.1', '{"method":"setPilot","params":{"state":true,"r":0,"g":0,"b":255,"dimming":40}}', 0.3, 2, $port);
wizRequest('127.0.0.1', '{"method":"test_log"}', 0.3, 2, $port);
$r = wizIdentify('127.0.0.1', $port, 0.01);
check($r['ok'], "identify ok");
$log = wizRequest('127.0.0.1', '{"method":"test_log"}', 0.3, 2, $port)['result']['pilots'];
check(count($log) == 7, "3 blinks and a restore");
$last = end($log);
check($last == array('state' => true, 'dimming' => 40, 'r' => 0, 'g' => 0, 'b' => 255), "restored to blue at 40%");

echo "identify clicks a plug and leaves it as it was\n";
wizRequest('127.0.0.2', '{"method":"test_reset"}', 0.3, 2, $port);
$r = wizIdentify('127.0.0.2', $port, 0.01);
$log = wizRequest('127.0.0.2', '{"method":"test_log"}', 0.3, 2, $port)['result']['pilots'];
check($r['ok'] && end($log) == array('state' => false), "plug restored to off");

echo "restore params\n";
check(wizRestoreParams(array('state' => true, 'sceneId' => 27, 'speed' => 120, 'dimming' => 80), false) ==
      array('state' => true, 'dimming' => 80, 'sceneId' => 27, 'speed' => 120), "scene");
check(wizRestoreParams(array('state' => true, 'temp' => 3000, 'dimming' => 5), false) ==
      array('state' => true, 'dimming' => 10, 'temp' => 3000), "white, dimming clamped");

echo "a device that isn't there\n";
$t = microtime(true);
check(!wizIdentify('127.0.0.9', $port)['ok'] && microtime(true) - $t < 2, "fails quickly");

echo $failures === 0 ? "discovery checks passed\n" : "$failures discovery failures\n";
exit($failures === 0 ? 0 : 1);
