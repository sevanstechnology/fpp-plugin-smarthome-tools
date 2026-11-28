#include "Registry.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>

namespace sh {

namespace {

bool readJson(std::string const& path, Json::Value& out) {
    std::ifstream in(path);
    if (!in) {
        return false;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    std::string const text = ss.str();
    Json::CharReaderBuilder b;
    std::unique_ptr<Json::CharReader> r(b.newCharReader());
    std::string errs;
    return r->parse(text.data(), text.data() + text.size(), &out, &errs);
}

}  // namespace

Json::Value Registry::toJson() const {
    Json::Value v;
    v["version"] = 2;
    v["channelBase"] = channelBase;
    v["scanRanges"] = scanRanges;
    v["secrets"] = secrets.isObject() ? secrets : Json::Value(Json::objectValue);
    v["devices"] = Json::Value(Json::arrayValue);
    for (auto const& d : devices) {
        v["devices"].append(d.toJson());
    }
    return v;
}

void Registry::fromJson(Json::Value const& v) {
    devices.clear();
    channelBase = v.get("channelBase", 0).asUInt();
    scanRanges = v.get("scanRanges", "").asString();
    secrets = v["secrets"].isObject() ? v["secrets"] : Json::Value(Json::objectValue);
    if (v["devices"].isArray()) {
        for (auto const& e : v["devices"]) {
            upsert(DeviceRecord::fromJson(e));
        }
    }
}

bool Registry::load(std::string const& path) {
    Json::Value v;
    if (!readJson(path, v) || !v.isObject()) {
        return false;
    }
    fromJson(v);
    return true;
}

bool Registry::save(std::string const& path) const {
    Json::StreamWriterBuilder b;
    b["indentation"] = "  ";
    std::string const tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) {
            return false;
        }
        out << Json::writeString(b, toJson()) << "\n";
        if (!out) {
            return false;
        }
    }
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

int Registry::migrate(std::string const& tplinkJsonPath, std::string const& wizJsonPath) {
    int taken = 0;
    Json::Value t;
    if (readJson(tplinkJsonPath, t) && t.isArray()) {
        for (auto const& e : t) {
            std::string const ip = e.get("ip", "").asString();
            if (ip.empty()) {
                continue;
            }
            std::string const type = e.get("devicetype", "light").asString();
            int const plug = e.get("plugnumber", 0).asInt();
            DeviceRecord d;
            d.ip = ip;
            d.mac = formatMac(e.get("mac", "").asString());
            d.name = e.get("name", "").asString();
            d.brand = "tplink";
            d.extra = Json::Value(Json::objectValue);
            auto plugKind = [&]() { return plug > 0 ? Kind::Outlet : Kind::Plug; };
            if (type.find("kasaklaplight") != std::string::npos || type.find("tapolight") != std::string::npos) {
                d.kind = Kind::LightRGB;
                d.extra["protocol"] = "klap";
            } else if (type.find("kasaklapswitch") != std::string::npos || type.find("taposwitch") != std::string::npos) {
                d.kind = plugKind();
                d.outlet = plug;
                d.extra["protocol"] = "klap";
            } else if (type.find("goveelight") != std::string::npos) {
                d.brand = "govee";
                d.kind = Kind::LightRGB;
            } else if (type.find("tasmotalight") != std::string::npos) {
                d.brand = "tasmota";
                d.kind = Kind::LightRGB;
            } else if (type.find("tasmotaswitch") != std::string::npos) {
                d.brand = "tasmota";
                d.kind = plugKind();
                d.outlet = plug;
            } else if (type.find("switch") != std::string::npos) {
                d.kind = plugKind();
                d.outlet = plug;
                d.extra["protocol"] = "legacy";
            } else {
                d.kind = Kind::LightRGB;
                d.extra["protocol"] = "legacy";
            }
            unsigned const sc = e.get("startchannel", 0).asUInt();
            d.owner = sc > 0 ? Owner::Sequence : Owner::External;
            d.channelStart = sc;
            d.id = d.makeId();
            upsert(d);
            ++taken;
        }
    }
    Json::Value w;
    if (readJson(wizJsonPath, w) && w.isArray()) {
        for (auto const& e : w) {
            std::string const ip = e.get("ip", "").asString();
            if (ip.empty()) {
                continue;
            }
            DeviceRecord d;
            d.brand = "wiz";
            d.ip = ip;
            d.mac = formatMac(e.get("mac", "").asString());
            d.name = e.get("name", "").asString();
            std::string const type = e.get("devicetype", "rgb").asString();
            d.kind = type == "switch" ? Kind::Plug : (type == "white" ? Kind::LightWhite : Kind::LightRGB);
            d.kelvin = e.get("kelvin", 0).asInt();
            unsigned const sc = e.get("startchannel", 0).asUInt();
            d.owner = sc > 0 ? Owner::Sequence : Owner::External;
            d.channelStart = sc;
            d.extra = Json::Value(Json::objectValue);
            d.id = d.makeId();
            upsert(d);
            ++taken;
        }
    }
    return taken;
}

DeviceRecord* Registry::find(std::string const& id) {
    for (auto& d : devices) {
        if (d.id == id) {
            return &d;
        }
    }
    return nullptr;
}

DeviceRecord const* Registry::find(std::string const& id) const {
    for (auto const& d : devices) {
        if (d.id == id) {
            return &d;
        }
    }
    return nullptr;
}

DeviceRecord& Registry::upsert(DeviceRecord d) {
    if (d.id.empty()) {
        d.id = d.makeId();
    }
    if (DeviceRecord* e = find(d.id)) {
        *e = std::move(d);
        return *e;
    }
    devices.push_back(std::move(d));
    return devices.back();
}

bool Registry::remove(std::string const& id) {
    auto it = std::remove_if(devices.begin(), devices.end(), [&](DeviceRecord const& d) { return d.id == id; });
    bool const removed = it != devices.end();
    devices.erase(it, devices.end());
    return removed;
}

int Registry::allocate(bool* ok) {
    if (ok) {
        *ok = channelBase > 0;
    }
    if (channelBase == 0) {
        return 0;
    }
    int given = 0;
    for (auto& d : devices) {
        if (d.owner != Owner::Sequence || d.channelStart != 0 || d.channelCount() == 0) {
            continue;
        }
        // Blocks in use, sorted, at or after the base.
        std::vector<std::pair<unsigned, unsigned>> used;
        for (auto const& o : devices) {
            if (o.channelStart > 0 && o.channelCount() > 0) {
                used.emplace_back(o.channelStart, o.channelStart + o.channelCount());
            }
        }
        std::sort(used.begin(), used.end());
        unsigned at = channelBase;
        for (auto const& u : used) {
            if (u.second <= at) {
                continue;
            }
            if (u.first >= at + d.channelCount()) {
                break;  // the hole before this block fits
            }
            at = std::max(at, u.second);
        }
        d.channelStart = at;
        ++given;
    }
    return given;
}

std::vector<std::string> Registry::overlaps() const {
    std::vector<std::string> out;
    for (size_t i = 0; i < devices.size(); ++i) {
        auto const& a = devices[i];
        if (a.channelStart == 0 || a.channelCount() == 0) {
            continue;
        }
        for (size_t j = 0; j < devices.size(); ++j) {
            auto const& b = devices[j];
            if (i == j || b.channelStart == 0 || b.channelCount() == 0) {
                continue;
            }
            if (a.channelStart < b.channelStart + b.channelCount() && b.channelStart < a.channelStart + a.channelCount()) {
                out.push_back(a.id);
                break;
            }
        }
    }
    return out;
}

unsigned Registry::endChannel() const {
    unsigned end = channelBase;
    for (auto const& d : devices) {
        if (d.channelStart > 0) {
            end = std::max(end, d.channelStart + d.channelCount());
        }
    }
    return end;
}

}  // namespace sh
