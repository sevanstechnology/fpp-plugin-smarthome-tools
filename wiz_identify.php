<?php
// POST ip=... here (plugin.php?plugin=fpp-plugin-smarthome-tools&page=wiz_identify.php&nopage=1)
// to blink that WiZ device and put it back as it was.
require_once "common.php";
require_once __DIR__ . "/wiz_discover_common.php";

header("Content-Type: application/json");
if ($_SERVER['REQUEST_METHOD'] !== 'POST') {
    http_response_code(405);
    echo json_encode(array('ok' => false, 'error' => 'POST only'));
    return;
}
$ip = isset($_POST['ip']) ? trim($_POST['ip']) : '';
if (filter_var($ip, FILTER_VALIDATE_IP, FILTER_FLAG_IPV4) === false) {
    http_response_code(400);
    echo json_encode(array('ok' => false, 'error' => 'not an IPv4 address'));
    return;
}
$r = wizIdentify($ip);
if (!$r['ok']) {
    http_response_code(502);
}
echo json_encode($r);
