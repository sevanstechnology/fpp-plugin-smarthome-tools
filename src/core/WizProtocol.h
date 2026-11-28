#pragma once

// The WiZ local protocol: JSON over UDP port 38899, one datagram each way.
// Bulbs and plugs answer every request with {"method":..., "result":{...}}
// or {"method":..., "error":{"code":..., "message":...}}. Nothing here
// depends on FPP or the network.

#include <cstdint>
#include <string>

namespace wiz {

constexpr uint16_t kPort = 38899;

// What kind of device a module name (getSystemConfig's "moduleName", such as
// "ESP01_SHRGB1C_31" or "ESP10_SOCKET_06") describes, as pywizlight reads it.
enum class DeviceClass {
    RGB,        // colour bulbs and strips: RGB plus tunable white
    TunableWhite,
    DimmableWhite,
    Socket,     // smart plugs
    Fan,        // fan with a dimmable light
    Unknown,
};

DeviceClass classify(std::string const& moduleName);
char const* className(DeviceClass c);

// A desired output state, small enough to pass between threads in one 32-bit
// atomic: kind in the top byte, then three value bytes.
struct State {
    enum class Kind : uint8_t {
        Off = 0,
        RGB = 1,    // a, b, c = red, green, blue (0-255)
        White = 2,  // a = brightness (0-255); the colour temperature is the device's setting
        On = 3,     // plug or light switched on without changing its colour
    };
    Kind kind = Kind::Off;
    uint8_t a = 0, b = 0, c = 0;

    static State off() { return State{}; }
    static State on() { State s; s.kind = Kind::On; return s; }
    static State rgb(uint8_t r, uint8_t g, uint8_t b);   // black is Off
    static State white(uint8_t level);                   // 0 is Off

    uint32_t pack() const {
        return (uint32_t(kind) << 24) | (uint32_t(a) << 16) | (uint32_t(b) << 8) | uint32_t(c);
    }
    static State unpack(uint32_t w) {
        State s;
        s.kind = Kind((w >> 24) & 0xFF);
        s.a = (w >> 16) & 0xFF;
        s.b = (w >> 8) & 0xFF;
        s.c = w & 0xFF;
        return s;
    }
    bool operator==(State const& o) const { return pack() == o.pack(); }
    bool operator!=(State const& o) const { return pack() != o.pack(); }
};

// A 0-255 level as WiZ "dimming" (10-100; WiZ bulbs refuse lower values).
int dimmingFor(uint8_t level);

// The setPilot request for a state. `kelvin` (2200-6500, 0 = leave it) is
// used by White states on bulbs that can change temperature.
std::string pilotFor(State const& s, int kelvin = 0);

// Hand-built requests for commands.
std::string setPilotRGB(uint8_t r, uint8_t g, uint8_t b, int dimming);
std::string setPilotWhite(int kelvin, int dimming);
std::string setPilotScene(int sceneId, int dimming, int speed);
std::string setPilotState(bool on);
std::string getSystemConfig();
std::string getPilot();
// What WiZ's app broadcasts to find devices; they answer with their MAC.
std::string registration();

// WiZ's built-in scenes by id, as the app numbers them ("Ocean" = 1 ...).
// Returns 0 for a name it doesn't know; ids "1".."35" are accepted too.
int sceneId(std::string const& nameOrId);
// The scene names, in id order, for FPP's command editor.
char const* const* sceneNames(size_t& count);

// What a reply said. Parsing is just enough for WiZ's flat replies.
struct Reply {
    bool parsed = false;
    std::string method;
    bool success = false;    // result.success, or a result object with no "success" field
    bool hasError = false;
    int errorCode = 0;
    std::string errorMessage;
    std::string mac;         // result.mac, as the device sent it
    std::string moduleName;  // result.moduleName (getSystemConfig)
    std::string fwVersion;
    long homeId = 0;
    long roomId = 0;
    int hasState = -1;       // result.state from getPilot: -1 unknown, 0 off, 1 on
};
Reply parseReply(std::string const& json);

// "a8bb5006033d" / "A8:BB:50:06:03:3D" -> "A8BB5006033D"; "" if not 12 hex digits.
std::string normalizeMac(std::string const& mac);
// "A8BB5006033D" -> "A8:BB:50:06:03:3D".
std::string formatMac(std::string const& mac);

}  // namespace wiz
