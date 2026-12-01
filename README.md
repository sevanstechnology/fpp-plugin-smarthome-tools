# Smart Home Tools for FPP

**by Sevans Technology**

Smart lights and plugs in your [FPP](https://github.com/FalconChristmas/fpp) shows and playlists, controlled over your own network with no cloud service.

It supports:

- TP-Link Kasa and Tapo
- WiZ
- WLED
- Govee
- LIFX
- Philips Hue
- Twinkly
- Shelly
- Tasmota
- Yeelight

One page finds your devices, switches them, groups them, and gives the ones in your shows channels that xLights can sequence.

![Devices tab](docs/images/devices.png)

## Install

In FPP, open **Content Setup → Plugin Manager** and add this plugin URL:

```
https://raw.githubusercontent.com/sevanstechnology/fpp-plugin-smarthome-tools/main/pluginInfo.json
```

The plugin needs FPP 10. If you have version 1 installed, updating from the Plugin Manager moves you to version 2. Your devices, Kasa/Tapo account and FPP commands carry over.

After installing, open **Input/Output Setup → Smart Home Tools**. Press **F1** on that page, or open **Help → Smart Home Tools**, for the full guide.

## Find your devices

The **Discover** tab asks every brand at once. Tick the devices you want and click **Add selected**.

![Discover tab](docs/images/discover.png)

- **Another subnet or VLAN:** broadcasts don't cross routers, and mesh Wi-Fi often drops them. Enter the devices' range under **Also scan**, for example `10.10.13.0/24` or `192.168.20.10-60`.
- **Moved devices:** each device is remembered by its MAC address. When the router gives a device a new IP, discovery shows it as **Moved**, and the plugin follows it by itself during a show.
- **Hue:** a bridge needs pairing once: press its link button, then click **Pair**.
- **WLED already in FPP:** if a WLED is already one of this FPP's channel outputs, Discover warns you. Leave it on **Home / commands** so a show doesn't drive it twice.

## Control them

Every device gets a card with:

- an on/off switch;
- brightness and colour for lights;
- presets for WLED, with the one running marked;
- an online dot.

The **…** menu on a card sets its name and group, and who controls it:

- **Shows:** the device gets channels, and sequences drive it.
- **Home Assistant / schedule / commands only:** no channels, and shows never touch it.

The menu also has **Identify**, which flashes the light or clicks the plug so you can tell which device is which.

![Device menu](docs/images/edit.png)

The **Groups** tab switches a whole group at once. **New group** makes one: name it and tick its devices. **Edit** on a group changes its devices or name. A group's name also works as the target of an FPP command.

**WLED presets by name:** a group with WLEDs has a **WLED preset** list, and the Devices tab has one next to Refresh for every WLED shown. Choosing, say, "World of Color" starts that preset on each WLED that has it, looked up by name, so the preset number can differ from one WLED to the next.

![Groups tab](docs/images/groups.png)

## Use them in shows with xLights

Each device in shows gets a fixed block of channels:

- 3 for a colour light;
- 1 for a white light or plug;
- 3 per LED for WLED and Twinkly.

A block never moves once a device has it. The **xLights** tab walks you through the setup:

1. Add an Ethernet controller at the **end** of xLights' controller list:
   - protocol DDP, with **Keep Channel Numbers** ticked;
   - the channel count the tab shows.
2. Enter the start channel xLights gives that controller.
3. Download `SmartHome.xmodel` and import it on xLights' Layout tab.

![xLights tab](docs/images/xlights.png)

FPP only reads the sequence channels that one of its outputs uses. The plugin therefore keeps an entry of its own under **Channel Outputs → Other** covering these channels. Don't delete it; the plugin puts it back. When the entry changes, the xLights tab asks you to restart FPPD.

To drive the devices live from xLights (Output to Lights, the Test tab), also turn on **Input/Output Setup → Channel Inputs**.

How devices behave in a show:

- **Plugs:** a channel at 127 or more means on.
- **Sends:** each device has its own sender that always sends the newest state, waits for the reply and retries a missed one, so a slow device never holds up the show.
- **Yeelight:** takes about one command a second, so it is marked **Slow**.
- **WLED:** frames go over DDP. When the show has been dark and still for 5 seconds, the plugin stops sending, and the WLED goes back to its own preset or effect.

## FPP commands

Use these in playlists, schedules and buttons. A target is a device name, a group, an IP or `all`; separate several with commas.

| Command | Arguments |
|---|---|
| `SmartHome Set` | on, off or toggle |
| `SmartHome Color` | red, green, blue, brightness % |
| `SmartHome White` | colour temperature (2200–6500 K), brightness % |
| `SmartHome Scene` | a built-in WiZ scene, brightness %, speed |
| `SmartHome WLED Preset` | preset name or number, brightness % (the editor lists the preset names saved on your WLEDs) |
| `SmartHome All On` / `SmartHome All Off` | none |

The older `TPLink …` and `WiZ …` commands still work, so existing playlists keep running.

## Brands

| Brand | Found by | Controlled by | Notes |
|---|---|---|---|
| TP-Link Kasa / Tapo | UDP 9999 and 20002 | Kasa protocol, KLAP, TPAP | Tapo, KLAP and TPAP devices need the Kasa/Tapo account under **Settings** |
| WiZ | UDP 38899 | UDP 38899 | allow local control in the WiZ app |
| WLED | mDNS, FPP's device list, HTTP | JSON API; DDP in shows | |
| Govee | LAN API (multicast 4001) | UDP 4003 | turn on **LAN Control** in the Govee app |
| LIFX | UDP 56700 | UDP 56700 | |
| Philips Hue | SSDP and HTTP | bridge REST API | pair once with the link button |
| Twinkly | UDP 5555 | HTTP; real-time UDP 7777 in shows | |
| Shelly (Gen1 and Gen2+) | HTTP, address by address | HTTP | |
| Tasmota | HTTP, address by address | HTTP | |
| Yeelight | SSDP 1982 | TCP 55443 | about one command a second |

The Kasa/Tapo password is never stored, only the hashes the devices check.

**TPAP.** Some newer TP-Link firmware (the KP125M on 1.4, for one) uses TP-Link's newest login, TPAP: SPAKE2+ on P-256 over plain HTTP, then AES-CCM encrypted requests. The plugin speaks it natively for devices that take the account password on HTTP (`tls 0`, `pake 2`), which covers plugs (on/off and status). Notes:
- TPAP devices ask for the password as its SHA-1, so the plugin keeps that hash too (`TapoAuthTpap`). Unlike the KLAP hashes it isn't mixed with the email, so a weak password could be guessed back from it by someone who can read this FPP's settings.
- An account saved by an older version has no TPAP hash: enter the password again under **Settings** and save. Discover says so.
- Devices that only take TPAP over TLS (`tls 1` or `2`, which needs a TP-Link client certificate), or only a device default or setup code, aren't supported yet; Discover and the log say why. **Third-Party Compatibility** in the Kasa or Tapo app may switch some of them to KLAP.
- A device in another TP-Link account than the one in Settings is left alone, and after a wrong password a TPAP device isn't tried again for 5 minutes: each refused login counts toward the device locking the account out.
- The TPAP code is ported from [kasa-rs](https://github.com/cmackenzie1/kasa-rs) (MIT) and checked against python-kasa's TPAP work.

 Devices on another subnet or VLAN need the brand's ports allowed between the networks.

## Moving from fpp-plugin-tplink or fpp-plugin-wiz

Install this plugin first, then uninstall the old one, so the same devices aren't driven twice.

- Your device lists and the Kasa/Tapo account carry over.
- So do the old FPP commands.

## Developing

- **Device code:** in `src/`. It builds without FPP and is tested against fake devices on 127.0.0.x.
- **Running the tests:** `tests/run_all.sh` runs every suite: drivers, discovery, the Tapo/KLAP client, TPAP (kasa-rs's known answers and a fake KP125M, `tests/fake_tpap.py`), WiZ, and the xLights export.
- **Requirements:** a C++17 compiler, OpenSSL and jsoncpp headers, python3 and php-cli. The official FPP Docker image (`falconchristmas/fpp`) has them all. The Tapo tests also need `pip install python-kasa`.

## License

MIT. See [LICENSE](LICENSE).
