<?php
// Smart Home Tools: one page with Devices, Discover, Groups, xLights and
// Settings tabs. Talks to the plugin's API at api/plugin-apis/SmartHome/.
// The stylesheet, script and Sevans artwork are inlined so the page works the
// same however FPP serves plugin files.
$shtDir = __DIR__;
function shtInline($rel) {
    global $shtDir;
    $p = $shtDir . "/" . $rel;
    return is_readable($p) ? file_get_contents($p) : "";
}
global $pluginSettings, $settings;
require_once __DIR__ . "/tapo_common.php";
if (!is_array($pluginSettings)) {
    $pluginSettings = array();
}
// Brings over a Kasa/Tapo account saved by the old TP-Link plugin, once.
$pluginSettings = tapoMigrateAccount($settings['configDirectory'], $pluginSettings);
$shtTapoEmail = isset($pluginSettings['TapoUsername']) ? $pluginSettings['TapoUsername'] : "";
$shtTapoSaved = !empty($pluginSettings['TapoAuthV2']) || !empty($pluginSettings['TapoAuthV1']);
// Saved before TPAP support: the TPAP hash comes with the next save.
$shtTapoNeedsTpap = $shtTapoSaved && empty($pluginSettings['TapoAuthTpap']);
?>
<style><?php echo shtInline("css/smarthome.css"); ?></style>

<div id="sht">
  <div class="sht-head">
    <div class="sht-logo-wrap"><?php echo str_replace('<svg ', '<svg class="sht-logo" role="img" aria-label="Sevans Technology" ', shtInline("assets/brand/sevans-logo-for-dark-bg.svg")); ?></div>
    <div class="sht-title">
      <h2>Smart Home Tools</h2>
      <span>Lights and plugs for your show, on your own network</span>
    </div>
    <div class="sht-spacer"></div>
    <div class="sht-stats" id="shtStats"></div>
  </div>

  <div class="sht-tabs" role="tablist">
    <button class="sht-tab active" data-tab="devices">Devices <span class="sht-count" id="shtCountDevices"></span></button>
    <button class="sht-tab" data-tab="discover">Discover</button>
    <button class="sht-tab" data-tab="groups">Groups</button>
    <button class="sht-tab" data-tab="xlights">xLights</button>
    <button class="sht-tab" data-tab="settings">Settings</button>
  </div>

  <!-- Devices -->
  <section class="sht-panel active" id="sht-devices">
    <div class="sht-bar">
      <input type="text" class="sht-search" id="shtSearch" placeholder="Search name, IP, group, brand">
      <select id="shtFilterBrand"><option value="">All brands</option></select>
      <select id="shtFilterGroup"><option value="">All groups</option></select>
      <select id="shtFilterOwner">
        <option value="">Show and home</option>
        <option value="sequence">In shows</option>
        <option value="external">Home / commands only</option>
      </select>
      <span id="shtBulkPresetBox"></span>
      <button class="sht-btn" id="shtRefresh" title="Ask every device how it is"><i class="fas fa-sync-alt"></i> Refresh</button>
      <button class="sht-btn" id="shtAllOff"><i class="fas fa-power-off"></i> All off</button>
    </div>
    <div class="sht-grid" id="shtDeviceGrid"></div>
  </section>

  <!-- Discover -->
  <section class="sht-panel" id="sht-discover">
    <div class="sht-note">Finds lights and plugs on your network. Devices on another subnet or VLAN than this FPP (for example <code>10.10.13.x</code>) need their range under <b>Also scan</b>; mesh Wi-Fi often drops broadcasts too.</div>
    <div class="sht-bar">
      <div class="sht-chips" id="shtBrandChips"></div>
    </div>
    <div class="sht-bar">
      <input type="text" id="shtRanges" class="sht-search" placeholder="Also scan, e.g. 10.10.13.0/24, 192.168.20.10-60">
      <label class="sht-check"><input type="checkbox" id="shtLocal"> Scan this FPP's networks address by address</label>
      <button class="sht-btn primary" id="shtDiscoverGo"><i class="fas fa-search"></i> Discover</button>
    </div>
    <div class="sht-progress" id="shtProgress"></div>
    <div id="shtFound"></div>
  </section>

  <!-- Groups -->
  <section class="sht-panel" id="sht-groups">
    <div class="sht-note">A group switches several devices at once, from here or from FPP commands (<code>SmartHome Set</code> with the group's name as the target). Click <b>New group</b> to make one and tick its devices; <b>Edit</b> on a group changes its devices or name.</div>
    <div class="sht-bar">
      <button class="sht-btn primary" id="shtNewGroup"><i class="fas fa-plus"></i> New group</button>
    </div>
    <div class="sht-grid" id="shtGroupGrid"></div>
  </section>

  <!-- xLights -->
  <section class="sht-panel" id="sht-xlights">
    <div id="shtXlStatus"></div>
    <ol class="sht-steps">
      <li><b>In xLights, Controllers tab:</b> add an Ethernet controller at the <b>end</b> of the list (adding it higher up shifts every controller after it). Name <code>SmartHome-FPP</code>, IP <code id="shtFppHost"></code>, protocol <b>DDP</b>, tick <b>Keep Channel Numbers</b>, channels <b id="shtXlCount">0</b>. Note the <b>Start Channel</b> xLights gives it.</li>
      <li><b>Here:</b> enter that start channel and click Save. Every device in shows gets its block from there; blocks never move once given.
        <div class="sht-bar" style="margin-top:10px">
          <input type="number" id="shtBase" min="1" placeholder="e.g. 10661" style="width:160px">
          <button class="sht-btn primary" id="shtBaseSave">Save start channel</button>
          <span class="sht-sub" id="shtBaseHint"></span>
        </div>
      </li>
      <li><b>Download</b> the models and import them in xLights (Layout tab: <b>Import</b> &rarr; choose the file). Then set the first model's start channel to <code>!SmartHome-FPP:1</code>; the others are placed relative to it.
        <div class="sht-bar" style="margin-top:10px">
          <a class="sht-btn gold" id="shtExport" href="plugin.php?plugin=fpp-plugin-smarthome-tools&amp;page=smarthome_export.php&amp;nopage=1"><i class="fas fa-download"></i> Download SmartHome.xmodel</a>
        </div>
      </li>
      <li><b>To control them live from xLights</b> (Output to Lights, Test tab): turn on <b>Channel Inputs</b> on this FPP. Shows uploaded to FPP don't need it.</li>
    </ol>
    <div class="sht-section"><h3>Channels</h3><span>Devices in shows, in channel order</span></div>
    <div id="shtChannelTable"></div>
  </section>

  <!-- Settings -->
  <section class="sht-panel" id="sht-settings">
    <div class="sht-section"><h3>Kasa / Tapo account</h3></div>
    <div class="sht-note">Tapo devices, and Kasa devices on TP-Link's newer KLAP protocol, log in with the TP-Link ID you use in the Kasa or Tapo app (both case-sensitive), and so do devices on TP-Link's newest login, TPAP (the KP125M on firmware 1.4, for one). The password isn't stored: only the hashes the devices check.<?php if ($shtTapoNeedsTpap) { ?> <b>Enter the password again and save</b> to add the hash TPAP devices need.<?php } ?></div>
    <div class="sht-bar">
      <input type="text" id="shtTapoEmail" placeholder="Email" autocomplete="username" value="<?php echo htmlspecialchars($shtTapoEmail, ENT_QUOTES, 'UTF-8'); ?>">
      <input type="password" id="shtTapoPassword" class="sht-search" style="background:var(--sht-ink-2);color:var(--sht-paper);border:1px solid var(--sht-line);border-radius:10px;padding:8px 12px;min-height:38px" autocomplete="new-password" placeholder="<?php echo $shtTapoSaved ? 'Saved (enter to change)' : 'Password'; ?>">
      <button class="sht-btn primary" id="shtTapoSave">Save account</button>
      <span class="sht-sub" id="shtTapoStatus"></span>
    </div>
    <div class="sht-section"><h3>About</h3></div>
    <div class="sht-note">
      Smart Home Tools by <b>Sevans Technology</b>. Press <b>F1</b> on this page, or open Help &rarr; Smart Home Tools, for the full guide.
      <br><a href="https://github.com/sevanstechnology/fpp-plugin-smarthome-tools" target="_blank">Source and issues on GitHub</a>
    </div>
  </section>

  <div class="sht-foot"><?php echo str_replace('<svg ', '<svg height="20" width="20" ', shtInline("assets/brand/sevans-mark-on-dark.svg")); ?> Sevans Technology &middot; Smart Home Tools for FPP</div>

  <div class="sht-modal" id="shtModal"><div class="sht-dialog" id="shtDialog"></div></div>
  <div class="sht-toast" id="shtToast"></div>
</div>

<script><?php echo shtInline("js/smarthome.js"); ?></script>
