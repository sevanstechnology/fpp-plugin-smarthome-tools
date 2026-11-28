#include "NewDrivers.h"

#include "../sh/JsonUtil.h"
#include "../sh/Net.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <thread>

namespace sh {

namespace {

using std::chrono::milliseconds;
using Clock = std::chrono::steady_clock;

// A bridge takes about 10 commands a second; space them per bridge.
void waitTurn(std::string const& bridge) {
    static std::mutex m;
    static std::map<std::string, Clock::time_point> next;
    Clock::time_point at;
    {
        std::lock_guard<std::mutex> l(m);
        auto const now = Clock::now();
        auto& n = next[bridge];
        at = std::max(now, n);
        n = at + milliseconds(100);
    }
    std::this_thread::sleep_until(at);
}

std::string ssdpHeader(std::string const& reply, char const* name) {
    std::string lower;
    for (char c : reply) {
        lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    std::string const want = std::string("\n") + name + ":";
    auto const at = lower.find(want);
    if (at == std::string::npos) {
        return "";
    }
    auto const start = reply.find_first_not_of(" \t", at + want.size());
    auto const end = reply.find('\r', start);
    return start == std::string::npos ? "" : reply.substr(start, end - start);
}

class HueEndpoint : public Endpoint {
public:
    HueEndpoint(std::string ip, uint16_t port, std::string user, int light, Kind kind)
        : m_ip(std::move(ip)), m_port(port), m_user(std::move(user)), m_light(light), m_kind(kind) {}

    bool apply(State const& s, std::atomic<bool> const&) override {
        Json::Value b;
        b["transitiontime"] = 0;
        switch (s.kind) {
        case State::Kind::Off: b["on"] = false; break;
        case State::Kind::On: b["on"] = true; break;
        case State::Kind::RGB: {
            double x, y;
            HueDriver::rgbToXy(s.a, s.b, s.c, x, y);
            uint8_t const top = std::max(s.a, std::max(s.b, s.c));
            b["on"] = true;
            Json::Value xy(Json::arrayValue);
            xy.append(std::round(x * 10000) / 10000);
            xy.append(std::round(y * 10000) / 10000);
            b["xy"] = xy;
            b["bri"] = std::max(1, top * 254 / 255);
            break;
        }
        case State::Kind::White:
            b["on"] = true;
            b["bri"] = std::max(1, s.a * 254 / 255);
            break;
        }
        if (m_kind == Kind::Plug || m_kind == Kind::Outlet) {
            Json::Value p;
            p["on"] = b["on"];
            return put(p);
        }
        return put(b);
    }
    bool white(int kelvin, int percent) override {
        Json::Value b;
        b["transitiontime"] = 0;
        b["on"] = percent > 0;
        if (percent > 0) {
            b["bri"] = std::max(1, std::min(100, percent) * 254 / 100);
            if (kelvin > 0) {
                b["ct"] = std::clamp(1000000 / kelvin, 153, 500);
            }
        }
        return put(b);
    }
    bool level(int percent) override {
        Json::Value b;
        b["transitiontime"] = 0;
        b["on"] = percent > 0;
        if (percent > 0) {
            b["bri"] = std::max(1, std::min(100, percent) * 254 / 100);
        }
        return put(b);
    }
    Status query() override {
        Status st;
        if (m_user.empty()) {
            st.detail = "bridge not paired";
            return st;
        }
        HttpResult r = httpRequest("GET", m_ip, m_port, "/api/" + m_user + "/lights/" + std::to_string(m_light));
        Json::Value const v = parseJson(r.body);
        if (r.status == 200 && v["state"].isObject()) {
            st.online = v["state"].get("reachable", true).asBool();
            st.on = v["state"].get("on", false).asBool() ? 1 : 0;
            if (v["state"].isMember("bri")) {
                st.level = v["state"]["bri"].asInt() * 100 / 254;
            }
            st.detail = st.online ? v.get("type", "").asString() : "the bridge can't reach this light";
        } else {
            st.detail = r.status ? "the bridge refused (unpaired?)" : "bridge not answering";
        }
        return st;
    }

private:
    bool put(Json::Value const& body) {
        if (m_user.empty()) {
            return false;
        }
        waitTurn(m_ip);
        HttpResult r = httpRequest("PUT", m_ip, m_port, "/api/" + m_user + "/lights/" + std::to_string(m_light) + "/state",
                                   writeJson(body), "application/json", {}, milliseconds(1500));
        Json::Value const v = parseJson(r.body);
        if (r.status != 200 || !v.isArray() || v.empty()) {
            return false;
        }
        for (auto const& e : v) {
            if (e.isMember("error")) {
                return false;
            }
        }
        return true;
    }
    std::string m_ip;
    uint16_t m_port;
    std::string m_user;
    int m_light;
    Kind m_kind;
};

Kind kindForType(std::string const& type) {
    std::string t;
    for (char c : type) {
        t += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (t.find("color light") != std::string::npos) {  // "Extended color light", "Color light"
        return Kind::LightRGB;
    }
    if (t.find("plug") != std::string::npos || t.find("on/off") != std::string::npos) {
        return Kind::Plug;
    }
    return Kind::LightWhite;  // "Color temperature light", "Dimmable light"
}

}  // namespace

void HueDriver::rgbToXy(uint8_t r, uint8_t g, uint8_t b, double& x, double& y) {
    auto lin = [](double v) { return v > 0.04045 ? std::pow((v + 0.055) / 1.055, 2.4) : v / 12.92; };
    double const R = lin(r / 255.0), G = lin(g / 255.0), B = lin(b / 255.0);
    double const X = R * 0.664511 + G * 0.154324 + B * 0.162028;
    double const Y = R * 0.283881 + G * 0.668433 + B * 0.047685;
    double const Z = R * 0.000088 + G * 0.072310 + B * 0.986039;
    double const sum = X + Y + Z;
    if (sum <= 0) {
        x = 0.3227;  // white point
        y = 0.329;
        return;
    }
    x = X / sum;
    y = Y / sum;
}

void HueDriver::setUser(std::string const& bridgeMac, std::string const& username) {
    std::lock_guard<std::mutex> l(m_users);
    m_byMac[formatMac(bridgeMac)] = username;
}

std::string HueDriver::user(std::string const& bridgeMac) const {
    std::lock_guard<std::mutex> l(m_users);
    auto it = m_byMac.find(formatMac(bridgeMac));
    return it == m_byMac.end() ? "" : it->second;
}

bool HueDriver::pair(std::string const& ip, std::string& username, std::string& mac, std::string& error) {
    HttpResult c = httpRequest("GET", ip, m_port, "/api/config");
    Json::Value const cfg = parseJson(c.body);
    mac = formatMac(cfg.get("mac", "").asString());
    if (mac.empty()) {
        error = "No Hue Bridge answered at " + ip;
        return false;
    }
    HttpResult r = httpRequest("POST", ip, m_port, "/api", R"({"devicetype":"fpp_smarthome#fpp"})");
    Json::Value const v = parseJson(r.body);
    if (v.isArray() && !v.empty() && v[0]["success"].isObject()) {
        username = v[0]["success"].get("username", "").asString();
        if (!username.empty()) {
            setUser(mac, username);
            return true;
        }
    }
    if (v.isArray() && !v.empty() && v[0]["error"].get("type", 0).asInt() == 101) {
        error = "Press the round link button on the Hue Bridge, then click Pair within 30 seconds";
    } else {
        error = "The bridge didn't give a username";
    }
    return false;
}

std::vector<Found> HueDriver::discover(DiscoverContext const& ctx) {
    if (ctx.progress) {
        ctx.progress("Looking for Philips Hue bridges");
    }
    std::set<std::string> bridges;
    std::mutex m;
    // SSDP: bridges answer with a hue-bridgeid header.
    std::string const search = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: ssdp:all\r\n\r\n";
    udpSweep({ "239.255.255.250" }, { { m_ssdp, search } }, std::min(ctx.duration, milliseconds(2500)), 2, 0,
             [&](std::string const& ip, uint16_t, std::string const& reply, SendTo const&) {
                 if (!ssdpHeader(reply, "hue-bridgeid").empty() || reply.find("IpBridge") != std::string::npos) {
                     std::lock_guard<std::mutex> l(m);
                     bridges.insert(ip);
                 }
             },
             ctx.cancel, "239.255.255.250");
    // And each scanned address, for networks without multicast.
    forEachParallel(ctx.sweep, 32, [&](std::string const& ip) {
        HttpResult r = httpRequest("GET", ip, m_port, "/api/config", "", "application/json", {}, milliseconds(700));
        if (r.status == 200 && parseJson(r.body).isMember("bridgeid")) {
            std::lock_guard<std::mutex> l(m);
            bridges.insert(ip);
        }
    }, ctx.cancel);

    std::vector<Found> out;
    for (auto const& ip : bridges) {
        HttpResult c = httpRequest("GET", ip, m_port, "/api/config");
        Json::Value const cfg = parseJson(c.body);
        std::string const mac = formatMac(cfg.get("mac", "").asString());
        std::string const bridgeName = cfg.get("name", "Hue Bridge").asString();
        std::string const u = user(mac);
        if (u.empty()) {
            Found f;
            f.brand = "hue";
            f.ip = ip;
            f.mac = mac;
            f.name = bridgeName;
            f.model = cfg.get("modelid", "").asString();
            f.protocol = "Hue Bridge";
            f.supported = false;
            f.note = "Not paired yet: press the bridge's link button, then Pair";
            f.extra["bridge"] = true;
            f.extra["needsPairing"] = true;
            out.push_back(f);
            continue;
        }
        HttpResult l = httpRequest("GET", ip, m_port, "/api/" + u + "/lights");
        Json::Value const lights = parseJson(l.body);
        if (!lights.isObject()) {
            Found f;
            f.brand = "hue";
            f.ip = ip;
            f.mac = mac;
            f.name = bridgeName;
            f.supported = false;
            f.note = "The bridge refused the saved pairing; pair it again";
            f.extra["bridge"] = true;
            f.extra["needsPairing"] = true;
            out.push_back(f);
            continue;
        }
        for (auto const& id : lights.getMemberNames()) {
            Json::Value const& li = lights[id];
            Found f;
            f.brand = "hue";
            f.ip = ip;
            f.mac = mac;
            f.unit = std::atoi(id.c_str());
            f.name = li.get("name", "Hue light " + id).asString();
            f.model = li.get("modelid", "").asString();
            f.kind = kindForType(li.get("type", "").asString());
            f.protocol = "Hue via " + bridgeName;
            f.extra["lightId"] = f.unit;
            f.extra["uniqueId"] = li.get("uniqueid", "").asString();
            if (!li["state"].get("reachable", true).asBool()) {
                f.note = "The bridge can't reach this light right now";
            }
            out.push_back(f);
        }
    }
    return out;
}

std::unique_ptr<Endpoint> HueDriver::open(DeviceRecord const& d) {
    uint16_t const port = static_cast<uint16_t>(d.extra.get("httpPort", m_port).asUInt());
    return std::make_unique<HueEndpoint>(d.ip, port, user(d.mac), d.outlet, d.kind);
}

}  // namespace sh
