#include "NewDrivers.h"

#include "../sh/Net.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <random>

namespace sh {

namespace {

constexpr uint16_t kGetService = 2, kStateService = 3, kAck = 45, kGetLight = 101, kSetColor = 102,
                   kLightState = 107, kSetLightPower = 117;

void le16(std::string& s, uint16_t v) {
    s += static_cast<char>(v & 0xFF);
    s += static_cast<char>(v >> 8);
}
void le32(std::string& s, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        s += static_cast<char>((v >> (8 * i)) & 0xFF);
    }
}
uint16_t rd16(std::string const& s, size_t at) {
    return static_cast<uint16_t>(static_cast<unsigned char>(s[at]) | (static_cast<unsigned char>(s[at + 1]) << 8));
}

std::string macFromTarget(std::string const& pkt) {
    char buf[18];
    auto b = [&](int i) { return static_cast<unsigned char>(pkt[8 + i]); };
    std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", b(0), b(1), b(2), b(3), b(4), b(5));
    return buf;
}

uint8_t nextSeq() {
    static std::atomic<uint8_t> s{ 0 };
    return ++s;
}

class LifxEndpoint : public Endpoint {
public:
    LifxEndpoint(std::string ip, uint16_t port) : m_ip(std::move(ip)), m_port(port) {}

    bool apply(State const& s, std::atomic<bool> const& stop) override {
        switch (s.kind) {
        case State::Kind::Off: return power(false, stop);
        case State::Kind::On: return power(true, stop);
        case State::Kind::RGB: {
            uint16_t h, sat, v;
            LifxDriver::rgbToHsbk(s.a, s.b, s.c, h, sat, v);
            return color(h, sat, v, 3500, stop) && power(true, stop);
        }
        case State::Kind::White:
            return color(0, 0, static_cast<uint16_t>(s.a * 65535 / 255), 3500, stop) && power(true, stop);
        }
        return false;
    }
    bool white(int kelvin, int percent) override {
        std::atomic<bool> stop{ false };
        if (percent <= 0) {
            return power(false, stop);
        }
        return color(0, 0, static_cast<uint16_t>(std::min(100, percent) * 65535 / 100),
                     static_cast<uint16_t>(std::clamp(kelvin, 1500, 9000)), stop) &&
               power(true, stop);
    }
    Status query() override {
        Status st;
        uint8_t const seq = nextSeq();
        std::string const reply = udpRequest(m_ip, m_port, LifxDriver::packet(kGetLight, "", 0, true, false, true, seq),
                                             std::chrono::milliseconds(300), 3);
        if (reply.size() >= 36 + 52 && rd16(reply, 32) == kLightState) {
            st.online = true;
            st.level = rd16(reply, 36 + 4) * 100 / 65535;
            st.on = rd16(reply, 36 + 10) > 0 ? 1 : 0;
            st.mac = macFromTarget(reply);
        } else {
            st.detail = "no answer";
        }
        return st;
    }

private:
    bool acked(std::string const& pkt, uint8_t seq, std::atomic<bool> const& stop) {
        std::string const reply = udpRequest(m_ip, m_port, pkt, std::chrono::milliseconds(250), 3, &stop);
        return reply.size() >= 36 && rd16(reply, 32) == kAck && static_cast<uint8_t>(reply[23]) == seq;
    }
    bool power(bool on, std::atomic<bool> const& stop) {
        std::string p;
        le16(p, on ? 65535 : 0);
        le32(p, 0);
        uint8_t const seq = nextSeq();
        return acked(LifxDriver::packet(kSetLightPower, p, 0, true, true, false, seq), seq, stop);
    }
    bool color(uint16_t h, uint16_t s, uint16_t v, uint16_t k, std::atomic<bool> const& stop) {
        std::string p(1, '\0');
        le16(p, h);
        le16(p, s);
        le16(p, v);
        le16(p, k);
        le32(p, 0);  // no fade: sequences time it
        uint8_t const seq = nextSeq();
        return acked(LifxDriver::packet(kSetColor, p, 0, true, true, false, seq), seq, stop);
    }
    std::string m_ip;
    uint16_t m_port;
};

}  // namespace

std::string LifxDriver::packet(uint16_t type, std::string const& payload, uint64_t target, bool tagged, bool ack,
                               bool res, uint8_t seq, uint32_t source) {
    std::string p;
    le16(p, static_cast<uint16_t>(36 + payload.size()));
    le16(p, static_cast<uint16_t>(1024 | (1 << 12) | (tagged ? (1 << 13) : 0)));
    le32(p, source);
    for (int i = 0; i < 8; ++i) {
        p += static_cast<char>((target >> (8 * i)) & 0xFF);
    }
    p += std::string(6, '\0');
    p += static_cast<char>((res ? 1 : 0) | (ack ? 2 : 0));
    p += static_cast<char>(seq);
    p += std::string(8, '\0');
    le16(p, type);
    le16(p, 0);
    return p + payload;
}

void LifxDriver::rgbToHsbk(uint8_t r, uint8_t g, uint8_t b, uint16_t& h, uint16_t& s, uint16_t& v) {
    double const R = r / 255.0, G = g / 255.0, B = b / 255.0;
    double const mx = std::max({ R, G, B }), mn = std::min({ R, G, B }), d = mx - mn;
    double hue = 0;
    if (d > 0) {
        if (mx == R) {
            hue = std::fmod((G - B) / d, 6.0);
        } else if (mx == G) {
            hue = (B - R) / d + 2;
        } else {
            hue = (R - G) / d + 4;
        }
        hue *= 60;
        if (hue < 0) {
            hue += 360;
        }
    }
    h = static_cast<uint16_t>(std::lround(hue / 360.0 * 65535) % 65536);
    s = static_cast<uint16_t>(std::lround(mx == 0 ? 0 : d / mx * 65535));
    v = static_cast<uint16_t>(std::lround(mx * 65535));
}

std::vector<Found> LifxDriver::discover(DiscoverContext const& ctx) {
    if (ctx.progress) {
        ctx.progress("Asking for LIFX lights");
    }
    std::vector<std::string> targets = ctx.broadcastTargets;
    targets.insert(targets.end(), ctx.sweep.begin(), ctx.sweep.end());
    std::map<std::string, Found> found;
    udpSweep(targets, { { m_port, packet(kGetService, "", 0, true, false, true, 1) } }, ctx.duration, 3, 0,
             [&](std::string const& ip, uint16_t, std::string const& pkt, SendTo const& sendTo) {
                 if (pkt.size() < 36) {
                     return;
                 }
                 uint16_t const type = rd16(pkt, 32);
                 if (type == kStateService) {
                     if (!found.count(ip)) {
                         Found f;
                         f.brand = "lifx";
                         f.ip = ip;
                         f.mac = macFromTarget(pkt);
                         f.kind = Kind::LightRGB;
                         f.protocol = "LIFX LAN";
                         f.name = "LIFX " + f.mac.substr(9);
                         found[ip] = f;
                         sendTo(ip, m_port, packet(kGetLight, "", 0, true, false, true, 2));
                     }
                 } else if (type == kLightState && pkt.size() >= 36 + 52) {
                     auto it = found.find(ip);
                     if (it != found.end()) {
                         std::string label = pkt.substr(36 + 12, 32);
                         label = label.substr(0, label.find('\0'));
                         if (!label.empty()) {
                             it->second.name = label;
                         }
                     }
                 }
             },
             ctx.cancel);
    std::vector<Found> out;
    for (auto& kv : found) {
        out.push_back(kv.second);
    }
    return out;
}

std::unique_ptr<Endpoint> LifxDriver::open(DeviceRecord const& d) {
    return std::make_unique<LifxEndpoint>(d.ip, static_cast<uint16_t>(d.extra.get("port", m_port).asUInt()));
}

}  // namespace sh
