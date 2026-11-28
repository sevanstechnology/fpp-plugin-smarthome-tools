// Shelly and Tasmota: both answer plain HTTP, so they are found by asking
// each address of the scan (or this box's own networks) in parallel.

#include "NewDrivers.h"

#include "../sh/JsonUtil.h"
#include "../sh/Net.h"

#include <algorithm>
#include <cstdio>
#include <mutex>

namespace sh {

namespace {

using std::chrono::milliseconds;

std::vector<std::string> httpHosts(DiscoverContext const& ctx) {
    return ctx.sweep.empty() ? localSweepHosts() : ctx.sweep;
}

std::string hex2(uint8_t r, uint8_t g, uint8_t b) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02X%02X%02X", r, g, b);
    return buf;
}

std::string urlEncode(std::string const& s) {
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

// ---- Shelly ---------------------------------------------------------------

class ShellyEndpoint : public Endpoint {
public:
    ShellyEndpoint(std::string ip, uint16_t port, int gen, std::string component, int index, Kind kind)
        : m_ip(std::move(ip)), m_port(port), m_gen(gen), m_comp(std::move(component)), m_idx(index), m_kind(kind) {}

    bool apply(State const& s, std::atomic<bool> const&) override {
        bool const on = s.kind != State::Kind::Off;
        if (m_gen >= 2) {
            Json::Value p;
            p["id"] = m_idx;
            p["on"] = on;
            std::string method = "Switch.Set";
            if (m_comp == "light") {
                method = "Light.Set";
                if (s.kind == State::Kind::White) p["brightness"] = std::max(1, s.a * 100 / 255);
            } else if (m_comp == "rgb" || m_comp == "rgbw") {
                method = m_comp == "rgb" ? "RGB.Set" : "RGBW.Set";
                if (s.kind == State::Kind::RGB) {
                    uint8_t const top = std::max(s.a, std::max(s.b, s.c));
                    Json::Value rgb(Json::arrayValue);
                    rgb.append(s.a * 255 / top);
                    rgb.append(s.b * 255 / top);
                    rgb.append(s.c * 255 / top);
                    p["rgb"] = rgb;
                    p["brightness"] = std::max(1, top * 100 / 255);
                }
            }
            return rpc(method, p);
        }
        // Gen1
        std::string path;
        if (m_comp == "color") {
            path = "/color/" + std::to_string(m_idx) + "?turn=" + (on ? "on" : "off");
            if (s.kind == State::Kind::RGB) {
                uint8_t const top = std::max(s.a, std::max(s.b, s.c));
                path += "&mode=color&red=" + std::to_string(s.a * 255 / top) + "&green=" + std::to_string(s.b * 255 / top) +
                        "&blue=" + std::to_string(s.c * 255 / top) + "&gain=" + std::to_string(std::max(1, top * 100 / 255));
            }
        } else if (m_comp == "light") {
            path = "/light/" + std::to_string(m_idx) + "?turn=" + (on ? "on" : "off");
            if (s.kind == State::Kind::White) path += "&brightness=" + std::to_string(std::max(1, s.a * 100 / 255));
        } else {
            path = "/relay/" + std::to_string(m_idx) + "?turn=" + (on ? "on" : "off");
        }
        HttpResult r = httpRequest("GET", m_ip, m_port, path, "", "application/json", {}, milliseconds(1500));
        return r.status == 200;
    }
    Status query() override {
        Status st;
        if (m_gen >= 2) {
            std::string const method = m_comp == "light" ? "Light.GetStatus"
                                       : m_comp == "rgb" ? "RGB.GetStatus"
                                       : m_comp == "rgbw" ? "RGBW.GetStatus"
                                                          : "Switch.GetStatus";
            HttpResult r = httpRequest("GET", m_ip, m_port, "/rpc/" + method + "?id=" + std::to_string(m_idx));
            Json::Value const v = parseJson(r.body);
            if (r.status == 200 && v.isObject()) {
                st.online = true;
                st.on = v.get("output", false).asBool() ? 1 : 0;
                st.level = v.get("brightness", -1).asInt();
            }
        } else {
            HttpResult r = httpRequest("GET", m_ip, m_port, "/status");
            Json::Value const v = parseJson(r.body);
            if (r.status == 200 && v.isObject()) {
                st.online = true;
                char const* key = m_comp == "relay" ? "relays" : "lights";
                if (v[key].isArray() && static_cast<int>(v[key].size()) > m_idx) {
                    st.on = v[key][m_idx].get("ison", false).asBool() ? 1 : 0;
                    st.level = v[key][m_idx].get("brightness", v[key][m_idx].get("gain", -1)).asInt();
                }
                st.mac = formatMac(v.get("mac", "").asString());
            }
        }
        if (!st.online) {
            st.detail = "no answer";
        }
        return st;
    }

private:
    bool rpc(std::string const& method, Json::Value const& params) {
        Json::Value b;
        b["id"] = 1;
        b["method"] = method;
        b["params"] = params;
        HttpResult r = httpRequest("POST", m_ip, m_port, "/rpc", writeJson(b), "application/json", {}, milliseconds(1500));
        return r.status == 200 && !parseJson(r.body).isMember("error");
    }
    std::string m_ip;
    uint16_t m_port;
    int m_gen;
    std::string m_comp;
    int m_idx;
    Kind m_kind;
};

// ---- Tasmota --------------------------------------------------------------

class TasmotaEndpoint : public Endpoint {
public:
    TasmotaEndpoint(std::string ip, uint16_t port, int outlet, Kind kind)
        : m_ip(std::move(ip)), m_port(port), m_outlet(outlet), m_kind(kind) {}

    bool apply(State const& s, std::atomic<bool> const&) override {
        std::string const power = "Power" + (m_outlet > 0 ? std::to_string(m_outlet) : std::string());
        switch (s.kind) {
        case State::Kind::Off: return cmnd(power + " Off");
        case State::Kind::On: return cmnd(power + " On");
        case State::Kind::RGB: return cmnd("Backlog Power On; Color " + hex2(s.a, s.b, s.c));
        case State::Kind::White: return cmnd("Backlog Power On; Dimmer " + std::to_string(std::max(1, s.a * 100 / 255)));
        }
        return false;
    }
    bool white(int kelvin, int percent) override {
        if (percent <= 0) {
            return cmnd("Power Off");
        }
        int const mireds = std::clamp(kelvin > 0 ? 1000000 / kelvin : 370, 153, 500);
        return cmnd("Backlog Power On; CT " + std::to_string(mireds) + "; Dimmer " + std::to_string(percent));
    }
    bool level(int percent) override {
        return percent <= 0 ? cmnd("Power Off") : cmnd("Backlog Power On; Dimmer " + std::to_string(std::min(100, percent)));
    }
    Status query() override {
        Status st;
        HttpResult r = httpRequest("GET", m_ip, m_port, "/cm?cmnd=" + urlEncode("Status 11"));
        Json::Value const sts = parseJson(r.body)["StatusSTS"];
        if (sts.isObject()) {
            st.online = true;
            std::string const key = m_outlet > 0 && sts.isMember("POWER" + std::to_string(m_outlet))
                                        ? "POWER" + std::to_string(m_outlet)
                                        : "POWER";
            if (sts.isMember(key)) {
                st.on = sts[key].asString() == "ON" ? 1 : 0;
            }
            st.level = sts.get("Dimmer", -1).asInt();
        } else {
            st.detail = "no answer";
        }
        return st;
    }

private:
    bool cmnd(std::string const& c) {
        HttpResult r = httpRequest("GET", m_ip, m_port, "/cm?cmnd=" + urlEncode(c), "", "application/json", {}, milliseconds(1500));
        return r.status == 200 && !parseJson(r.body).isMember("Command");  // {"Command":"Unknown"} on errors
    }
    std::string m_ip;
    uint16_t m_port;
    int m_outlet;
    Kind m_kind;
};

}  // namespace

std::vector<Found> ShellyDriver::discover(DiscoverContext const& ctx) {
    if (ctx.progress) {
        ctx.progress("Asking each address for Shelly devices");
    }
    std::vector<Found> out;
    std::mutex m;
    forEachParallel(httpHosts(ctx), 32, [&](std::string const& ip) {
        HttpResult r = httpRequest("GET", ip, m_port, "/shelly", "", "application/json", {}, milliseconds(700));
        Json::Value const v = parseJson(r.body);
        if (r.status != 200 || !v.isObject() || !(v.isMember("type") || v.isMember("gen") || v.isMember("app"))) {
            return;
        }
        Found f;
        f.brand = "shelly";
        f.ip = ip;
        f.mac = formatMac(v.get("mac", "").asString());
        f.protocol = "Shelly HTTP";
        int const gen = v.get("gen", 1).asInt();
        f.extra["gen"] = gen;
        bool const auth = gen >= 2 ? v.get("auth_en", false).asBool() : v.get("auth", false).asBool();
        if (auth) {
            f.supported = false;
            f.note = "Password protected; turn off its login to control it from FPP";
        }
        std::vector<std::pair<std::string, int>> comps;  // component, index
        if (gen >= 2) {
            f.model = v.get("model", "").asString();
            f.name = v["name"].isString() ? v["name"].asString() : v.get("app", "Shelly").asString();
            HttpResult s = httpRequest("GET", ip, m_port, "/rpc/Shelly.GetStatus", "", "application/json", {}, milliseconds(1500));
            Json::Value const st = parseJson(s.body);
            if (st.isObject()) {
                for (auto const& k : st.getMemberNames()) {
                    auto const colon = k.find(':');
                    if (colon == std::string::npos) {
                        continue;
                    }
                    std::string const c = k.substr(0, colon);
                    if (c == "switch" || c == "light" || c == "rgb" || c == "rgbw") {
                        comps.emplace_back(c, std::atoi(k.c_str() + colon + 1));
                    }
                }
            }
        } else {
            std::string const type = v.get("type", "").asString();
            f.model = type;
            HttpResult s = httpRequest("GET", ip, m_port, "/settings", "", "application/json", {}, milliseconds(1500));
            Json::Value const st = parseJson(s.body);
            f.name = st["name"].isString() && !st["name"].asString().empty() ? st["name"].asString() : "Shelly " + type;
            if (type == "SHBLB-1" || type == "SHRGBW2" || type == "SHCB-1") {
                comps.emplace_back("color", 0);
            } else if (type.rfind("SHDM", 0) == 0 || type == "SHBDUO-1" || type == "SHVIN-1") {
                comps.emplace_back("light", 0);
            } else {
                int const n = std::max(1, v.get("num_outputs", 1).asInt());
                for (int i = 0; i < n; ++i) {
                    comps.emplace_back("relay", i);
                }
            }
        }
        std::sort(comps.begin(), comps.end(), [](auto const& a, auto const& b) { return a.second < b.second; });
        if (comps.empty()) {
            comps.emplace_back(gen >= 2 ? "switch" : "relay", 0);
        }
        std::string const comp = comps[0].first;
        f.extra["component"] = comp;
        if (comp == "rgb" || comp == "rgbw" || comp == "color") {
            f.kind = Kind::LightRGB;
        } else if (comp == "light") {
            f.kind = Kind::LightWhite;
        } else {
            f.kind = Kind::Plug;
            if (comps.size() > 1) {
                for (size_t i = 0; i < comps.size(); ++i) {
                    f.outletNames.push_back(f.name + " " + std::to_string(i + 1));
                }
            }
        }
        std::lock_guard<std::mutex> l(m);
        out.push_back(f);
    }, ctx.cancel);
    return out;
}

std::unique_ptr<Endpoint> ShellyDriver::open(DeviceRecord const& d) {
    int const gen = d.extra.get("gen", 1).asInt();
    std::string const comp = d.extra.get("component", gen >= 2 ? "switch" : "relay").asString();
    int const index = d.outlet > 0 ? d.outlet - 1 : 0;
    uint16_t const port = static_cast<uint16_t>(d.extra.get("httpPort", m_port).asUInt());
    return std::make_unique<ShellyEndpoint>(d.ip, port, gen, comp, index, d.kind);
}

std::vector<Found> TasmotaDriver::discover(DiscoverContext const& ctx) {
    if (ctx.progress) {
        ctx.progress("Asking each address for Tasmota devices");
    }
    std::vector<Found> out;
    std::mutex m;
    forEachParallel(httpHosts(ctx), 32, [&](std::string const& ip) {
        HttpResult r = httpRequest("GET", ip, m_port, "/cm?cmnd=" + urlEncode("Status 0"), "", "application/json", {},
                                   milliseconds(700));
        Json::Value const v = parseJson(r.body);
        if (r.status != 200 || !v["Status"].isObject()) {
            if (r.status == 401) {
                Found f;
                f.brand = "tasmota";
                f.ip = ip;
                f.supported = false;
                f.note = "Password protected (web password); remove it to control it from FPP";
                std::lock_guard<std::mutex> l(m);
                out.push_back(f);
            }
            return;
        }
        Found f;
        f.brand = "tasmota";
        f.ip = ip;
        f.protocol = "Tasmota HTTP";
        Json::Value const& s = v["Status"];
        f.name = s.get("DeviceName", "").asString();
        if (f.name.empty() && s["FriendlyName"].isArray() && !s["FriendlyName"].empty()) {
            f.name = s["FriendlyName"][0].asString();
        }
        f.mac = formatMac(v["StatusNET"].get("Mac", "").asString());
        f.model = v["StatusFWR"].get("Hardware", "").asString();
        Json::Value const& sts = v["StatusSTS"];
        int powers = 0;
        for (auto const& k : sts.getMemberNames()) {
            if (k.rfind("POWER", 0) == 0) {
                ++powers;
            }
        }
        if (sts.isMember("Color") || sts.isMember("HSBColor")) {
            std::string const col = sts.get("Color", "").asString();
            f.kind = (col.size() >= 6 || sts.isMember("HSBColor")) ? Kind::LightRGB : Kind::LightWhite;
        } else if (sts.isMember("Dimmer")) {
            f.kind = Kind::LightWhite;
        } else {
            f.kind = Kind::Plug;
            if (powers > 1) {
                for (int i = 1; i <= powers; ++i) {
                    f.outletNames.push_back(f.name + " " + std::to_string(i));
                }
            }
        }
        std::lock_guard<std::mutex> l(m);
        out.push_back(f);
    }, ctx.cancel);
    return out;
}

std::unique_ptr<Endpoint> TasmotaDriver::open(DeviceRecord const& d) {
    uint16_t const port = static_cast<uint16_t>(d.extra.get("httpPort", m_port).asUInt());
    return std::make_unique<TasmotaEndpoint>(d.ip, port, d.outlet, d.kind);
}

}  // namespace sh
