#include "WizProtocol.h"

#include <json/json.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <memory>
#include <sstream>

namespace wiz {

namespace {

std::string upper(std::string s) {
    for (auto& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string write(Json::Value const& v) {
    Json::StreamWriterBuilder b;
    b["indentation"] = "";
    return Json::writeString(b, v);
}

Json::Value pilot() {
    Json::Value v;
    v["method"] = "setPilot";
    v["params"] = Json::Value(Json::objectValue);
    return v;
}

int clampInt(int v, int lo, int hi) { return std::max(lo, std::min(hi, v)); }

// pywizlight's scene table; index + 1 is the id.
char const* const kScenes[] = {
    "Ocean", "Romance", "Sunset", "Party", "Fireplace", "Cozy", "Forest", "Pastel Colors", "Wake up",
    "Bedtime", "Warm White", "Daylight", "Cool white", "Night light", "Focus", "Relax", "True colors",
    "TV time", "Plantgrowth", "Spring", "Summer", "Fall", "Deepdive", "Jungle", "Mojito", "Club",
    "Christmas", "Halloween", "Candlelight", "Golden white", "Pulse", "Steampunk", "Diwali", "White",
    "Alarm",
};
constexpr size_t kSceneCount = sizeof(kScenes) / sizeof(kScenes[0]);

}  // namespace

DeviceClass classify(std::string const& moduleName) {
    // "ESP01_SHRGB1C_31": the middle part says what the module drives.
    std::string const m = upper(moduleName);
    if (m.find("SOCKET") != std::string::npos) {
        return DeviceClass::Socket;
    }
    if (m.find("FANDIM") != std::string::npos) {
        return DeviceClass::Fan;
    }
    if (m.find("RGB") != std::string::npos) {
        return DeviceClass::RGB;
    }
    if (m.find("TW") != std::string::npos) {
        return DeviceClass::TunableWhite;
    }
    if (m.find("DW") != std::string::npos) {
        return DeviceClass::DimmableWhite;
    }
    return DeviceClass::Unknown;
}

char const* className(DeviceClass c) {
    switch (c) {
    case DeviceClass::RGB: return "RGB";
    case DeviceClass::TunableWhite: return "Tunable White";
    case DeviceClass::DimmableWhite: return "Dimmable White";
    case DeviceClass::Socket: return "Plug";
    case DeviceClass::Fan: return "Fan";
    case DeviceClass::Unknown: break;
    }
    return "Unknown";
}

State State::rgb(uint8_t r, uint8_t g, uint8_t b) {
    if (r == 0 && g == 0 && b == 0) {
        return off();
    }
    State s;
    s.kind = Kind::RGB;
    s.a = r;
    s.b = g;
    s.c = b;
    return s;
}

State State::white(uint8_t level) {
    if (level == 0) {
        return off();
    }
    State s;
    s.kind = Kind::White;
    s.a = level;
    return s;
}

int dimmingFor(uint8_t level) {
    if (level == 0) {
        return 0;
    }
    // 1..255 onto 10..100, rounded.
    return 10 + (int(level - 1) * 90 + 127) / 254;
}

std::string pilotFor(State const& s, int kelvin) {
    Json::Value v = pilot();
    Json::Value& p = v["params"];
    switch (s.kind) {
    case State::Kind::Off:
        p["state"] = false;
        break;
    case State::Kind::On:
        p["state"] = true;
        break;
    case State::Kind::White:
        p["state"] = true;
        p["dimming"] = dimmingFor(s.a);
        if (kelvin > 0) {
            p["temp"] = clampInt(kelvin, 2200, 6500);
        }
        break;
    case State::Kind::RGB: {
        // WiZ takes the colour and the brightness apart: scale the colour up
        // so its brightest channel is 255, and send that channel's level as
        // the dimming. (255,0,0) and (64,0,0) are the same red, at 100% and 25%.
        uint8_t const top = std::max(s.a, std::max(s.b, s.c));
        auto scale = [top](uint8_t v) { return (int(v) * 255 + top / 2) / top; };
        p["state"] = true;
        p["r"] = scale(s.a);
        p["g"] = scale(s.b);
        p["b"] = scale(s.c);
        p["dimming"] = dimmingFor(top);
        break;
    }
    }
    return write(v);
}

std::string setPilotRGB(uint8_t r, uint8_t g, uint8_t b, int dimming) {
    if (r == 0 && g == 0 && b == 0) {
        return setPilotState(false);
    }
    Json::Value v = pilot();
    v["params"]["state"] = true;
    v["params"]["r"] = r;
    v["params"]["g"] = g;
    v["params"]["b"] = b;
    v["params"]["dimming"] = clampInt(dimming, 10, 100);
    return write(v);
}

std::string setPilotWhite(int kelvin, int dimming) {
    Json::Value v = pilot();
    v["params"]["state"] = true;
    if (kelvin > 0) {
        v["params"]["temp"] = clampInt(kelvin, 2200, 6500);
    }
    v["params"]["dimming"] = clampInt(dimming, 10, 100);
    return write(v);
}

std::string setPilotScene(int id, int dimming, int speed) {
    Json::Value v = pilot();
    v["params"]["state"] = true;
    v["params"]["sceneId"] = id;
    v["params"]["dimming"] = clampInt(dimming, 10, 100);
    if (speed > 0) {
        v["params"]["speed"] = clampInt(speed, 10, 200);
    }
    return write(v);
}

std::string setPilotState(bool on) {
    Json::Value v = pilot();
    v["params"]["state"] = on;
    return write(v);
}

std::string getSystemConfig() { return "{\"method\":\"getSystemConfig\",\"params\":{}}"; }
std::string getPilot() { return "{\"method\":\"getPilot\",\"params\":{}}"; }

std::string registration() {
    // The WiZ app's own discovery broadcast. register:false asks the device to
    // answer without starting to push its state to us.
    return "{\"method\":\"registration\",\"params\":{\"phoneMac\":\"AAAAAAAAAAAA\",\"register\":false,"
           "\"phoneIp\":\"1.2.3.4\",\"id\":\"1\"}}";
}

int sceneId(std::string const& nameOrId) {
    if (nameOrId.empty()) {
        return 0;
    }
    if (std::all_of(nameOrId.begin(), nameOrId.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); })) {
        int const id = std::atoi(nameOrId.c_str());
        return (id >= 1 && id <= int(kSceneCount)) || id == 1000 ? id : 0;
    }
    std::string const want = upper(nameOrId);
    for (size_t i = 0; i < kSceneCount; ++i) {
        if (upper(kScenes[i]) == want) {
            return int(i + 1);
        }
    }
    if (want == "RHYTHM") {
        return 1000;
    }
    return 0;
}

char const* const* sceneNames(size_t& count) {
    count = kSceneCount;
    return kScenes;
}

Reply parseReply(std::string const& json) {
    Reply r;
    Json::CharReaderBuilder b;
    std::unique_ptr<Json::CharReader> reader(b.newCharReader());
    Json::Value v;
    std::string errs;
    if (!reader->parse(json.data(), json.data() + json.size(), &v, &errs) || !v.isObject()) {
        return r;
    }
    r.parsed = true;
    if (v["method"].isString()) {
        r.method = v["method"].asString();
    }
    Json::Value const& err = v["error"];
    if (err.isObject()) {
        r.hasError = true;
        r.errorCode = err["code"].isInt() ? err["code"].asInt() : 0;
        r.errorMessage = err["message"].isString() ? err["message"].asString() : "";
    }
    Json::Value const& res = v["result"];
    if (res.isObject()) {
        r.success = res.isMember("success") ? res["success"].asBool() : true;
        if (res["mac"].isString()) {
            r.mac = res["mac"].asString();
        }
        if (res["moduleName"].isString()) {
            r.moduleName = res["moduleName"].asString();
        }
        if (res["fwVersion"].isString()) {
            r.fwVersion = res["fwVersion"].asString();
        }
        if (res["homeId"].isIntegral()) {
            r.homeId = static_cast<long>(res["homeId"].asLargestInt());
        }
        if (res["roomId"].isIntegral()) {
            r.roomId = static_cast<long>(res["roomId"].asLargestInt());
        }
        if (res["state"].isBool()) {
            r.hasState = res["state"].asBool() ? 1 : 0;
        }
    }
    return r;
}

std::string normalizeMac(std::string const& mac) {
    std::string hex;
    for (char c : mac) {
        if (std::isxdigit(static_cast<unsigned char>(c))) {
            hex += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
    }
    return hex.size() == 12 ? hex : std::string();
}

std::string formatMac(std::string const& mac) {
    std::string const n = normalizeMac(mac);
    if (n.empty()) {
        return n;
    }
    std::string out;
    for (size_t i = 0; i < 12; i += 2) {
        if (!out.empty()) {
            out += ':';
        }
        out += n.substr(i, 2);
    }
    return out;
}

}  // namespace wiz
