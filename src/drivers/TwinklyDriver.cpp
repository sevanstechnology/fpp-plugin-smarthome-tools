#include "NewDrivers.h"

#include "../core/Klap.h"
#include "../sh/JsonUtil.h"
#include "../sh/Net.h"

#include <condition_variable>
#include <map>
#include <thread>

namespace sh {

namespace {

// One Twinkly: an HTTP session (login + verify gives a token for 4 hours)
// and, for sequences, a thread that sends real-time frames on UDP.
class TwinklyEndpoint : public Endpoint {
public:
    TwinklyEndpoint(std::string ip, TwinklyDriver::Ports p, int leds, bool rgbw)
        : m_ip(std::move(ip)), m_p(p), m_leds(leds), m_rgbw(rgbw) {
        m_thread = std::thread(&TwinklyEndpoint::run, this);
    }
    ~TwinklyEndpoint() override {
        {
            std::lock_guard<std::mutex> l(m_m);
            m_stop = true;
        }
        m_cv.notify_all();
        m_thread.join();
    }

    bool streams() const override { return true; }

    // Frame thread: copy and wake the sender; never waits on the network.
    // Black frames before anything was lit (FPP idling) are only remembered,
    // so a Twinkly isn't taken over and blacked out when FPP starts.
    void frame(uint8_t const* rgb, size_t channels) override {
        std::unique_lock<std::mutex> l(m_m, std::try_to_lock);
        if (!l.owns_lock()) {
            return;  // the sender is copying; the next frame will do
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
        switch (s.kind) {
        case State::Kind::Off: return mode("off");
        case State::Kind::On: return mode("movie");
        case State::Kind::RGB:
        case State::Kind::White: {
            Json::Value c;
            c["red"] = s.kind == State::Kind::RGB ? s.a : s.a;
            c["green"] = s.kind == State::Kind::RGB ? s.b : s.a;
            c["blue"] = s.kind == State::Kind::RGB ? s.c : s.a;
            return post("/xled/v1/led/color", writeJson(c)) && mode("color");
        }
        }
        return false;
    }
    Status query() override {
        Status st;
        HttpResult r = get("/xled/v1/led/mode");
        Json::Value const v = parseJson(r.body);
        if (r.status == 200 && v.isMember("mode")) {
            st.online = true;
            st.on = v["mode"].asString() == "off" ? 0 : 1;
            st.detail = "mode " + v["mode"].asString();
        } else {
            st.detail = "no answer";
        }
        return st;
    }

private:
    bool login() {
        std::string const challenge = tplink::klap::base64(tplink::klap::randomBytes(32));
        Json::Value b;
        b["challenge"] = challenge;
        HttpResult r = httpRequest("POST", m_ip, m_p.http, "/xled/v1/login", writeJson(b));
        Json::Value const v = parseJson(r.body);
        if (r.status != 200 || !v.isMember("authentication_token")) {
            return false;
        }
        std::string const token = v["authentication_token"].asString();
        Json::Value vb;
        vb["challenge-response"] = v.get("challenge-response", "").asString();
        HttpResult r2 = httpRequest("POST", m_ip, m_p.http, "/xled/v1/verify", writeJson(vb), "application/json",
                                    { "X-Auth-Token: " + token });
        if (r2.status != 200) {
            return false;
        }
        m_token = token;
        std::string raw;
        tplink::klap::base64Decode(token, raw);
        m_tokenRaw = raw;
        m_tokenUntil = std::chrono::steady_clock::now() +
                       std::chrono::seconds(std::max(60, v.get("authentication_token_expires_in", 14400).asInt() - 60));
        return true;
    }
    bool ensureLogin() {
        if (!m_token.empty() && std::chrono::steady_clock::now() < m_tokenUntil) {
            return true;
        }
        m_token.clear();
        return login();
    }
    HttpResult authed(std::string const& method, std::string const& path, std::string const& body) {
        std::lock_guard<std::mutex> l(m_http);
        if (!ensureLogin()) {
            return HttpResult{};
        }
        HttpResult r = httpRequest(method, m_ip, m_p.http, path, body, "application/json", { "X-Auth-Token: " + m_token });
        if (r.status == 401) {
            m_token.clear();
            if (ensureLogin()) {
                r = httpRequest(method, m_ip, m_p.http, path, body, "application/json", { "X-Auth-Token: " + m_token });
            }
        }
        return r;
    }
    HttpResult get(std::string const& path) { return authed("GET", path, ""); }
    bool post(std::string const& path, std::string const& body) {
        HttpResult r = authed("POST", path, body);
        return r.status == 200 && parseJson(r.body).get("code", 0).asInt() == 1000;
    }
    bool mode(std::string const& m) {
        Json::Value b;
        b["mode"] = m;
        return post("/xled/v1/led/mode", writeJson(b));
    }

    // Sends real-time frames: protocol v3, 900-byte fragments.
    void run() {
        std::vector<uint8_t> frame;
        auto lastSend = std::chrono::steady_clock::now() - std::chrono::seconds(10);
        bool inRealtime = false;
        while (true) {
            {
                std::unique_lock<std::mutex> l(m_m);
                m_cv.wait_for(l, std::chrono::seconds(1), [this] { return m_stop || m_dirty; });
                if (m_stop) {
                    return;
                }
                // Hold real-time mode (a frame a second) while the show lights
                // it, or for 5 s after the last change. Once it has been black
                // and still that long, let go so the Twinkly goes back to its
                // own effect.
                bool const hold = m_lit || std::chrono::steady_clock::now() - m_lastChange < std::chrono::seconds(5);
                if (!m_dirty && !hold) {
                    inRealtime = false;
                    continue;
                }
                if (!m_dirty && (frame.empty() || std::chrono::steady_clock::now() - lastSend < std::chrono::seconds(1))) {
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
            if (!inRealtime || std::chrono::steady_clock::now() >= m_tokenUntil) {
                inRealtime = mode("rt");
                if (!inRealtime) {
                    std::this_thread::sleep_for(std::chrono::seconds(2));
                    continue;
                }
            }
            std::string token;
            {
                std::lock_guard<std::mutex> l(m_http);
                token = m_tokenRaw;
            }
            if (token.size() != 8) {
                inRealtime = false;
                continue;
            }
            std::string data;
            int const leds = std::min<int>(m_leds > 0 ? m_leds : static_cast<int>(frame.size() / 3),
                                           static_cast<int>(frame.size() / 3));
            for (int i = 0; i < leds; ++i) {
                if (m_rgbw) {
                    data += '\0';  // white channel first, unused
                }
                data += static_cast<char>(frame[i * 3]);
                data += static_cast<char>(frame[i * 3 + 1]);
                data += static_cast<char>(frame[i * 3 + 2]);
            }
            for (size_t off = 0, frag = 0; off < data.size(); off += 900, ++frag) {
                std::string pkt;
                pkt += '\x03';
                pkt += token;
                pkt += std::string(2, '\0');
                pkt += static_cast<char>(frag);
                pkt += data.substr(off, 900);
                udpSend(m_ip, m_p.realtime, pkt);
            }
            lastSend = std::chrono::steady_clock::now();
        }
    }

    std::string m_ip;
    TwinklyDriver::Ports m_p;
    int m_leds;
    bool m_rgbw;

    std::mutex m_http;
    std::string m_token, m_tokenRaw;
    std::chrono::steady_clock::time_point m_tokenUntil{};

    std::mutex m_m;
    std::condition_variable m_cv;
    std::vector<uint8_t> m_frame;
    bool m_dirty = false;
    bool m_lit = false;
    std::chrono::steady_clock::time_point m_lastChange{};
    bool m_stop = false;
    std::thread m_thread;
};

}  // namespace

std::vector<Found> TwinklyDriver::discover(DiscoverContext const& ctx) {
    if (ctx.progress) {
        ctx.progress("Asking for Twinkly lights");
    }
    std::vector<std::string> targets = ctx.broadcastTargets;
    targets.insert(targets.end(), ctx.sweep.begin(), ctx.sweep.end());
    std::map<std::string, std::string> names;
    udpSweep(targets, { { m_ports.discovery, std::string("\x01" "discover") } }, ctx.duration, 3, 0,
             [&](std::string const& ip, uint16_t, std::string const& pkt, SendTo const&) {
                 // 4 bytes of IP (reversed), "OK", then the device name.
                 if (pkt.size() > 6 && pkt.compare(4, 2, "OK") == 0) {
                     std::string name = pkt.substr(6);
                     names[ip] = name.substr(0, name.find('\0'));
                 }
             },
             ctx.cancel);
    std::vector<Found> out;
    for (auto const& kv : names) {
        Found f;
        f.brand = "twinkly";
        f.ip = kv.first;
        f.name = kv.second;
        f.kind = Kind::Pixels;
        f.protocol = "Twinkly real-time";
        HttpResult r = httpRequest("GET", kv.first, m_ports.http, "/xled/v1/gestalt");
        Json::Value const g = parseJson(r.body);
        if (g.isObject()) {
            f.pixelCount = g.get("number_of_led", 0).asInt();
            f.mac = formatMac(g.get("mac", "").asString());
            f.model = g.get("product_code", "").asString();
            if (g.isMember("device_name")) {
                f.name = g["device_name"].asString();
            }
            f.extra["ledProfile"] = g.get("led_profile", "RGB").asString();
        } else {
            f.note = "Couldn't read its LED count";
        }
        out.push_back(f);
    }
    return out;
}

std::unique_ptr<Endpoint> TwinklyDriver::open(DeviceRecord const& d) {
    Ports p = m_ports;
    if (d.extra.isMember("httpPort")) {
        p.http = static_cast<uint16_t>(d.extra["httpPort"].asUInt());
    }
    if (d.extra.isMember("realtimePort")) {
        p.realtime = static_cast<uint16_t>(d.extra["realtimePort"].asUInt());
    }
    return std::make_unique<TwinklyEndpoint>(d.ip, p, d.pixelCount, d.extra.get("ledProfile", "RGB").asString() == "RGBW");
}

}  // namespace sh
