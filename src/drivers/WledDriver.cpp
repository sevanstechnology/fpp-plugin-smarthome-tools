// WLED: ESP8266/ESP32 pixel controllers running WLED (kno.wled.ge).
//
// Found by mDNS (_wled._tcp), by FPP's own avahi cache, and by asking each
// address of the scan for /json/info. Controlled through the JSON API
// (/json/state); shows drive it per pixel over DDP (UDP 4048), which WLED
// treats as a live feed: when the feed stops, WLED goes back to whatever it
// was showing (its preset or effect) after its own timeout (2.5 s by default).

#include "NewDrivers.h"

#include "../sh/JsonUtil.h"
#include "../sh/Net.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace sh {

namespace {

using std::chrono::milliseconds;

// A PTR question for _wled._tcp.local asking for a unicast answer (QU bit);
// sent from an ephemeral port, responders answer to that port directly.
std::string mdnsQuery() {
    std::string q("\0\0\0\0\0\x01\0\0\0\0\0\0", 12);
    q += "\x05_wled\x04_tcp\x05local";
    q += '\0';
    q += std::string("\0\x0c\x80\x01", 4);
    return q;
}

// Kelvin to RGB, for "SmartHome White" on RGB strips (Tanner Helland's fit).
void kelvinToRgb(int kelvin, uint8_t& r, uint8_t& g, uint8_t& b) {
    double const t = std::clamp(kelvin, 1000, 40000) / 100.0;
    double rr, gg, bb;
    if (t <= 66) {
        rr = 255;
        gg = 99.4708025861 * std::log(t) - 161.1195681661;
        bb = t <= 19 ? 0 : 138.5177312231 * std::log(t - 10) - 305.0447927307;
    } else {
        rr = 329.698727446 * std::pow(t - 60, -0.1332047592);
        gg = 288.1221695283 * std::pow(t - 60, -0.0755148492);
        bb = 255;
    }
    r = static_cast<uint8_t>(std::clamp(rr, 0.0, 255.0));
    g = static_cast<uint8_t>(std::clamp(gg, 0.0, 255.0));
    b = static_cast<uint8_t>(std::clamp(bb, 0.0, 255.0));
}

class WledEndpoint : public Endpoint {
public:
    WledEndpoint(std::string ip, WledDriver::Ports p, int leds, bool rgbw, bool stream)
        : m_ip(std::move(ip)), m_p(p), m_leds(leds), m_rgbw(rgbw), m_stream(stream) {
        if (m_stream) {
            m_thread = std::thread(&WledEndpoint::run, this);
        }
    }
    ~WledEndpoint() override {
        if (m_thread.joinable()) {
            {
                std::lock_guard<std::mutex> l(m_m);
                m_stop = true;
            }
            m_cv.notify_all();
            m_thread.join();
        }
    }

    bool streams() const override { return m_stream; }

    // Frame thread: copy and wake the sender; never waits on the network.
    // Black frames before anything was lit (FPP idling) are only remembered,
    // so starting FPP doesn't take a WLED over and black it out.
    void frame(uint8_t const* rgb, size_t channels) override {
        std::unique_lock<std::mutex> l(m_m, std::try_to_lock);
        if (!l.owns_lock()) {
            return;
        }
        if (m_frame.size() != channels || std::memcmp(m_frame.data(), rgb, channels) != 0) {
            bool lit = false;
            for (size_t i = 0; i < channels && !lit; ++i) {
                lit = rgb[i] != 0;
            }
            bool const first = m_frame.empty();
            m_frame.assign(rgb, rgb + channels);
            m_lit = lit;
            if (first && !lit) {
                return;
            }
            m_lastChange = std::chrono::steady_clock::now();
            m_dirty = true;
            l.unlock();
            m_cv.notify_one();
        }
    }

    bool apply(State const& s, std::atomic<bool> const&) override {
        Json::Value b;
        switch (s.kind) {
        case State::Kind::Off: b["on"] = false; break;
        case State::Kind::On: b["on"] = true; break;
        case State::Kind::RGB: {
            // Full colour at the brightness of its brightest part.
            uint8_t const top = std::max(s.a, std::max(s.b, s.c));
            b["on"] = true;
            b["bri"] = top;
            b["seg"] = solid(s.a * 255 / top, s.b * 255 / top, s.c * 255 / top);
            break;
        }
        case State::Kind::White:
            b["on"] = true;
            b["bri"] = s.a;
            b["seg"] = solid(255, 255, 255, true);
            break;
        }
        return post(b);
    }
    bool white(int kelvin, int percent) override {
        Json::Value b;
        if (percent <= 0) {
            b["on"] = false;
            return post(b);
        }
        b["on"] = true;
        b["bri"] = std::clamp(percent * 255 / 100, 1, 255);
        if (kelvin <= 0 || m_rgbw) {
            b["seg"] = solid(255, 255, 255, true);
        } else {
            uint8_t r, g, bl;
            kelvinToRgb(kelvin, r, g, bl);
            b["seg"] = solid(r, g, bl);
        }
        return post(b);
    }
    bool level(int percent) override {
        Json::Value b;
        b["on"] = percent > 0;
        if (percent > 0) {
            b["bri"] = std::clamp(percent * 255 / 100, 1, 255);
        }
        return post(b);
    }
    // WLED presets by number (1-250).
    bool scene(int id, int percent, int) override {
        if (id < 1 || id > 250) {
            return false;
        }
        Json::Value b;
        b["on"] = true;
        b["ps"] = id;
        if (percent > 0 && percent < 100) {
            b["bri"] = std::clamp(percent * 255 / 100, 1, 255);
        }
        return post(b);
    }
    Json::Value presets() override {
        Json::Value out(Json::arrayValue);
        HttpResult r = httpRequest("GET", m_ip, m_p.http, "/presets.json", "", "application/json", {}, milliseconds(2500));
        Json::Value const v = parseJson(r.body);
        if (r.status != 200 || !v.isObject()) {
            return Json::Value(Json::nullValue);
        }
        std::map<int, std::string> byId;
        for (auto const& k : v.getMemberNames()) {
            int const id = std::atoi(k.c_str());
            if (id < 1 || id > 250 || !v[k].isObject()) {
                continue;
            }
            std::string n = v[k].get("n", "").asString();
            byId[id] = n.empty() ? "Preset " + std::to_string(id) : n;
        }
        for (auto const& kv : byId) {
            Json::Value p;
            p["id"] = kv.first;
            p["name"] = kv.second;
            out.append(p);
        }
        return out;
    }
    Status query() override {
        Status st;
        HttpResult r = httpRequest("GET", m_ip, m_p.http, "/json/si");
        Json::Value v = parseJson(r.body);
        Json::Value state = v["state"], info = v["info"];
        if (r.status != 200 || !state.isObject()) {
            // Older WLED without /json/si.
            r = httpRequest("GET", m_ip, m_p.http, "/json/state");
            state = parseJson(r.body);
            info = Json::Value();
        }
        if (r.status == 200 && state.isObject() && state.isMember("on")) {
            st.online = true;
            st.on = state["on"].asBool() ? 1 : 0;
            st.level = state.get("bri", 0).asInt() * 100 / 255;
            if (info.isObject() && info.get("live", false).asBool()) {
                st.detail = "showing a live feed";
            } else if (state.get("ps", -1).asInt() > 0) {
                st.preset = state["ps"].asInt();
                st.detail = "preset " + std::to_string(st.preset);
            }
            if (info.isObject()) {
                st.mac = formatMac(info.get("mac", "").asString());
            }
        } else {
            st.detail = "no answer";
        }
        return st;
    }

private:
    // Every selected segment: a solid colour (effect 0).
    Json::Value solid(int r, int g, int b, bool white = false) const {
        Json::Value c(Json::arrayValue);
        if (white && m_rgbw) {
            c.append(0);
            c.append(0);
            c.append(0);
            c.append(255);
        } else {
            c.append(r);
            c.append(g);
            c.append(b);
        }
        Json::Value cols(Json::arrayValue);
        cols.append(c);
        Json::Value seg;
        seg["col"] = cols;
        seg["fx"] = 0;
        return seg;
    }
    bool post(Json::Value const& b) {
        HttpResult r = httpRequest("POST", m_ip, m_p.http, "/json/state", writeJson(b), "application/json", {}, milliseconds(1500));
        return r.status == 200 && parseJson(r.body).get("success", true).asBool();
    }

    // DDP: 10-byte header, at most 480 RGB pixels a packet, push on the last.
    void sendDdp(std::vector<uint8_t> const& px) {
        size_t const maxData = 1440;
        for (size_t off = 0; off < px.size(); off += maxData) {
            size_t const len = std::min(maxData, px.size() - off);
            bool const last = off + len >= px.size();
            std::string pkt(10, '\0');
            pkt[0] = static_cast<char>(0x40 | (last ? 0x01 : 0x00));
            pkt[1] = static_cast<char>(m_seq);
            pkt[2] = 0x0B;  // RGB, 8 bits a channel
            pkt[3] = 0x01;  // display
            pkt[4] = static_cast<char>((off >> 24) & 0xFF);
            pkt[5] = static_cast<char>((off >> 16) & 0xFF);
            pkt[6] = static_cast<char>((off >> 8) & 0xFF);
            pkt[7] = static_cast<char>(off & 0xFF);
            pkt[8] = static_cast<char>((len >> 8) & 0xFF);
            pkt[9] = static_cast<char>(len & 0xFF);
            pkt.append(reinterpret_cast<char const*>(px.data() + off), len);
            udpSend(m_ip, m_p.ddp, pkt);
        }
        m_seq = m_seq >= 15 ? 1 : m_seq + 1;
    }

    // Sends frames as they change, and once a second while the show holds
    // the WLED (lit, or less than 5 s since the last change). Once it has been
    // black and still that long, it stops, and WLED returns to its own look.
    void run() {
        std::vector<uint8_t> frame, px;
        auto lastSend = std::chrono::steady_clock::now() - std::chrono::seconds(10);
        while (true) {
            {
                std::unique_lock<std::mutex> l(m_m);
                m_cv.wait_for(l, std::chrono::milliseconds(500), [this] { return m_stop || m_dirty; });
                if (m_stop) {
                    return;
                }
                bool const hold = m_lit || std::chrono::steady_clock::now() - m_lastChange < std::chrono::seconds(5);
                if (!m_dirty && (!hold || frame.empty() || std::chrono::steady_clock::now() - lastSend < std::chrono::seconds(1))) {
                    continue;
                }
                if (m_dirty) {
                    frame = m_frame;
                    m_dirty = false;
                }
            }
            if (frame.empty()) {
                continue;
            }
            if (frame.size() == 3 && m_leds > 1) {
                // One colour for the whole strip (kind light-rgb).
                px.resize(static_cast<size_t>(m_leds) * 3);
                for (int i = 0; i < m_leds; ++i) {
                    std::memcpy(px.data() + i * 3, frame.data(), 3);
                }
                sendDdp(px);
            } else {
                sendDdp(frame);
            }
            lastSend = std::chrono::steady_clock::now();
        }
    }

    std::string m_ip;
    WledDriver::Ports m_p;
    int m_leds;
    bool m_rgbw;
    bool m_stream;
    uint8_t m_seq = 1;

    std::mutex m_m;
    std::condition_variable m_cv;
    std::vector<uint8_t> m_frame;
    bool m_dirty = false;
    bool m_lit = false;
    std::chrono::steady_clock::time_point m_lastChange{};
    bool m_stop = false;
    std::thread m_thread;
};

// "=;eth0;IPv4;WLED-Porch;_wled._tcp;local;wled-porch.local;10.0.0.5;80;..."
std::vector<std::string> avahiWled(std::atomic<bool> const* cancel) {
    std::vector<std::string> out;
    FILE* p = ::popen("timeout 4 avahi-browse -rpt _wled._tcp 2>/dev/null", "r");
    if (!p) {
        return out;
    }
    char line[1024];
    while (std::fgets(line, sizeof(line), p)) {
        if (cancel && cancel->load()) {
            break;
        }
        if (line[0] != '=') {
            continue;
        }
        std::vector<std::string> f;
        std::string cur;
        for (char const* c = line; *c && *c != '\n'; ++c) {
            if (*c == ';') {
                f.push_back(cur);
                cur.clear();
            } else {
                cur += *c;
            }
        }
        f.push_back(cur);
        // This box itself shows up as 127.0.0.1 (FPP also answers as WLED).
        if (f.size() > 7 && f[2] == "IPv4" && isIPv4(f[7]) && f[7].rfind("127.", 0) != 0) {
            out.push_back(f[7]);
        }
    }
    ::pclose(p);
    return out;
}

}  // namespace

Found WledDriver::foundFromInfo(std::string const& ip, Json::Value const& info) {
    Found f;
    f.brand = "wled";
    f.ip = ip;
    f.kind = Kind::Pixels;
    f.name = info.get("name", "WLED").asString();
    f.mac = formatMac(info.get("mac", "").asString());
    std::string const ver = info.get("ver", "").asString();
    std::string const arch = info.get("arch", "").asString();
    f.model = "WLED" + (ver.empty() ? std::string() : " " + ver) + (arch.empty() ? std::string() : " (" + arch + ")");
    f.protocol = "WLED (JSON + DDP)";
    Json::Value const leds = info["leds"];
    f.pixelCount = leds.get("count", 0).asInt();
    bool const rgbw = leds.get("rgbw", false).asBool();
    f.extra["rgbw"] = rgbw;
    f.extra["ver"] = ver;
    std::vector<std::string> notes;
    if (leds["matrix"].isObject()) {
        notes.push_back("2D matrix " + std::to_string(leds["matrix"].get("w", 0).asInt()) + "x" +
                        std::to_string(leds["matrix"].get("h", 0).asInt()) + ", exported as a line of " +
                        std::to_string(f.pixelCount) + " pixels");
    }
    if (info.get("live", false).asBool()) {
        notes.push_back("Showing a live feed right now (another controller is driving it)");
    }
    if (f.pixelCount <= 0) {
        notes.push_back("Reported no LEDs; set its LED count in WLED first");
    }
    for (auto const& n : notes) {
        f.note += (f.note.empty() ? "" : "; ") + n;
    }
    return f;
}

std::vector<Found> WledDriver::discover(DiscoverContext const& ctx) {
    std::set<std::string> candidates;
    std::mutex m;
    // mDNS and the avahi cache name the WLEDs this box can hear.
    if (ctx.progress) {
        ctx.progress("Asking for WLED controllers (mDNS)");
    }
    std::vector<std::string> mdnsTargets;
    if (!m_ports.mdnsGroup.empty()) {
        mdnsTargets.push_back(m_ports.mdnsGroup);
    } else {
        mdnsTargets = ctx.broadcastTargets;
    }
    std::thread avahi;
    if (m_ports.avahi) {
        avahi = std::thread([&]() {
            auto ips = avahiWled(ctx.cancel);
            std::lock_guard<std::mutex> l(m);
            candidates.insert(ips.begin(), ips.end());
        });
    }
    if (!mdnsTargets.empty()) {
        udpSweep(mdnsTargets, { { m_ports.mdns, mdnsQuery() } }, std::min(ctx.duration, milliseconds(2000)), 2, 0,
                 [&](std::string const& from, uint16_t, std::string const& reply, SendTo const&) {
                     if (reply.size() > 12 && (static_cast<uint8_t>(reply[2]) & 0x80) &&
                         reply.find("_wled") != std::string::npos) {
                         std::lock_guard<std::mutex> l(m);
                         candidates.insert(from);
                     }
                 },
                 ctx.cancel, m_ports.mdnsGroup);
    }
    if (avahi.joinable()) {
        avahi.join();
    }
    // Every address of the scan (or this box's networks) is asked directly,
    // which also finds WLEDs on other subnets, where mDNS doesn't reach.
    std::vector<std::string> hosts = ctx.sweep.empty() ? localSweepHosts() : ctx.sweep;
    {
        std::set<std::string> all(hosts.begin(), hosts.end());
        for (auto const& c : candidates) {
            if (!all.count(c)) {
                hosts.push_back(c);
            }
        }
    }
    if (ctx.progress) {
        ctx.progress("Asking each address for WLED");
    }
    std::vector<Found> out;
    forEachParallel(hosts, 32, [&](std::string const& ip) {
        bool const known = [&] {
            std::lock_guard<std::mutex> l(m);
            return candidates.count(ip) > 0;
        }();
        HttpResult r = httpRequest("GET", ip, m_ports.http, "/json/info", "", "application/json", {},
                                   milliseconds(known ? 2500 : 700));
        Json::Value const info = parseJson(r.body);
        // FPP (and other players) answer /json/info too, as "brand":"FPP";
        // only very old WLED leaves "brand" out.
        if (r.status != 200 || !info.isObject() || !info["leds"].isObject() ||
            (info.isMember("brand") ? info["brand"].asString() != "WLED" : !info.isMember("ver"))) {
            return;
        }
        Found f = foundFromInfo(ip, info);
        std::lock_guard<std::mutex> l(m);
        out.push_back(f);
    }, ctx.cancel);
    return out;
}

std::unique_ptr<Endpoint> WledDriver::open(DeviceRecord const& d) {
    Ports p = m_ports;
    if (d.extra.isMember("httpPort")) {
        p.http = static_cast<uint16_t>(d.extra["httpPort"].asUInt());
    }
    if (d.extra.isMember("ddpPort")) {
        p.ddp = static_cast<uint16_t>(d.extra["ddpPort"].asUInt());
    }
    // Shows drive it over DDP: per pixel, or one colour for the whole strip.
    bool const stream = d.owner == Owner::Sequence && (d.kind == Kind::Pixels || d.kind == Kind::LightRGB);
    return std::make_unique<WledEndpoint>(d.ip, p, d.pixelCount, d.extra.get("rgbw", false).asBool(), stream);
}

}  // namespace sh
