# fpp-plugin-smarthome-tools

Smart home devices for FPP: one plugin for **TP-Link Kasa and Tapo** plugs, power strips and bulbs, **WiZ** bulbs, strips and plugs, **Govee** lights and **Tasmota** devices, and in version 2 also LIFX, Twinkly, Shelly, Yeelight, Philips Hue and **WLED**. It drives them from sequences and from FPP commands, directly over the local network. It doesn't use any cloud service or Python.

Add this Plugin URL to FPP (Content Setup → Plugin Manager):

```
https://raw.githubusercontent.com/sevanstechnology/fpp-plugin-smarthome-tools/main/pluginInfo.json
```

Built for FPP 10. The TP-Link, Kasa, Tapo, Govee and Tasmota support comes from [fpp-plugin-tplink](https://github.com/computergeek1507/fpp-plugin-tplink) by Scott Hanson (computergeek1507), including its improved discovery. The WiZ support follows the same design.

## Version 2 (branch `v2`)

Version 2 has one page, **Input/Output Setup → Smart Home Tools**, with **Devices**, **Discover**, **Groups**, **xLights** and **Settings** tabs, and one device list (`plugin.smarthome.json`) for every brand:

| Brand | Found by | Controlled by |
|---|---|---|
| TP-Link Kasa / Tapo | UDP 9999 and 20002 (TDP) | Kasa legacy, KLAP |
| WiZ | UDP 38899 | UDP 38899 |
| Govee | LAN API scan (multicast 4001) | UDP 4003 (turn on "LAN Control" in the Govee app) |
| LIFX | UDP 56700 | UDP 56700 |
| Twinkly | UDP 5555 | HTTP, real-time frames on UDP 7777 |
| Shelly (Gen1, Gen2+) | HTTP, address by address | HTTP |
| Tasmota | HTTP, address by address | HTTP |
| Yeelight | SSDP 1982 | TCP 55443 (about one command a second) |
| Philips Hue | SSDP / HTTP; pair once with the bridge's link button | bridge REST API |
| **WLED** | mDNS `_wled._tcp`, FPP's avahi cache, HTTP `/json/info` address by address | JSON API; shows over DDP (UDP 4048) |

Devices on another subnet or VLAN than the FPP need their range under **Also scan** (for example `10.10.13.0/24`).

### WLED

- Each WLED is added as **pixels**: every LED gets 3 channels, and the xLights export has a model with that many nodes. In its menu you can instead drive it as **one colour light** (3 channels for the whole strip).
- In shows, frames go out over DDP. WLED treats DDP as a live feed, so when the show goes dark and still for 5 s the plugin stops sending, and the WLED goes back to its own preset or effect.
- From the Devices tab or commands it uses WLED's JSON API: on/off, brightness, colour, white, and its saved **presets** (the card lists them; the FPP command is `SmartHome WLED Preset`).
- If a WLED is already one of this FPP's channel outputs (Input/Output Setup → Channel Outputs), Discover says so. Leave such a WLED on **Home / commands**, or remove the FPP output, so a show doesn't drive it twice.
- FPP itself answers WLED's `/json/info`; discovery leaves it out.

### How FPP reads the devices' channels

FPP only reads, from a sequence, the channels its outputs ask for. So the plugin keeps one entry of type `fpp-plugin-smarthome-tools` in **Channel Outputs → Other** (`co-other.json`) covering the channels of the devices in shows. When that block changes, FPP asks for a restart; the xLights tab says whether FPP reads the block yet. Don't delete that entry; the plugin puts it back.

## Menus (version 1)

| Menu | Page |
|---|---|
| Input/Output Setup → **Smart Home - TP-Link/Kasa/Tapo** | TP-Link, Kasa, Tapo, Govee and Tasmota devices, and the Kasa/Tapo account |
| Input/Output Setup → **Smart Home - WiZ** | WiZ devices |
| Help → **Smart Home - TP-Link Discovery** | Find Kasa and Tapo devices and add them |
| Help → **Smart Home - WiZ Discovery** | Find WiZ devices, identify them, and add them |

Each half keeps its own device list, in the same files the separate plugins used: `plugin.tplink.json` and `plugin.wiz.json`. The FPP commands keep their names (`TPLink …` and `WiZ …`), so existing playlists keep working.

## Moving from fpp-plugin-tplink or fpp-plugin-wiz

Install this plugin, then uninstall the old one, so the same devices aren't driven twice.

- Your device lists carry over as they are.
- The Kasa/Tapo account carries over too. It is read from the old plugin's settings until you open the TP-Link page here, which then saves a copy under this plugin.

## Using it with xLights

Each device gets a model in xLights at a fixed channel. Its **Start Chan** in the plugin is that model's absolute start channel. The WiZ section below has the step-by-step, and the same steps apply to Kasa and Tapo plugs and bulbs.

To test live from xLights, turn on **Input/Output Setup → Channel Inputs** in FPP, and tick **Keep Channel Numbers** on the xLights DDP controller.

## TP-Link: Kasa, Tapo, Govee, Tasmota

### Switching plugs from a sequence

A start channel means the sequence owns the plug. When a playlist starts, the plug is sent the channel's state on the very first frame (so a channel at 0 turns it off right away, not 30 seconds in). After that the plugin sends a command only when the on/off state changes.

In more detail, for TPLink Switch/Plug, Tasmota Switch and KasaKLAP Switch entries:

- A channel value of 127 or more means on. Below 127 means off.
- The plugin sends a command only when the on/off state changes. Holding the channel steady sends nothing more.
- When a playlist starts, the first frame always sends, so a channel at 0 turns the plug off immediately. After that first send, only changes are acted on.
- Each plug has one sender, so the sequence's commands to a plug never overlap and always arrive in order. If a plug does not answer, the plugin retries the latest state for up to 2 minutes, waiting longer each time (up to 8 seconds between tries), then gives up and says so in the log. A newer state from the sequence replaces the one being retried, is sent straight away, and gets 2 minutes of its own.
- Leave the start channel at 0 for plugs you control with commands (playlist lead-ins, Home Assistant).

The commands (TPLink Set Switch, TPLink Toggle Switch, TPLink All Switches On, Off and Toggle) work as before.

### Tapo devices

Tapo plugs, power strips and bulbs, and newer Kasa models that use TP-Link's SMART commands, are added as **KasaKLAP Switch** or **KasaKLAP Light** (called Tapo Switch/Tapo Light in earlier versions; existing entries keep working). They are controlled directly over the local network (TP-Link's KLAP protocol on port 80), with no cloud and no Python. Commands take a few tens of milliseconds once a session is open; the session is kept and reused for hours.

- Enter your TP-Link ID (the email and password you use in the Kasa or Tapo app) once, under **Kasa/Tapo Account** on the **Smart Home - TP-Link/Kasa/Tapo** page. Every Tapo device, and every Kasa device on KLAP, uses it.
- The password itself is not stored. The plugin keeps only the hash of the email and password that the devices check during login (`TapoAuthV1`/`TapoAuthV2`), so the Tapo account password never sits on the FPP box or in its backups. The hash still lets FPP control your devices on the local network, so treat backups as you would any device credential.
- Newer Tapo firmware only allows local control after you turn on **Third-Party Compatibility** in the Tapo app (Me → Third-Party Services).
- For a power strip, set the Plug ID to the outlet number (1, 2, 3...). Plug ID 0 switches the whole strip.
- Devices on old firmware that predates KLAP are not supported; update their firmware in the Tapo app.

#### Kasa devices on KLAP

Some Kasa plugs and bulbs (for example HS100 hardware 4.1 or KP125M) closed the old TCP 9999 port in a firmware update and now take their usual commands over KLAP. Add them as **TPLink Switch/Plug** or **TPLink Light** as usual: when port 9999 refuses the connection, the plugin switches that device to KLAP by itself and logs it. These devices log in with the account entered under **Kasa/Tapo Account**, or with the Kasa factory default if they still accept it.

### Discovery

**Smart Home - TP-Link Discovery → Run Discovery** finds Kasa and Tapo devices and adds them to the config with one click.

- It broadcasts both of TP-Link's discovery probes: the old Kasa one (UDP 9999) and the TDP one Tapo and newer Kasa devices answer (UDP 20002/20004).
- **Scan addresses one by one** also sends those probes to every address on this FPP's own networks, plus any range you type (`192.168.20.0/24`, `10.0.0.20-80`, single addresses). Use it when devices are missing. Mesh Wi-Fi and some access points drop broadcasts, and a router never passes a broadcast to another subnet or VLAN, but a probe sent to one address still gets through. A scan covers at most 4096 addresses.
- Tapo devices, and Kasa devices on KLAP, don't give their name in the discovery reply. Discovery logs in to each one with the **Kasa/Tapo Account** (or the factory default account) and reads its name, and for a power strip its outlets and their names. A strip gets an **Add N outlets** button, one entry per outlet. If the login fails, the Name column says why: wrong account, or a device still on the factory account.
- Added entries keep the device's **MAC address** and name. When the router later gives a device a new IP, discovery matches it by MAC, shows **Moved from …**, and **Update IP** fixes every entry for it. Entries added before this version can pick up their MAC with **Remember MAC addresses**.
- Configured devices that didn't answer are listed under **Not found**.

The TP-Link page has a Name column for labelling entries. The MAC is kept on the entry but not shown.

## WiZ

### Finding devices

**Smart Home - WiZ Discovery → Run Discovery** finds WiZ devices and adds them with one click.

- It broadcasts the WiZ app's own discovery message and `getSystemConfig` on UDP 38899 on every network interface. Each device answers with its MAC address and module name, which tells a colour bulb from a white-only bulb or a plug.
- **Scan addresses one by one** also sends those messages to every address on this FPP's own networks, plus any range you type (`192.168.20.0/24`, `10.0.0.20-80`, single addresses). Use it when devices are missing. Mesh Wi-Fi and some access points drop broadcasts, and a router never passes a broadcast to another subnet or VLAN, but a message sent to one address still gets through. A scan covers at most 4096 addresses.
- WiZ devices don't keep their app names on the device; those names live in the WiZ cloud. Name devices as you add them. **Identify** flashes a bulb red three times, or clicks a plug off and on, and then puts it back as it was, so you can tell which device is which.
- Each device's **MAC address** is saved with it. If the router gives a device a new IP, discovery shows **Moved from …**, and **Update IP** fixes it. Entries added by hand can pick up their MAC with **Remember MAC addresses**.
- Configured devices that didn't answer are listed under **Not found**.

### Following a device to a new IP

When FPP starts, and whenever a device stops answering, the plugin looks for each device's saved MAC on the network. If it finds the MAC at a new address, it switches to that address, logs the move, and saves the new IP to the config. It looks at most once every 30 seconds. A DHCP lease change therefore doesn't break a show, and no DHCP reservation is needed (though one is still a good idea).

### Device types and channels

| Type | Channels | What it does |
|---|---|---|
| WiZ RGB Light | 3 (R, G, B) | Colour. Black is off. The colour is sent at full saturation, and the brightest channel sets WiZ's brightness (`dimming`, 10–100%). For example, (64, 0, 0) becomes red at 32%. |
| WiZ White Light | 1 | Brightness at the entry's Kelvin (2200–6500; 0 leaves the bulb's temperature alone). 0 is off. For tunable and dimmable white bulbs. |
| WiZ Plug | 1 | 127 or more is on, below 127 is off. |

The start channel is where those channels begin. Leave it at 0 for devices you only control with commands.

How the plugin sends to devices:

- Each device has one sender thread. FPP's frame thread only hands it the newest state, which never blocks the show.
- A change is sent once. The plugin waits for the device's reply and retries if none comes: for up to 5 seconds for lights, and up to 2 minutes for plugs. A newer state replaces one being retried.
- States that change faster than the device can take are skipped, so the device always gets the latest one. Sends to one light are at least 50 ms apart.
- Lights get their current state again every 30 seconds while nothing changes, so a bulb that lost power comes back showing the sequence.
- When a playlist starts, its first frame is always sent. Before any playlist has run, FPP's idle frames are not sent, so starting FPP doesn't switch your lights off.

### Setting up in xLights

FPP plays the channels from the sequence, so each device needs a model in xLights at a fixed channel. Then the plugin's **Start Chan** must match that model's absolute start channel.

1. **Controllers tab:** add an Ethernet controller at the **end** of the list. Adding it in the middle shifts the channel numbers of every controller after it.
   - IP: the FPP that plays your show
   - Protocol: **DDP**, with **Keep Channel Numbers** ticked
   - Channels: 3 for each RGB light, 1 for each white light or plug
   - Leave it active

   Note the start channel xLights gives it.
2. **Layout tab:** add one model per device on that controller.
   - RGB light: a *Single Line* with 1 node, string type *RGB Nodes*.
   - White light or plug: a *Single Line* with 1 node, string type *Single Color White*.
   - Start each model at `>ControllerName:1`, `>ControllerName:4`, and so on.
3. **FPP, WiZ - Configuration:** set each device's **Start Chan** to its model's absolute start channel. That's the number xLights shows in the model's properties, for example `10661`.
4. Render, then upload the .fseq to FPP as usual.

**Testing live from xLights:** in FPP, turn on **Input/Output Setup → Channel Inputs**. FPP ignores incoming DDP until that is on. Then xLights' output (Output to Lights, Test tab, or playing a sequence) drives the devices through FPP. Because **Keep Channel Numbers** is ticked, the channels arrive at the same numbers the .fseq uses. When xLights stops sending, FPP's input times out and the devices go off.

### Commands

Targets are IPs or configured names (names are case-insensitive), comma separated. For example, `Porch, Tree, 192.168.1.40`. Using names keeps playlists working if an IP changes.

- **WiZ Set Light RGB**: target, r, g, b, dimming
- **WiZ Set Light White**: target, kelvin, dimming
- **WiZ Set Light Scene**: target, scene (Ocean … Christmas, Halloween …), dimming, speed
- **WiZ Set Light Off**: target
- **WiZ Set Switch**: target, on/off
- **WiZ Toggle Switch**: target, delay
- **WiZ All Lights RGB**, **WiZ All Lights White**, **WiZ All Lights Off**, **WiZ All Switches On**, **WiZ All Switches Off**

A command sends to all of its targets at once, so ten bulbs take about as long as one.

`GET /api/plugin-apis/WiZ` lists the configured devices, with their current IP and send counts.

### If devices don't answer

- Local control must be allowed in the WiZ app's settings.
- FPP and the devices must be able to reach each other on UDP 38899. If they are on different VLANs, allow that port, and use the address scan to find them.

## Tests

The device code in `src/core` (TP-Link) and `src/wiz` (WiZ) builds without FPP and is tested against fake devices on 127.0.0.x.

- `tests/run_tapo_tests.sh` tests the Tapo/KLAP client against `tests/fake_tapo.py`, whose KLAP side is python-kasa's own code (`pip install python-kasa` first). It also runs the PHP account and discovery tests.
- `tests/wiz/run_tests.sh` tests the WiZ protocol, senders and discovery against `tests/wiz/fake_wiz.py`, which plays a bulb on 127.0.0.1 and a plug on 127.0.0.2.
- `tests/run_all.sh` runs both.

You need a C++17 compiler, OpenSSL and jsoncpp headers, python3 and php-cli. The official FPP Docker image (`falconchristmas/fpp`) has all of them apart from python-kasa.
