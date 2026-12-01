#pragma once

// What every brand provides: finding devices on the network, and talking to
// one of them. Drivers live in src/drivers/.

#include "Device.h"
#include "State.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace sh {

// A device that answered discovery. A strip is one Found with its outlets.
struct Found {
    std::string brand;
    Kind kind = Kind::LightRGB;
    std::string ip;
    std::string mac;
    std::string name;
    std::string model;
    std::string protocol;    // shown to the user ("Kasa (port 9999)", "KLAP", "LAN API" ...)
    std::string note;        // why something is missing, e.g. "Name unknown: wrong account"
    std::vector<std::string> outletNames;  // non-empty for strips: one entry per outlet
    int pixelCount = 0;
    int unit = 0;            // one of several lights behind a bridge (Hue): its number; stored as the record's outlet
    bool supported = true;   // false: found, but the plugin can't drive it (reason in note)
    bool slow = false;       // device limits its command rate: not for fast sequences
    Json::Value extra;       // copied to DeviceRecord::extra when added
};

struct DiscoverContext {
    std::vector<std::string> broadcastTargets;  // 255.255.255.255 and each interface's broadcast
    std::vector<std::string> sweep;             // addresses to probe one by one
    std::chrono::milliseconds duration{3000};
    std::atomic<bool> const* cancel = nullptr;
    // Drivers report what they are doing ("Asking Kasa devices for their names").
    std::function<void(std::string const&)> progress;
    bool cancelled() const { return cancel && cancel->load(); }
};

struct Status {
    bool online = false;
    int on = -1;          // -1 unknown, 0 off, 1 on
    int level = -1;       // brightness 0-100, -1 unknown
    std::string detail;   // e.g. firmware, RSSI, error
    std::string mac;      // when the reply carried one
    int preset = -1;      // the saved preset it is showing (WLED), -1 none/unknown
};

// One device to talk to. apply() is called from that device's sender thread
// or a command thread, never both at once (the plugin holds a per-device lock).
class Endpoint {
public:
    virtual ~Endpoint() = default;
    // Puts the device in state `s`; true when it acknowledged.
    virtual bool apply(State const& s, std::atomic<bool> const& stop) = 0;
    // White at a colour temperature; the default ignores the temperature.
    virtual bool white(int kelvin, int percent);
    // Brightness only, keeping the colour where the brand allows it; the
    // default sets white at that brightness.
    virtual bool level(int percent) { return white(0, percent); }
    // A built-in scene/effect by number; false when the brand has none.
    virtual bool scene(int id, int percent, int speed) { return false; }
    // The device's own saved presets as [{id, name}]; null when it has none.
    virtual Json::Value presets() { return Json::Value(Json::nullValue); }
    // Asks the device how it is.
    virtual Status query() = 0;
    // Pixel devices take whole frames instead of states.
    virtual bool streams() const { return false; }
    virtual void frame(uint8_t const* rgb, size_t channels) {}
};

class Driver {
public:
    virtual ~Driver() = default;
    virtual std::string brand() const = 0;      // "tplink"
    virtual std::string label() const = 0;      // "TP-Link Kasa / Tapo"
    virtual std::vector<Found> discover(DiscoverContext const& ctx) = 0;
    virtual std::unique_ptr<Endpoint> open(DeviceRecord const& d) = 0;
};

}  // namespace sh
