# fpp-plugin-wiz

An FPP plugin for WiZ bulbs, light strips and smart plugs. It drives them from sequences and from FPP commands, directly over the local network. It doesn't use the WiZ cloud or Python.

Add this Plugin URL to FPP (Content Setup → Plugin Manager):

```
https://raw.githubusercontent.com/sevanstechnology/fpp-plugin-wiz/main/pluginInfo.json
```

Built for FPP 10. The design follows [fpp-plugin-tplink](https://github.com/computergeek1507/fpp-plugin-tplink) by Scott Hanson (computergeek1507).

## Finding devices

**WiZ - About → Run Discovery** finds WiZ devices and adds them with one click.

- It broadcasts the WiZ app's own discovery message and `getSystemConfig` on UDP 38899 on every network interface. Each device answers with its MAC address and module name, which tells a colour bulb from a white-only bulb or a plug.
- **Scan addresses one by one** also sends those messages to every address on this FPP's own networks, plus any range you type (`192.168.20.0/24`, `10.0.0.20-80`, single addresses). Use it when devices are missing. Mesh Wi-Fi and some access points drop broadcasts, and a router never passes a broadcast to another subnet or VLAN, but a message sent to one address still gets through. A scan covers at most 4096 addresses.
- WiZ devices don't keep their app names on the device; those names live in the WiZ cloud. Name devices as you add them. **Identify** flashes a bulb red three times, or clicks a plug off and on, and then puts it back as it was, so you can tell which device is which.
- Each device's **MAC address** is saved with it. If the router gives a device a new IP, discovery shows **Moved from …**, and **Update IP** fixes it. Entries added by hand can pick up their MAC with **Remember MAC addresses**.
- Configured devices that didn't answer are listed under **Not found**.

## Following a device to a new IP

When FPP starts, and whenever a device stops answering, the plugin looks for each device's saved MAC on the network. If it finds the MAC at a new address, it switches to that address, logs the move, and saves the new IP to the config. It looks at most once every 30 seconds. A DHCP lease change therefore doesn't break a show, and no DHCP reservation is needed (though one is still a good idea).

## Device types and channels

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

## Setting up in xLights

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

## Commands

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

## If devices don't answer

- Local control must be allowed in the WiZ app's settings.
- FPP and the devices must be able to reach each other on UDP 38899. If they are on different VLANs, allow that port, and use the address scan to find them.

## Tests

`tests/run_tests.sh` builds the core (`src/core`, which doesn't depend on FPP) and runs its tests. It then runs the PHP discovery tests against `tests/fake_wiz.py`, which plays a WiZ bulb on 127.0.0.1 and a plug on 127.0.0.2. You need a C++17 compiler, jsoncpp, python3 and php-cli. The official FPP Docker image (`falconchristmas/fpp`) has all of them.
