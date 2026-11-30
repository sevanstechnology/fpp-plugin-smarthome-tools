#include "Device.h"
#include "Driver.h"

#include <cctype>

namespace sh {

char const* kindName(Kind k) {
    switch (k) {
    case Kind::LightRGB: return "light-rgb";
    case Kind::LightWhite: return "light-white";
    case Kind::Plug: return "plug";
    case Kind::Outlet: return "outlet";
    case Kind::Pixels: return "pixels";
    }
    return "light-rgb";
}

Kind kindFromName(std::string const& s) {
    if (s == "light-white") return Kind::LightWhite;
    if (s == "plug") return Kind::Plug;
    if (s == "outlet") return Kind::Outlet;
    if (s == "pixels") return Kind::Pixels;
    return Kind::LightRGB;
}

bool isLight(Kind k) { return k == Kind::LightRGB || k == Kind::LightWhite || k == Kind::Pixels; }

std::string formatMac(std::string const& mac) {
    std::string hex;
    for (char c : mac) {
        if (std::isxdigit(static_cast<unsigned char>(c))) {
            hex += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
    }
    if (hex.size() != 12) {
        return "";
    }
    std::string out;
    for (size_t i = 0; i < 12; i += 2) {
        if (!out.empty()) {
            out += ':';
        }
        out += hex.substr(i, 2);
    }
    return out;
}

unsigned DeviceRecord::channelCount() const {
    switch (kind) {
    case Kind::LightRGB: return 3;
    case Kind::Pixels: return static_cast<unsigned>(pixelCount > 0 ? pixelCount : 0) * 3;
    default: return 1;
    }
}

std::string DeviceRecord::makeId() const {
    std::string key = formatMac(mac);
    std::string out = brand + ":";
    if (key.empty()) {
        out += ip;
    } else {
        for (char c : key) {
            if (c != ':') {
                out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
        }
    }
    if (outlet > 0) {
        out += ":" + std::to_string(outlet);
    }
    return out;
}

Json::Value DeviceRecord::toJson() const {
    Json::Value v;
    v["id"] = id;
    v["brand"] = brand;
    v["kind"] = kindName(kind);
    v["ip"] = ip;
    v["mac"] = mac;
    v["name"] = name;
    v["model"] = model;
    v["outlet"] = outlet;
    v["group"] = group;
    v["owner"] = owner == Owner::Sequence ? "sequence" : "external";
    v["channelStart"] = channelStart;
    v["channelCount"] = channelCount();
    v["kelvin"] = kelvin;
    v["pixelCount"] = pixelCount;
    v["extra"] = extra.isObject() ? extra : Json::Value(Json::objectValue);
    return v;
}

DeviceRecord DeviceRecord::fromJson(Json::Value const& v) {
    DeviceRecord d;
    d.brand = v.get("brand", "").asString();
    d.kind = kindFromName(v.get("kind", "").asString());
    d.ip = v.get("ip", "").asString();
    d.mac = formatMac(v.get("mac", "").asString());
    d.name = v.get("name", "").asString();
    d.model = v.get("model", "").asString();
    d.outlet = v.get("outlet", 0).asInt();
    d.group = v.get("group", "").asString();
    d.owner = v.get("owner", "external").asString() == "sequence" ? Owner::Sequence : Owner::External;
    d.channelStart = v.get("channelStart", 0).asUInt();
    d.kelvin = v.get("kelvin", 0).asInt();
    d.pixelCount = v.get("pixelCount", 0).asInt();
    d.extra = v.isMember("extra") && v["extra"].isObject() ? v["extra"] : Json::Value(Json::objectValue);
    d.id = v.get("id", "").asString();
    if (d.id.empty()) {
        d.id = d.makeId();
    }
    return d;
}

bool Endpoint::white(int kelvin, int percent) {
    std::atomic<bool> stop{false};
    int const level = percent <= 0 ? 0 : (percent >= 100 ? 255 : percent * 255 / 100);
    return apply(State::white(static_cast<uint8_t>(level)), stop);
}

}  // namespace sh
