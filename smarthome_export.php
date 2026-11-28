<?php
// Downloads SmartHome.xmodel: every show device as an xLights model, in one
// file (plugin.php?plugin=fpp-plugin-smarthome-tools&page=smarthome_export.php&nopage=1).
//
// xLights (2026) reads an .xmodel with a <models> root and imports every model
// in it. On import it resets the first model's start channel, but keeps start
// channels written relative to another model ("@Model:n"). So the first model
// (lowest channel) is the anchor, and every other model is placed relative to
// it; after importing, the user sets the anchor to !SmartHome-FPP:1.
require_once "common.php";
require_once __DIR__ . "/smarthome_export_common.php";

$regFile = $settings['configDirectory'] . "/plugin.smarthome.json";
$reg = file_exists($regFile) ? json_decode(file_get_contents($regFile), true) : null;
if (!is_array($reg)) {
    header("Content-Type: text/plain");
    http_response_code(404);
    echo "Smart Home Tools has no devices yet.";
    return;
}
$xml = shtBuildXmodel($reg);
if ($xml === null) {
    header("Content-Type: text/plain");
    http_response_code(409);
    echo "No devices in shows have channels yet. On the xLights tab, set the start channel first.";
    return;
}
header("Content-Type: application/xml");
header("Content-Disposition: attachment; filename=\"SmartHome.xmodel\"");
header("Cache-Control: no-store");
echo $xml;
