<?php
// Checks the xLights export against what xLights 2026 reads (see
// smarthome_export_common.php): a <models> root, Single Line models, the
// first one as the anchor and the rest placed relative to it.
require __DIR__ . "/../smarthome_export_common.php";
$failures = 0;
function check($cond, $what) { global $failures; if (!$cond) { $failures++; fwrite(STDERR, "  FAIL $what\n"); } }

echo "xLights export\n";
check(shtBuildXmodel(array('devices' => array())) === null, "nothing to export");
$reg = array('devices' => array(
    array('name' => 'Porch "Bulb"/1', 'ip' => '10.0.0.5', 'brand' => 'wiz', 'kind' => 'light-rgb', 'owner' => 'sequence', 'channelStart' => 10661),
    array('name' => 'Tree Plug', 'ip' => '10.0.0.6', 'brand' => 'tplink', 'kind' => 'plug', 'owner' => 'sequence', 'channelStart' => 10664),
    array('name' => 'Twinkly', 'ip' => '10.0.0.7', 'brand' => 'twinkly', 'kind' => 'pixels', 'pixelCount' => 250, 'owner' => 'sequence', 'channelStart' => 10670),
    array('name' => 'Tree Plug', 'ip' => '10.0.0.8', 'brand' => 'tplink', 'kind' => 'outlet', 'owner' => 'sequence', 'channelStart' => 10665),
    array('name' => 'Kitchen', 'ip' => '10.0.0.9', 'brand' => 'tplink', 'kind' => 'plug', 'owner' => 'external', 'channelStart' => 0),
));
$xml = shtBuildXmodel($reg);
$doc = new DOMDocument();
check($doc->loadXML($xml), "valid XML");
$root = $doc->documentElement;
check($root->nodeName === 'models' && $root->getAttribute('type') === 'exported', "models root");
$m = $root->getElementsByTagName('model');
check($m->length === 4, "only the four show devices");
check($m->item(0)->getAttribute('name') === 'Porch Bulb 1', "names cleaned for xLights");
check($m->item(0)->getAttribute('StartChannel') === '!SmartHome-FPP:1', "anchor on the controller");
check($m->item(1)->getAttribute('StartChannel') === '@Porch Bulb 1:4', "plug 3 channels after the anchor");
check($m->item(2)->getAttribute('name') === 'Tree Plug 2' && $m->item(2)->getAttribute('StartChannel') === '@Porch Bulb 1:5', "duplicate name made unique, in channel order");
check($m->item(3)->getAttribute('NodesPerString') === '250' && $m->item(3)->getAttribute('StringType') === 'RGB Nodes', "Twinkly as 250 pixels");
check($m->item(1)->getAttribute('StringType') === 'Single Color White' && $m->item(1)->getAttribute('NodesPerString') === '1', "plug as one channel");
foreach (array(0, 1, 2, 3) as $i) {
    check($m->item($i)->getAttribute('DisplayAs') === 'Single Line', "Single Line $i");
}
echo $failures === 0 ? "export checks passed\n" : "$failures export failures\n";
exit($failures === 0 ? 0 : 1);
