<?php
// Finds WiZ bulbs and plugs on the local network. WiZ devices speak JSON over
// UDP port 38899 and answer:
//  - "registration", what the WiZ app broadcasts, with their MAC;
//  - "getSystemConfig" with their MAC, module name (which says bulb or
//    plug), firmware, and home/room ids.
// Both are broadcast on every interface, and can also be sent to every
// address of a range one by one, which gets through networks that drop
// broadcasts (mesh Wi-Fi, some access points) and reaches other subnets.
// Needs PHP's sockets extension (part of php-common on Debian/FPP).
//
// WiZ devices don't keep a name locally (names live in the WiZ cloud), so the
// Name column comes from the config, and Identify blinks a device to find it.

define('WIZ_PORT', 38899);
define('WIZ_SWEEP_MAX', 4096);

function wizRegistration() {
    return '{"method":"registration","params":{"phoneMac":"AAAAAAAAAAAA","register":false,"phoneIp":"1.2.3.4","id":"1"}}';
}

function wizNormalizeMac($mac) {
    $hex = strtoupper(preg_replace('/[^0-9A-Fa-f]/', '', (string)$mac));
    return strlen($hex) == 12 ? $hex : '';
}

function wizFormatMac($mac) {
    $n = wizNormalizeMac($mac);
    return $n === '' ? '' : implode(':', str_split($n, 2));
}

function wizLocalNetworks() {
    $nets = array();
    if (function_exists('net_get_interfaces')) {
        foreach (net_get_interfaces() as $iface) {
            foreach (isset($iface['unicast']) ? $iface['unicast'] : array() as $addr) {
                if (!isset($addr['family']) || $addr['family'] != AF_INET || empty($addr['netmask'])) {
                    continue;
                }
                $ip = ip2long($addr['address']);
                $mask = ip2long($addr['netmask']);
                if ($ip === false || $mask === false || ($ip & 0xff000000) == 0x7f000000) {
                    continue;
                }
                $nets[] = array($ip, $mask);
            }
        }
    }
    return $nets;
}

function wizBroadcastTargets() {
    $targets = array('255.255.255.255');
    foreach (wizLocalNetworks() as $net) {
        $targets[] = long2ip(($net[0] & $net[1]) | (~$net[1] & 0xffffffff));
    }
    return array_values(array_unique($targets));
}

// "192.168.1.0/24, 10.0.0.20-10.0.0.80, 10.0.0.20-80, 10.0.5.7" as a list of
// hosts. Returns array('hosts' => [...], 'error' => '').
function wizParseRanges($text) {
    $hosts = array();
    $errors = array();
    foreach (preg_split('/[\s,;]+/', trim((string)$text), -1, PREG_SPLIT_NO_EMPTY) as $part) {
        $first = $last = false;
        if (preg_match('#^(\d+\.\d+\.\d+\.\d+)/(\d{1,2})$#', $part, $m)) {
            $base = ip2long($m[1]);
            $bits = (int)$m[2];
            if ($base !== false && $bits >= 8 && $bits <= 32) {
                $mask = $bits == 32 ? 0xffffffff : (~((1 << (32 - $bits)) - 1) & 0xffffffff);
                $net = $base & $mask;
                $bcast = $net | (~$mask & 0xffffffff);
                list($first, $last) = $bits >= 31 ? array($net, $bcast) : array($net + 1, $bcast - 1);
            }
        } elseif (preg_match('#^(\d+\.\d+\.\d+\.\d+)-(\d+\.\d+\.\d+\.\d+|\d+)$#', $part, $m)) {
            $first = ip2long($m[1]);
            $last = strpos($m[2], '.') === false
                ? ($first === false ? false : (($first & 0xffffff00) | ((int)$m[2] & 0xff)))
                : ip2long($m[2]);
        } elseif (preg_match('#^\d+\.\d+\.\d+\.\d+$#', $part) && ip2long($part) !== false) {
            $first = $last = ip2long($part);
        }
        if ($first === false || $last === false || $last < $first) {
            $errors[] = "'$part' is not an address, a range like 192.168.1.20-192.168.1.80, or a subnet like 192.168.1.0/24";
            continue;
        }
        if (count($hosts) + ($last - $first + 1) > WIZ_SWEEP_MAX) {
            $errors[] = "'$part' has too many addresses; a scan covers at most " . WIZ_SWEEP_MAX . " (a /20)";
            continue;
        }
        for ($a = $first; $a <= $last; $a++) {
            $hosts[] = long2ip($a);
        }
    }
    return array('hosts' => array_values(array_unique($hosts)), 'error' => implode('; ', $errors));
}

// Every address of this box's own networks (a /24 around it for bigger ones).
function wizLocalSweepHosts() {
    $hosts = array();
    foreach (wizLocalNetworks() as $net) {
        list($ip, $mask) = $net;
        if ((~$mask & 0xffffffff) + 1 > 1024) {
            $mask = 0xffffff00;
        }
        $r = wizParseRanges(long2ip($ip & $mask) . '/' . substr_count(decbin($mask), '1'));
        foreach ($r['hosts'] as $h) {
            if ($h !== long2ip($ip)) {
                $hosts[] = $h;
            }
        }
    }
    return array_values(array_unique($hosts));
}

// What a module name ("ESP01_SHRGB1C_31") is, as pywizlight reads it.
function wizClassify($module) {
    $m = strtoupper((string)$module);
    if (strpos($m, 'SOCKET') !== false) return 'Plug';
    if (strpos($m, 'FANDIM') !== false) return 'Fan';
    if (strpos($m, 'RGB') !== false) return 'RGB';
    if (strpos($m, 'TW') !== false) return 'Tunable White';
    if (strpos($m, 'DW') !== false) return 'Dimmable White';
    return 'Unknown';
}

// The plugin's devicetype (as in plugin.wiz.json) for a class.
function wizTypeCode($class) {
    switch ($class) {
        case 'Plug': return 'switch';
        case 'Tunable White':
        case 'Dimmable White':
        case 'Fan': return 'white';
        default: return 'rgb';
    }
}

function wizTypeLabel($code) {
    $labels = array('rgb' => 'WiZ RGB Light', 'white' => 'WiZ White Light', 'switch' => 'WiZ Plug');
    return isset($labels[$code]) ? $labels[$code] : $code;
}

// Broadcasts (and sweeps) for `$seconds` and returns the devices that
// answered, keyed by IP. `$targets` and `$port` can be overridden for testing.
function wizDiscover($seconds = 2.0, $targets = null, $sweepHosts = array(), $port = WIZ_PORT) {
    if ($targets === null) {
        $targets = wizBroadcastTargets();
    }
    $sock = @socket_create(AF_INET, SOCK_DGRAM, SOL_UDP);
    if ($sock === false) {
        return array('error' => 'could not open a UDP socket: ' . socket_strerror(socket_last_error()));
    }
    socket_set_option($sock, SOL_SOCKET, SO_BROADCAST, 1);
    @socket_set_option($sock, SOL_SOCKET, SO_RCVBUF, 1 << 20);
    socket_set_nonblock($sock);

    $reg = wizRegistration();
    $cfg = '{"method":"getSystemConfig","params":{}}';
    $found = array();
    $asked = array();
    $rounds = 3;
    $round = 0;
    $queue = array();
    $start = microtime(true);
    $nextRound = $start;
    $deadline = $start + $seconds;
    while (true) {
        $now = microtime(true);
        if ($round < $rounds && $now >= $nextRound && count($queue) == 0) {
            $queue = array_merge($targets, $sweepHosts);
            $round++;
            $nextRound = $now + $seconds / $rounds;
        }
        if (count($queue) == 0 && $now >= $deadline) {
            break;
        }
        foreach (array_splice($queue, 0, 32) as $t) {
            @socket_sendto($sock, $reg, strlen($reg), 0, $t, $port);
            @socket_sendto($sock, $cfg, strlen($cfg), 0, $t, $port);
        }
        $read = array($sock);
        $write = null;
        $except = null;
        if (@socket_select($read, $write, $except, 0, count($queue) > 0 ? 2000 : 50000) < 1) {
            continue;
        }
        $data = '';
        $from = '';
        $fromPort = 0;
        while (@socket_recvfrom($sock, $data, 4096, 0, $from, $fromPort) > 0) {
            $j = json_decode($data, true);
            $r = isset($j['result']) && is_array($j['result']) ? $j['result'] : null;
            $mac = $r !== null && isset($r['mac']) ? wizNormalizeMac($r['mac']) : '';
            if ($mac === '') {
                continue;
            }
            if (!isset($found[$from])) {
                $found[$from] = array('ip' => $from, 'mac' => wizFormatMac($mac), 'module' => '', 'fw' => '',
                                      'homeId' => '', 'roomId' => '');
            }
            if (isset($r['moduleName']) && $r['moduleName'] !== '') {
                $found[$from]['module'] = (string)$r['moduleName'];
                $found[$from]['fw'] = isset($r['fwVersion']) ? (string)$r['fwVersion'] : '';
                $found[$from]['homeId'] = isset($r['homeId']) ? (string)$r['homeId'] : '';
                $found[$from]['roomId'] = isset($r['roomId']) ? (string)$r['roomId'] : '';
            } elseif (!isset($asked[$from])) {
                // Registration replies don't say what the device is; ask it.
                $asked[$from] = true;
                @socket_sendto($sock, $cfg, strlen($cfg), 0, $from, $port);
            }
        }
    }
    socket_close($sock);
    foreach ($found as $ip => $d) {
        $found[$ip]['class'] = wizClassify($d['module']);
        $found[$ip]['code'] = wizTypeCode($found[$ip]['class']);
    }
    uksort($found, function ($a, $b) { return ip2long($a) - ip2long($b); });
    return $found;
}

// One request, one reply: the decoded reply or null.
function wizRequest($ip, $json, $timeout = 0.3, $tries = 3, $port = WIZ_PORT) {
    $sock = @socket_create(AF_INET, SOCK_DGRAM, SOL_UDP);
    if ($sock === false) {
        return null;
    }
    socket_set_nonblock($sock);
    for ($i = 0; $i < $tries; $i++) {
        @socket_sendto($sock, $json, strlen($json), 0, $ip, $port);
        $until = microtime(true) + $timeout;
        while (microtime(true) < $until) {
            $read = array($sock);
            $write = null;
            $except = null;
            if (@socket_select($read, $write, $except, 0, 20000) < 1) {
                continue;
            }
            $data = '';
            $from = '';
            $fromPort = 0;
            if (@socket_recvfrom($sock, $data, 4096, 0, $from, $fromPort) > 0 && $from === $ip) {
                socket_close($sock);
                return json_decode($data, true);
            }
        }
    }
    socket_close($sock);
    return null;
}

// Blinks a device so you can tell which one it is, then puts it back how it
// was. Lights flash red; plugs click off and on.
function wizIdentify($ip, $port = WIZ_PORT, $pause = 0.4) {
    $before = wizRequest($ip, '{"method":"getPilot","params":{}}', 0.3, 3, $port);
    if (!isset($before['result']) || !is_array($before['result'])) {
        return array('ok' => false, 'error' => 'no answer from ' . $ip);
    }
    $p = $before['result'];
    $cfg = wizRequest($ip, '{"method":"getSystemConfig","params":{}}', 0.3, 2, $port);
    $plug = isset($cfg['result']['moduleName']) && wizClassify($cfg['result']['moduleName']) == 'Plug';
    $flash = $plug ? '{"method":"setPilot","params":{"state":true}}'
                   : '{"method":"setPilot","params":{"state":true,"r":255,"g":0,"b":0,"dimming":100}}';
    $dark = '{"method":"setPilot","params":{"state":false}}';
    for ($i = 0; $i < 3; $i++) {
        wizRequest($ip, $dark, 0.3, 2, $port);
        usleep((int)($pause * 1e6));
        wizRequest($ip, $flash, 0.3, 2, $port);
        usleep((int)($pause * 1e6));
    }
    $restore = wizRestoreParams($p, $plug);
    $ok = wizRequest($ip, json_encode(array('method' => 'setPilot', 'params' => $restore)), 0.3, 3, $port);
    return array('ok' => isset($ok['result']), 'error' => isset($ok['result']) ? '' : 'could not restore the light');
}

// setPilot params that bring a device back to what getPilot said.
function wizRestoreParams($p, $plug) {
    $on = !isset($p['state']) || $p['state'];
    if (!$on || $plug) {
        return array('state' => (bool)$on);
    }
    $out = array('state' => true);
    if (isset($p['dimming'])) {
        $out['dimming'] = max(10, min(100, (int)$p['dimming']));
    }
    if (!empty($p['sceneId'])) {
        $out['sceneId'] = (int)$p['sceneId'];
        if (isset($p['speed'])) {
            $out['speed'] = (int)$p['speed'];
        }
    } elseif (isset($p['r']) || isset($p['g']) || isset($p['b'])) {
        foreach (array('r', 'g', 'b', 'c', 'w') as $k) {
            if (isset($p[$k])) {
                $out[$k] = (int)$p[$k];
            }
        }
    } elseif (!empty($p['temp'])) {
        $out['temp'] = (int)$p['temp'];
    }
    return $out;
}

// Compares what was found with plugin.wiz.json's entries. Sets on each found
// device: 'entry' (to add, or null), 'moved' (IPs of entries with this MAC
// elsewhere), 'learn' (configured at this IP but without its MAC),
// 'configured' (bool) and 'configName'.
function wizMatchConfig(&$found, $config) {
    if (!is_array($config)) {
        $config = array();
    }
    foreach ($found as $ip => $d) {
        $mac = wizNormalizeMac($d['mac']);
        $moved = array();
        $learn = false;
        $here = false;
        $name = '';
        foreach ($config as $e) {
            if (!is_array($e) || !isset($e['ip'])) {
                continue;
            }
            $emac = wizNormalizeMac(isset($e['mac']) ? $e['mac'] : '');
            if ($emac !== '' && $emac === $mac && $e['ip'] !== $ip) {
                $moved[] = $e['ip'];
                $name = isset($e['name']) ? $e['name'] : $name;
            } elseif ($e['ip'] === $ip) {
                $here = true;
                $name = isset($e['name']) ? $e['name'] : $name;
                if ($emac === '') {
                    $learn = true;
                }
            }
        }
        $found[$ip]['moved'] = array_values(array_unique($moved));
        $found[$ip]['learn'] = $learn;
        $found[$ip]['configured'] = $here;
        $found[$ip]['configName'] = $name;
        $found[$ip]['entry'] = ($here || count($moved) > 0) ? null : array(
            'ip' => $ip, 'mac' => $d['mac'], 'name' => '', 'startchannel' => 0, 'devicetype' => $d['code'],
            'kelvin' => $d['class'] == 'Tunable White' || $d['class'] == 'RGB' ? 2700 : 0);
    }
}

function wizMissingEntries($found, $config) {
    $ips = array();
    $macs = array();
    foreach ($found as $ip => $d) {
        $ips[$ip] = true;
        $macs[wizNormalizeMac($d['mac'])] = true;
    }
    $missing = array();
    foreach (is_array($config) ? $config : array() as $e) {
        if (!is_array($e) || empty($e['ip'])) {
            continue;
        }
        $mac = wizNormalizeMac(isset($e['mac']) ? $e['mac'] : '');
        if (!isset($ips[$e['ip']]) && ($mac === '' || !isset($macs[$mac]))) {
            $missing[] = $e;
        }
    }
    return $missing;
}
