<?php
// Builds the xLights .xmodel for smarthome_export.php (kept apart so tests
// can call it without FPP).

// xLights model names: letters, digits, spaces, - and _ only; unique.
function shtModelName($name, &$used) {
    $n = trim(preg_replace('/\s+/', ' ', preg_replace('/[^A-Za-z0-9 _\-]/', ' ', (string)$name)));
    if ($n === '') {
        $n = 'Smart Home Device';
    }
    $base = $n;
    $i = 2;
    while (isset($used[strtolower($n)])) {
        $n = $base . ' ' . $i++;
    }
    $used[strtolower($n)] = true;
    return $n;
}

function shtChannelCount($d) {
    $kind = isset($d['kind']) ? $d['kind'] : 'light-rgb';
    if ($kind === 'light-rgb') return 3;
    if ($kind === 'pixels') return max(0, (int)(isset($d['pixelCount']) ? $d['pixelCount'] : 0)) * 3;
    return 1;
}

// Returns the .xmodel text, or null when no show device has channels.
function shtBuildXmodel($reg) {
    $devices = array();
    foreach (isset($reg['devices']) && is_array($reg['devices']) ? $reg['devices'] : array() as $d) {
        if (isset($d['owner']) && $d['owner'] === 'sequence' && !empty($d['channelStart']) && shtChannelCount($d) > 0) {
            $devices[] = $d;
        }
    }
    if (count($devices) == 0) {
        return null;
    }
    usort($devices, function ($a, $b) { return $a['channelStart'] - $b['channelStart']; });
    $used = array();
    $anchorName = null;
    $anchorStart = 0;
    $doc = new DOMDocument('1.0', 'UTF-8');
    $doc->formatOutput = true;
    $root = $doc->createElement('models');
    $root->setAttribute('type', 'exported');
    $doc->appendChild($root);
    foreach ($devices as $i => $d) {
        $kind = isset($d['kind']) ? $d['kind'] : 'light-rgb';
        $name = shtModelName((isset($d['name']) && $d['name'] !== '') ? $d['name'] : $d['ip'], $used);
        $nodes = $kind === 'pixels' ? max(1, (int)$d['pixelCount']) : 1;
        $m = $doc->createElement('model');
        $m->setAttribute('name', $name);
        $m->setAttribute('DisplayAs', 'Single Line');
        $m->setAttribute('StringType', ($kind === 'light-rgb' || $kind === 'pixels') ? 'RGB Nodes' : 'Single Color White');
        $m->setAttribute('NumStrings', '1');
        $m->setAttribute('NodesPerString', (string)$nodes);
        $m->setAttribute('LightsPerNode', '1');
        if ($anchorName === null) {
            $anchorName = $name;
            $anchorStart = (int)$d['channelStart'];
            $m->setAttribute('StartChannel', '!SmartHome-FPP:1');
        } else {
            // Relative to the anchor's first channel: @Anchor:1 is the anchor itself.
            $m->setAttribute('StartChannel', '@' . $anchorName . ':' . ((int)$d['channelStart'] - $anchorStart + 1));
        }
        $m->setAttribute('LayoutGroup', 'Default');
        $m->setAttribute('Description', 'Smart Home Tools: ' . (isset($d['brand']) ? $d['brand'] : '') . ' ' . $d['ip'] .
                         ' (FPP channel ' . (int)$d['channelStart'] . ')');
        // Laid out in a row, 40 units apart; drag them where they belong.
        $x = 40.0 * $i;
        $m->setAttribute('WorldPosX', sprintf('%.6f', $x));
        $m->setAttribute('WorldPosY', '0.000000');
        $m->setAttribute('WorldPosZ', '0.000000');
        $m->setAttribute('X2', sprintf('%.6f', $nodes > 1 ? 30.0 : 10.0));
        $m->setAttribute('Y2', '0.000000');
        $m->setAttribute('Z2', '0.000000');
        $m->setAttribute('PixelSize', $nodes > 1 ? '2' : '8');
        $m->setAttribute('Antialias', '1');
        $m->setAttribute('Transparency', '0');
        $m->setAttribute('versionNumber', '8');
        $root->appendChild($m);
    }
    return $doc->saveXML();
}
