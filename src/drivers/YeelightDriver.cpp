#include "NewDrivers.h"

#include "../core/Klap.h"
#include "../sh/JsonUtil.h"
#include "../sh/Net.h"

#include <algorithm>
#include <map>
#include <sstream>

namespace sh {

namespace {

std::string header(std::string const& reply, std::string const& name) {
    std::istringstream in(reply);
    std::string line;
    std::string const want = name + ":";
    while (std::getline(in, line)) {
        std::string lower;
        for (char c : line) {
            lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (lower.rfind(want, 0) == 0) {
            std::string v = line.substr(want.size());
            v.erase(0, v.find_first_not_of(" \t"));
            while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) {
                v.pop_back();
            }
            return v;
        }
    }
    return "";
}

class YeelightEndpoint : public Endpoint {
public:
    YeelightEndpoint(std::string ip, uint16_t port) : m_ip(std::move(ip)), m_port(port) {}

    bool apply(State const& s, std::atomic<bool> const&) override {
        switch (s.kind) {
        case State::Kind::Off: return call("set_power", R"(["off","sudden",0])");
        case State::Kind::On: return call("set_power", R"(["on","sudden",0])");
        case State::Kind::RGB: {
            uint8_t const top = std::max(s.a, std::max(s.b, s.c));
            int const rgb = (s.a * 255 / top) << 16 | (s.b * 255 / top) << 8 | (s.c * 255 / top);
            return call("set_power", R"(["on","sudden",0])") &&
                   call("set_rgb", "[" + std::to_string(rgb) + ",\"sudden\",0]") &&
                   call("set_bright", "[" + std::to_string(std::max(1, top * 100 / 255)) + ",\"sudden\",0]");
        }
        case State::Kind::White:
            return call("set_power", R"(["on","sudden",0])") &&
                   call("set_bright", "[" + std::to_string(std::max(1, s.a * 100 / 255)) + ",\"sudden\",0]");
        }
        return false;
    }
    bool white(int kelvin, int percent) override {
        if (percent <= 0) {
            return call("set_power", R"(["off","sudden",0])");
        }
        return call("set_power", R"(["on","sudden",0])") &&
               call("set_ct_abx", "[" + std::to_string(std::clamp(kelvin, 1700, 6500)) + ",\"sudden\",0]") &&
               call("set_bright", "[" + std::to_string(std::min(100, percent)) + ",\"sudden\",0]");
    }
    bool level(int percent) override {
        if (percent <= 0) {
            return call("set_power", R"(["off","sudden",0])");
        }
        return call("set_power", R"(["on","sudden",0])") &&
               call("set_bright", "[" + std::to_string(std::min(100, percent)) + ",\"sudden\",0]");
    }
    Status query() override {
        Status st;
        std::string const reply =
            tcpRequestLine(m_ip, m_port, "{\"id\":1,\"method\":\"get_prop\",\"params\":[\"power\",\"bright\"]}\r\n",
                           std::chrono::milliseconds(1500));
        Json::Value const v = parseJson(reply);
        if (v["result"].isArray() && v["result"].size() >= 2) {
            st.online = true;
            st.on = v["result"][0].asString() == "on" ? 1 : 0;
            st.level = std::atoi(v["result"][1].asString().c_str());
        } else {
            st.detail = "no answer (is LAN Control on in the Yeelight app?)";
        }
        return st;
    }

private:
    bool call(std::string const& method, std::string const& params) {
        std::string const reply = tcpRequestLine(
            m_ip, m_port, "{\"id\":1,\"method\":\"" + method + "\",\"params\":" + params + "}\r\n",
            std::chrono::milliseconds(1500));
        Json::Value const v = parseJson(reply);
        return v["result"].isArray() && !v["result"].empty() && v["result"][0].asString() == "ok";
    }
    std::string m_ip;
    uint16_t m_port;
};

}  // namespace

std::vector<Found> YeelightDriver::discover(DiscoverContext const& ctx) {
    if (ctx.progress) {
        ctx.progress("Asking for Yeelight lights");
    }
    std::string const search = "M-SEARCH * HTTP/1.1\r\nHOST: " + m_ports.group + ":" + std::to_string(m_ports.ssdp) +
                               "\r\nMAN: \"ssdp:discover\"\r\nST: wifi_bulb\r\n\r\n";
    std::vector<std::string> targets;
    if (!m_ports.group.empty()) {
        targets.push_back(m_ports.group);
    }
    targets.insert(targets.end(), ctx.sweep.begin(), ctx.sweep.end());
    std::map<std::string, Found> found;
    udpSweep(targets, { { m_ports.ssdp, search } }, ctx.duration, 3, 0,
             [&](std::string const& from, uint16_t, std::string const& reply, SendTo const&) {
                 std::string const loc = header(reply, "location");
                 if (loc.rfind("yeelight://", 0) != 0) {
                     return;
                 }
                 Found f;
                 f.brand = "yeelight";
                 // The address the reply came from is the bulb's; the one in
                 // Location can be stale or wrong behind NAT.
                 f.ip = from;
                 std::string const hostPort = loc.substr(11);
                 auto const colon = hostPort.find(':');
                 if (colon != std::string::npos) {
                     f.extra["controlPort"] = std::atoi(hostPort.c_str() + colon + 1);
                 }
                 std::string const model = header(reply, "model");
                 f.model = model;
                 f.kind = (model == "mono" || model == "ct_bulb" || model == "ceiling" || model == "desklamp")
                              ? Kind::LightWhite
                              : Kind::LightRGB;
                 std::string name = header(reply, "name");
                 std::string decoded;
                 if (!name.empty() && tplink::klap::base64Decode(name, decoded) &&
                     std::all_of(decoded.begin(), decoded.end(), [](unsigned char c) { return c >= 0x20; })) {
                     name = decoded;
                 }
                 f.name = name.empty() ? "Yeelight " + model : name;
                 f.protocol = "Yeelight LAN";
                 f.slow = true;
                 f.note = "Takes about 1 command a second: fine for scenes, not for fast sequences";
                 f.extra["deviceId"] = header(reply, "id");
                 found[f.ip] = f;
             },
             ctx.cancel, m_ports.group);
    std::vector<Found> out;
    for (auto& kv : found) {
        out.push_back(kv.second);
    }
    return out;
}

std::unique_ptr<Endpoint> YeelightDriver::open(DeviceRecord const& d) {
    return std::make_unique<YeelightEndpoint>(d.ip, static_cast<uint16_t>(d.extra.get("controlPort", m_ports.control).asUInt()));
}

}  // namespace sh
