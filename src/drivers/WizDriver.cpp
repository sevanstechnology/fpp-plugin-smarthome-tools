#include "WizDriver.h"

#include "../wiz/WizProtocol.h"
#include "../wiz/WizSocket.h"

namespace sh {

namespace {

class WizEndpoint : public Endpoint {
public:
    WizEndpoint(std::string ip, int kelvin, uint16_t port) : m_ip(std::move(ip)), m_kelvin(kelvin), m_port(port) {}

    bool apply(State const& s, std::atomic<bool> const& stop) override {
        return ok(wiz::request(m_ip, wiz::pilotFor(s, m_kelvin), std::chrono::milliseconds(250), 2, m_port, &stop));
    }
    bool white(int kelvin, int percent) override {
        if (percent <= 0) {
            return ok(wiz::request(m_ip, wiz::setPilotState(false), std::chrono::milliseconds(300), 3, m_port));
        }
        return ok(wiz::request(m_ip, wiz::setPilotWhite(kelvin, percent), std::chrono::milliseconds(300), 3, m_port));
    }
    bool level(int percent) override {
        if (percent <= 0) {
            return ok(wiz::request(m_ip, wiz::setPilotState(false), std::chrono::milliseconds(300), 3, m_port));
        }
        Json::Value v;
        v["method"] = "setPilot";
        v["params"]["state"] = true;
        v["params"]["dimming"] = std::max(10, std::min(100, percent));
        Json::StreamWriterBuilder b;
        b["indentation"] = "";
        return ok(wiz::request(m_ip, Json::writeString(b, v), std::chrono::milliseconds(300), 3, m_port));
    }
    bool scene(int id, int percent, int speed) override {
        return ok(wiz::request(m_ip, wiz::setPilotScene(id, percent, speed), std::chrono::milliseconds(300), 3, m_port));
    }
    Status query() override {
        Status st;
        std::string const reply = wiz::request(m_ip, wiz::getPilot(), std::chrono::milliseconds(300), 3, m_port);
        Json::Value v;
        Json::CharReaderBuilder b;
        std::unique_ptr<Json::CharReader> r(b.newCharReader());
        std::string errs;
        if (reply.empty() || !r->parse(reply.data(), reply.data() + reply.size(), &v, &errs) || !v["result"].isObject()) {
            st.detail = "no answer";
            return st;
        }
        Json::Value const& res = v["result"];
        st.online = true;
        if (res["state"].isBool()) {
            st.on = res["state"].asBool() ? 1 : 0;
        }
        if (res["dimming"].isInt()) {
            st.level = res["dimming"].asInt();
        }
        if (res["mac"].isString()) {
            st.mac = formatMac(res["mac"].asString());
        }
        if (res["rssi"].isInt()) {
            st.detail = "Wi-Fi " + std::to_string(res["rssi"].asInt()) + " dBm";
        }
        return st;
    }

private:
    static bool ok(std::string const& reply) {
        wiz::Reply const r = wiz::parseReply(reply);
        return r.parsed && r.success && !r.hasError;
    }
    std::string m_ip;
    int m_kelvin;
    uint16_t m_port;
};

}  // namespace

std::vector<Found> WizDriver::discover(DiscoverContext const& ctx) {
    wiz::DiscoverOptions o;
    o.duration = ctx.duration;
    o.broadcastTargets = ctx.broadcastTargets;
    o.sweep = ctx.sweep;
    o.port = m_port;
    std::vector<Found> out;
    for (auto const& f : wiz::discover(o)) {
        Found x;
        x.brand = "wiz";
        x.ip = f.ip;
        x.mac = formatMac(f.mac);
        x.model = f.moduleName;
        x.protocol = "WiZ UDP";
        wiz::DeviceClass const c = wiz::classify(f.moduleName);
        x.kind = c == wiz::DeviceClass::Socket ? Kind::Plug
                 : (c == wiz::DeviceClass::TunableWhite || c == wiz::DeviceClass::DimmableWhite || c == wiz::DeviceClass::Fan)
                     ? Kind::LightWhite
                     : Kind::LightRGB;
        // WiZ keeps names in its cloud only; give the user something to go on.
        x.name = std::string("WiZ ") + wiz::className(c) + " " + x.mac.substr(x.mac.size() >= 5 ? x.mac.size() - 5 : 0);
        x.note = "WiZ devices don't store their app name locally; rename it here";
        x.extra["module"] = f.moduleName;
        x.extra["firmware"] = f.fwVersion;
        x.extra["roomId"] = static_cast<Json::Int64>(f.roomId);
        out.push_back(x);
    }
    return out;
}

std::unique_ptr<Endpoint> WizDriver::open(DeviceRecord const& d) {
    uint16_t const port = static_cast<uint16_t>(d.extra.get("port", m_port).asUInt());
    return std::make_unique<WizEndpoint>(d.ip, d.kelvin, port);
}

}  // namespace sh
