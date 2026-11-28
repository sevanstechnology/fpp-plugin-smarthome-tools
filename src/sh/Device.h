#pragma once

// One device in Smart Home Tools' registry (plugin.smarthome.json): a light,
// a plug, one outlet of a strip, or a pixel string. Brand-neutral; what a
// brand needs beyond this lives in `extra`.

#include <json/json.h>

#include <string>

namespace sh {

enum class Kind {
    LightRGB,    // 3 channels: red, green, blue
    LightWhite,  // 1 channel: brightness at the device's Kelvin
    Plug,        // 1 channel: 127 or more is on
    Outlet,      // like Plug, one outlet of a strip
    Pixels,      // pixelCount x 3 channels, sent per pixel (Twinkly)
};

char const* kindName(Kind k);              // "light-rgb", "light-white", "plug", "outlet", "pixels"
Kind kindFromName(std::string const& s);   // unknown -> LightRGB
bool isLight(Kind k);

// Who decides what the device shows.
enum class Owner {
    Sequence,  // gets channels; sequences and xLights drive it
    External,  // Home Assistant, a schedule or commands only; never driven by channels
};

struct DeviceRecord {
    std::string id;       // stable: brand + MAC (+ outlet), or brand + IP when the MAC is unknown
    std::string brand;    // "tplink", "wiz", "govee", "lifx", "twinkly", "shelly", "tasmota", "yeelight"
    Kind kind = Kind::LightRGB;
    std::string ip;
    std::string mac;      // "AA:BB:CC:DD:EE:FF" or ""
    std::string name;
    std::string model;
    int outlet = 0;       // strip outlet, counting from 1; 0 = whole device
    std::string group;    // "" = no group
    Owner owner = Owner::External;
    unsigned channelStart = 0;  // absolute FPP channel, 1-based; 0 = none
    int kelvin = 0;             // White lights: colour temperature to use (0 = leave it)
    int pixelCount = 0;         // Pixels: LEDs
    Json::Value extra;          // brand details (protocol, port, tokens are never stored)

    unsigned channelCount() const;
    Json::Value toJson() const;
    static DeviceRecord fromJson(Json::Value const& v);
    // The id this record should have, from its brand, MAC/IP and outlet.
    std::string makeId() const;
};

// "aa-bb-cc-dd-ee-ff", "AABBCCDDEEFF" ... -> "AA:BB:CC:DD:EE:FF"; "" if not a MAC.
std::string formatMac(std::string const& mac);

}  // namespace sh
