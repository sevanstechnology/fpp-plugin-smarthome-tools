#pragma once

// The two halves of fpp-plugin-smarthome-tools. Each is a whole FPP plugin
// object of its own (commands, sequence hooks, HTTP API); smarthomePlugin.cpp
// creates both and passes FPP's calls on to each.

class FPPPlugin;

// TP-Link Kasa and Tapo/KLAP, Govee and Tasmota (src/tplinkPlugin.cpp).
FPPPlugin* createTPLinkPart();
// WiZ (src/wiz/wizPlugin.cpp).
FPPPlugin* createWizPart();
