<style>
.sht-help h2 { margin-top: 0; }
.sht-help h3 { margin-top: 1.4em; }
.sht-help td, .sht-help th { padding: 3px 10px 3px 0; vertical-align: top; }
.sht-help code { white-space: nowrap; }
</style>
<div class="sht-help">
<h2>Smart Home Tools</h2>

<p>Smart Home Tools controls smart lights and plugs from FPP, over your own network with no cloud service. They can be used in your shows, switched from playlists with FPP commands, or simply turned on and off from this page.</p>

<p>Supported: TP-Link Kasa and Tapo, WiZ, WLED, Govee, LIFX, Philips Hue, Twinkly, Shelly, Tasmota and Yeelight.</p>

<p>The page has five tabs: <b>Devices</b>, <b>Discover</b>, <b>Groups</b>, <b>xLights</b> and <b>Settings</b>.</p>

<h3>Getting started</h3>
<ol>
  <li><b>Discover:</b> click <b>Discover</b>. If your devices are on another subnet or VLAN than this FPP, enter that range under <b>Also scan</b> first, for example <code>10.10.13.0/24</code>.</li>
  <li>Tick the devices you want, then click <b>Add selected</b>. Tick <b>Use in shows</b> only for devices your sequences should drive.</li>
  <li><b>Devices:</b> click a card's <b>&hellip;</b> to rename it, group it, or choose who controls it.</li>
  <li>For devices in shows, follow the steps on the <b>xLights</b> tab.</li>
</ol>

<h3>Devices</h3>
<p>Each device has a card with an online dot, an on/off switch and, for lights, brightness and colour.</p>
<ul>
  <li><b>WLED cards</b> also list the presets saved on that WLED; the one running is marked &#9654;.</li>
  <li><b>WLED preset</b> (next to Refresh) starts a preset by name on every WLED shown that has it, so the search and filters choose which WLEDs.</li>
  <li><b>Search and filters</b> narrow the cards by name, IP, brand, group, or whether a device is in shows.</li>
  <li><b>Refresh</b> asks every device how it is right now.</li>
  <li><b>All off</b> turns off the devices currently shown.</li>
</ul>
<p>The <b>&hellip;</b> menu on a card has:</p>
<ul>
  <li><b>Name</b> and <b>Group</b>.</li>
  <li><b>Who controls it:</b>
    <ul>
      <li><b>Shows</b>: the device gets channels, and sequences drive it.</li>
      <li><b>Home Assistant / schedule / commands only</b>: no channels, and shows never touch it. Use this for anything another system already controls.</li>
    </ul>
  </li>
  <li><b>Kind</b> (RGB light, white light or plug). For WLED this is <b>pixels</b> (every LED its own channels) or <b>one colour light</b> (3 channels for the whole strip).</li>
  <li><b>Identify</b> flashes the light or clicks the plug, so you can tell which device is which.</li>
  <li><b>Remove</b> takes the device out of this plugin. The device itself is not changed.</li>
</ul>

<h3>Discover</h3>
<ul>
  <li>Click a brand to leave it out of the scan.</li>
  <li>Broadcasts don't cross routers, and mesh Wi-Fi often drops them. For devices on another subnet or VLAN, enter a range under <b>Also scan</b>:
    <ul>
      <li>a subnet, like <code>192.168.20.0/24</code>;</li>
      <li>a span, like <code>10.0.0.20-80</code>;</li>
      <li>or single addresses.</li>
    </ul>
    Or tick <b>Scan this FPP's networks address by address</b>.
  </li>
  <li>Results are grouped:
    <ul>
      <li><b>New</b>: devices not added yet.</li>
      <li><b>Moved</b>: a device you already added that is now at a different IP. It is matched by its MAC address, and <b>Update IP</b> fixes it.</li>
      <li><b>Needs pairing</b>: Hue bridges.</li>
      <li><b>Found, can't control</b>: each card says why.</li>
      <li><b>Already added</b>.</li>
    </ul>
  </li>
  <li>A WLED that is already one of this FPP's Channel Outputs is marked. Leave it on <b>Home / commands</b> so a show doesn't drive it twice.</li>
</ul>
<p>Devices are also followed automatically: when one stops answering, the plugin looks for its MAC address on the network and switches to its new IP.</p>

<h3>Groups</h3>
<p>A group switches several devices at once, from this tab or from FPP commands: use the group's name as the target.</p>
<ul>
  <li><b>New group:</b> give it a name, tick its devices (the search box narrows the list), and click <b>Save</b>.</li>
  <li><b>Edit</b> on a group card changes its name or devices, or deletes the group. Deleting a group leaves its devices as they are.</li>
  <li>You can also set one device's group from its card's <b>&hellip;</b> menu, or put new devices in a group as you add them on the Discover tab.</li>
</ul>
<p>A group with WLEDs in it also has a <b>WLED preset</b> list. Choosing a preset starts it on every WLED in the group, looked up by name on each one, so the preset can have a different number on each WLED.</p>

<h3>xLights</h3>
<p>Devices in shows get a block of channels:</p>
<ul>
  <li>3 for a colour light;</li>
  <li>1 for a white light or plug;</li>
  <li>3 per LED for WLED and Twinkly pixels.</li>
</ul>
<p>Once a device has its block, the block never moves. To set up xLights:</p>
<ol>
  <li>In xLights, add an Ethernet controller at the <b>end</b> of the controller list:
    <ul>
      <li>IP: this FPP;</li>
      <li>protocol <b>DDP</b>, with <b>Keep Channel Numbers</b> ticked;</li>
      <li>channels: the number this tab shows.</li>
    </ul>
  </li>
  <li>Enter the start channel xLights gives that controller, then click <b>Save start channel</b>.</li>
  <li><b>Download SmartHome.xmodel</b> and import it on xLights' Layout tab.</li>
  <li>Render and upload your sequences as usual.</li>
</ol>
<p>FPP only reads the sequence channels that one of its outputs uses. The plugin therefore keeps an entry of its own under <b>Channel Outputs &rarr; Other</b> covering these channels. Don't delete it; the plugin puts it back. When that entry changes, this tab asks you to <b>restart FPPD</b>.</p>
<p>To drive the devices live from xLights (Output to Lights, the Test tab), also turn on <b>Input/Output Setup &rarr; Channel Inputs</b>. Uploaded shows don't need it.</p>

<h3>In a show</h3>
<ul>
  <li><b>Plugs:</b> a channel at 127 or more means on.</li>
  <li><b>Sends:</b> each device has its own sender that always sends the newest state, waits for the reply, and retries a missed one. A slow device never holds up the show.</li>
  <li><b>Yeelight:</b> marked <b>Slow</b>. It takes about one command a second, so it isn't for fast effects.</li>
  <li><b>WLED:</b> frames go over DDP. When the show has been dark and still for 5 seconds the plugin stops sending, and the WLED goes back to its own preset or effect.</li>
</ul>

<h3>FPP commands</h3>
<p>Use these in playlists, schedules and buttons. A target can be a device name, a group, an IP, or <code>all</code>; separate several with commas.</p>
<table>
  <tr><td><code>SmartHome Set</code></td><td>on, off or toggle</td></tr>
  <tr><td><code>SmartHome Color</code></td><td>red, green, blue, brightness %</td></tr>
  <tr><td><code>SmartHome White</code></td><td>colour temperature (2200&ndash;6500 K), brightness %</td></tr>
  <tr><td><code>SmartHome Scene</code></td><td>a built-in WiZ scene, brightness %, speed</td></tr>
  <tr><td><code>SmartHome WLED Preset</code></td><td>preset name (the editor lists the names saved on your WLEDs) or number, brightness %</td></tr>
  <tr><td><code>SmartHome All On</code> / <code>All Off</code></td><td>every device</td></tr>
</table>
<p>The older <code>TPLink &hellip;</code> and <code>WiZ &hellip;</code> commands still work, so existing playlists keep running.</p>

<h3>Settings</h3>
<p><b>Kasa / Tapo account:</b> Tapo devices, Kasa devices on TP-Link's newer KLAP protocol, and devices on TP-Link's newest login (TPAP, such as the KP125M on firmware 1.4) log in with the email and password of your Kasa or Tapo app. The password is not stored, only the hashes the devices check. For TPAP that hash is the password's SHA-1, which TPAP devices ask for; it isn't mixed with the email like the others, so a weak password could be guessed back from it by someone who reads this FPP's settings. An account saved before TPAP support has no TPAP hash: enter the password again and save.</p>

<h3>If a device doesn't answer</h3>
<ul>
  <li><b>Another subnet or VLAN:</b> enter its range under <b>Also scan</b>, and allow the brand's ports between the networks.</li>
  <li><b>WiZ:</b> allow local control in the WiZ app.</li>
  <li><b>Govee:</b> turn on <b>LAN Control</b> for the light in the Govee app.</li>
  <li><b>Hue:</b> press the bridge's link button, then click <b>Pair</b> within 30 seconds.</li>
  <li><b>Tapo:</b> check the account under Settings and Third-Party Compatibility in the Tapo app.</li>
  <li><b>TP-Link device on TPAP:</b> some newer Kasa and Tapo firmware uses TP-Link's newest login (TPAP). The plugin logs in to these over plain HTTP with the account password, as the KP125M does; Discover shows them as TPAP. If Discover says to enter the account, save it again under Settings. Devices that only take TPAP over TLS, or only a device default or setup code (TP-Link's device certificate), can't be used yet, and Discover says so; on some of them turning on <b>Third-Party Compatibility</b> in the Kasa or Tapo app (Me &rarr; Third-Party Services) switches to a login the plugin uses. After a wrong password a TPAP device isn't tried again for 5 minutes, because each refused login counts toward the device locking the account out.</li>
  <li><b>&ldquo;Did not accept the account&rdquo;</b> on one TP-Link device while others work: that device is set up under another TP-Link account, or still has an old password. Check which account it is in, in the Kasa or Tapo app.</li>
</ul>

<p><a href="https://github.com/sevanstechnology/fpp-plugin-smarthome-tools" target="_blank">Smart Home Tools on GitHub</a> &middot; Sevans Technology</p>
</div>
