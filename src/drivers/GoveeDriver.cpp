#include "NewDrivers.h"

#include "../sh/JsonUtil.h"
#include "../sh/Net.h"

#include <map>
#include <thread>

namespace sh {

std::mutex& GoveeDriver::replyPortMutex() {
    static std::mutex m;
    return m;
}

namespace {

std::string cmd(std::string const& name, Json::Value const& data) {
    Json::Value v;
    v["msg"]["cmd"] = name;
    v["msg"]["data"] = data;
    return writeJson(v);
}

class GoveeEndpoint : public Endpoint {
public:
    GoveeEndpoint(std::string ip, GoveeDriver::Ports p) : m_ip(std::move(ip)), m_p(std::move(p)) {}

    // Govee doesn't acknowledge commands, so each is sent twice (UDP) and
    // counted as done; query() tells whether the device is really there.
    bool apply(State const& s, std::atomic<bool> const&) override {
        switch (s.kind) {
        case State::Kind::Off: return send(cmd("turn", obj("value", 0)));
        case State::Kind::On: return send(cmd("turn", obj("value", 1)));
        case State::Kind::RGB: {
            uint8_t const top = std::max(s.a, std::max(s.b, s.c));
            Json::Value d;
            d["color"]["r"] = s.a * 255 / top;
            d["color"]["g"] = s.b * 255 / top;
            d["color"]["b"] = s.c * 255 / top;
            d["colorTemInKelvin"] = 0;
            bool ok = send(cmd("turn", obj("value", 1)));
            ok = send(cmd("colorwc", d)) && ok;
            return send(cmd("brightness", obj("value", std::max(1, top * 100 / 255)))) && ok;
        }
        case State::Kind::White: {
            bool ok = send(cmd("turn", obj("value", 1)));
            return send(cmd("brightness", obj("value", std::max(1, s.a * 100 / 255)))) && ok;
        }
        }
        return false;
    }
    bool white(int kelvin, int percent) override {
        if (percent <= 0) {
            return send(cmd("turn", obj("value", 0)));
        }
        Json::Value d;
        d["color"]["r"] = 0;
        d["color"]["g"] = 0;
        d["color"]["b"] = 0;
        d["colorTemInKelvin"] = kelvin;
        bool ok = send(cmd("turn", obj("value", 1)));
        ok = send(cmd("colorwc", d)) && ok;
        return send(cmd("brightness", obj("value", percent))) && ok;
    }
    bool level(int percent) override {
        if (percent <= 0) {
            return send(cmd("turn", obj("value", 0)));
        }
        bool ok = send(cmd("turn", obj("value", 1)));
        return send(cmd("brightness", obj("value", std::min(100, percent)))) && ok;
    }
    Status query() override {
        Status st;
        std::lock_guard<std::mutex> l(GoveeDriver::replyPortMutex());
        Json::Value data;
        udpSweep({ m_ip }, { { m_p.control, cmd("devStatus", Json::Value(Json::objectValue)) } },
                 std::chrono::milliseconds(900), 3, m_p.reply,
                 [&](std::string const& ip, uint16_t, std::string const& payload, SendTo const&) {
                     Json::Value const v = parseJson(payload);
                     if (ip == m_ip && v["msg"]["cmd"].asString() == "devStatus") {
                         data = v["msg"]["data"];
                     }
                 });
        if (data.isObject()) {
            st.online = true;
            st.on = data.get("onOff", 0).asInt() ? 1 : 0;
            st.level = data.get("brightness", -1).asInt();
        } else {
            st.detail = "no answer (is LAN Control on in the Govee app?)";
        }
        return st;
    }

private:
    static Json::Value obj(char const* k, int v) {
        Json::Value o;
        o[k] = v;
        return o;
    }
    bool send(std::string const& payload) {
        bool const ok = udpSend(m_ip, m_p.control, payload);
        udpSend(m_ip, m_p.control, payload);
        return ok;
    }
    std::string m_ip;
    GoveeDriver::Ports m_p;
};

}  // namespace

std::vector<Found> GoveeDriver::discover(DiscoverContext const& ctx) {
    if (ctx.progress) {
        ctx.progress("Asking for Govee lights (LAN API)");
    }
    std::vector<std::string> targets;
    if (!m_ports.group.empty()) {
        targets.push_back(m_ports.group);
    }
    targets.insert(targets.end(), ctx.broadcastTargets.begin(), ctx.broadcastTargets.end());
    targets.insert(targets.end(), ctx.sweep.begin(), ctx.sweep.end());
    std::map<std::string, Found> found;
    std::lock_guard<std::mutex> l(replyPortMutex());
    udpSweep(targets, { { m_ports.scan, cmd("scan", [] { Json::Value d; d["account_topic"] = "reserve"; return d; }()) } },
             ctx.duration, 3, m_ports.reply,
             [&](std::string const& from, uint16_t, std::string const& payload, SendTo const&) {
                 Json::Value const v = parseJson(payload);
                 Json::Value const& d = v["msg"]["data"];
                 if (v["msg"]["cmd"].asString() != "scan" || !d.isObject()) {
                     return;
                 }
                 Found f;
                 f.brand = "govee";
                 f.ip = from;  // where the reply came from, not what the device says
                 // "device" is an 8-byte id whose last 6 bytes are the MAC.
                 std::string const dev = d.get("device", "").asString();
                 std::string hex;
                 for (char c : dev) {
                     if (std::isxdigit(static_cast<unsigned char>(c))) {
                         hex += c;
                     }
                 }
                 f.mac = formatMac(hex.size() >= 12 ? hex.substr(hex.size() - 12) : hex);
                 f.model = d.get("sku", "").asString();
                 f.name = "Govee " + f.model;
                 f.protocol = "Govee LAN API";
                 f.kind = Kind::LightRGB;
                 f.extra["deviceId"] = dev;
                 found[f.ip] = f;
             },
             ctx.cancel, m_ports.group);
    std::vector<Found> out;
    for (auto& kv : found) {
        out.push_back(kv.second);
    }
    return out;
}

std::unique_ptr<Endpoint> GoveeDriver::open(DeviceRecord const& d) {
    Ports p = m_ports;
    if (d.extra.isMember("controlPort")) {
        p.control = static_cast<uint16_t>(d.extra["controlPort"].asUInt());
    }
    return std::make_unique<GoveeEndpoint>(d.ip, p);
}

}  // namespace sh
