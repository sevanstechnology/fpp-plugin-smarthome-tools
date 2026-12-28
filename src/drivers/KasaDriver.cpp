#include "KasaDriver.h"

#include "../GoveeLight.h"
#include "../KasaKLAPLight.h"
#include "../KasaKLAPSwitch.h"
#include "../TPLinkLight.h"
#include "../TPLinkSwitch.h"
#include "../TasmotaLight.h"
#include "../TasmotaSwitch.h"
#include "../core/Klap.h"
#include "../sh/Net.h"

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <random>

namespace sh {

namespace {

Json::Value parseJson(std::string const& text) {
    Json::Value v;
    Json::CharReaderBuilder b;
    std::unique_ptr<Json::CharReader> r(b.newCharReader());
    std::string errs;
    if (!r->parse(text.data(), text.data() + text.size(), &v, &errs)) {
        return Json::Value();
    }
    return v;
}

uint32_t crc32(std::string const& data) {
    static uint32_t table[256];
    static std::once_flag once;
    std::call_once(once, [] {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            table[i] = c;
        }
    });
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char ch : data) {
        c = table[(c ^ ch) & 0xFF] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

void put16(std::string& s, size_t at, uint16_t v) {
    s[at] = static_cast<char>(v >> 8);
    s[at + 1] = static_cast<char>(v & 0xFF);
}
void put32(std::string& s, size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        s[at + i] = static_cast<char>((v >> (24 - 8 * i)) & 0xFF);
    }
}

std::string publicKeyPem() {
    EVP_PKEY* key = EVP_RSA_gen(2048);
    if (!key) {
        return "";
    }
    BIO* bio = BIO_new(BIO_s_mem());
    std::string pem;
    if (bio && PEM_write_bio_PUBKEY(bio, key) == 1) {
        char* data = nullptr;
        long const len = BIO_get_mem_data(bio, &data);
        pem.assign(data, static_cast<size_t>(len));
    }
    BIO_free(bio);
    EVP_PKEY_free(key);
    return pem;
}

std::string b64decode(std::string const& s) {
    std::string out;
    return tplink::klap::base64Decode(s, out) ? out : std::string();
}

bool hasWord(std::string const& s, char const* w) { return s.find(w) != std::string::npos; }

}  // namespace

std::string KasaDriver::xorEncrypt(std::string const& plain) {
    std::string out;
    unsigned char key = 171;
    for (unsigned char c : plain) {
        key = key ^ c;
        out += static_cast<char>(key);
    }
    return out;
}

std::string KasaDriver::xorDecrypt(std::string const& cipher) {
    std::string out;
    unsigned char key = 171;
    for (unsigned char c : cipher) {
        out += static_cast<char>(key ^ c);
        key = c;
    }
    return out;
}

std::string KasaDriver::tdpProbe() {
    // The key takes a moment to make on a Pi, so one per process is enough.
    static std::string probe;
    static std::once_flag once;
    std::call_once(once, [] {
        std::string const pem = publicKeyPem();
        if (pem.empty()) {
            // Older firmware answers the bare probe.
            static unsigned char const bare[] = { 0x02, 0x00, 0x00, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0x46, 0x3c, 0xb5, 0xd3 };
            probe.assign(reinterpret_cast<char const*>(bare), sizeof(bare));
            return;
        }
        Json::Value body;
        body["params"]["rsa_key"] = pem;
        Json::StreamWriterBuilder b;
        b["indentation"] = "";
        std::string const json = Json::writeString(b, body);
        std::string pkt(16, '\0');
        pkt[0] = 2;  // version
        pkt[1] = 0;  // message type
        put16(pkt, 2, 1);  // op code
        put16(pkt, 4, static_cast<uint16_t>(json.size()));
        pkt[6] = 17;  // flags
        pkt[7] = 0;
        std::random_device rd;
        put32(pkt, 8, rd() & 0x7fffffff);
        put32(pkt, 12, 0x5A6B7C8D);
        pkt += json;
        put32(pkt, 12, crc32(pkt));
        probe = pkt;
    });
    return probe;
}

std::vector<Found> KasaDriver::discover(DiscoverContext const& ctx) {
    std::map<std::string, Found> found;
    std::vector<std::string> targets = ctx.broadcastTargets;
    targets.insert(targets.end(), ctx.sweep.begin(), ctx.sweep.end());
    std::vector<Probe> probes{ { m_ports.legacy, xorEncrypt("{\"system\":{\"get_sysinfo\":{}}}") } };
    if (m_ports.tdp) {
        probes.push_back({ m_ports.tdp, tdpProbe() });
    }
    if (m_ports.tdpAlt) {
        probes.push_back({ m_ports.tdpAlt, tdpProbe() });
    }
    if (ctx.progress) {
        ctx.progress("Asking for TP-Link Kasa and Tapo devices");
    }
    udpSweep(
        targets, probes, ctx.duration, 3, 0,
        [&](std::string const& ip, uint16_t port, std::string const& data, SendTo const&) {
            if (port == m_ports.legacy) {
                Json::Value const v = parseJson(xorDecrypt(data));
                Json::Value const& sys = v["system"]["get_sysinfo"];
                if (!sys.isObject()) {
                    return;
                }
                Found f;
                f.brand = "tplink";
                f.ip = ip;
                f.name = sys.get("alias", "").asString();
                f.model = sys.get("model", "").asString();
                std::string const type = sys.isMember("mic_type") ? sys["mic_type"].asString() : sys.get("type", "").asString();
                f.mac = formatMac(sys.isMember("mac") ? sys["mac"].asString() : sys.get("mic_mac", "").asString());
                f.protocol = "Kasa (port 9999)";
                f.kind = hasWord(type, "BULB") ? Kind::LightRGB : Kind::Plug;
                if (sys["children"].isArray()) {
                    for (auto const& c : sys["children"]) {
                        f.outletNames.push_back(c.get("alias", "").asString());
                    }
                }
                f.extra["protocol"] = "legacy";
                f.extra["deviceType"] = type;
                // A legacy reply carries the name, so it wins over a TDP one.
                auto it = found.find(ip);
                if (it != found.end() && f.mac.empty()) {
                    f.mac = it->second.mac;
                }
                found[ip] = f;
            } else if ((port == m_ports.tdp || port == m_ports.tdpAlt) && data.size() > 16) {
                if (found.count(ip)) {
                    return;
                }
                Json::Value const v = parseJson(data.substr(16));
                Json::Value const& r = v["result"];
                if (!r.isObject() || !r.isMember("device_type")) {
                    return;
                }
                std::string const type = r["device_type"].asString();
                std::string const enc = r["mgt_encrypt_schm"].get("encrypt_type", "").asString();
                Found f;
                f.brand = "tplink";
                f.ip = ip;
                f.model = r.get("device_model", "").asString();
                f.mac = formatMac(r.get("mac", "").asString());
                f.protocol = enc.empty() ? "unknown" : enc;
                f.extra["protocol"] = "klap";
                f.extra["deviceType"] = type;
                f.extra["httpPort"] = r["mgt_encrypt_schm"].get("http_port", 80).asInt();
                if (enc == "TPAP") {
                    f.extra["login"] = "tpap";
                }
                // Kind first, so devices we can't log in to yet still show as what they are.
                if (hasWord(type, "BULB")) {
                    f.kind = Kind::LightRGB;
                } else if (hasWord(type, "PLUG") || hasWord(type, "SWITCH")) {
                    f.kind = Kind::Plug;
                } else {
                    f.supported = false;
                    f.note = "Not supported (" + type + ")";
                }
                if (enc == "AES") {
                    f.supported = false;
                    f.note = "Old firmware (AES); update it in the Tapo app";
                } else if (enc == "TPAP" && f.supported) {
                    // TP-Link's newest login (SPAKE2+). The plugin does it on plain
                    // HTTP with the account password (tls 0, pake 2), as the KP125M uses.
                    Json::Value const& t = r["tpap"];
                    int const tls = t.isObject() ? t.get("tls", 0).asInt() : 0;
                    bool userpw = !t.isObject() || !t["pake"].isArray();
                    if (t.isObject() && t["pake"].isArray()) {
                        for (auto const& p : t["pake"]) {
                            userpw = userpw || p.asInt() == 2;
                        }
                    }
                    if (tls != 0) {
                        f.supported = false;
                        f.note = "Uses TP-Link's newest login (TPAP) over TLS (tls " + std::to_string(tls) +
                                 "), which the plugin can't do yet";
                    } else if (!userpw) {
                        f.supported = false;
                        f.note = "Uses TP-Link's newest login (TPAP) without the account password, which the "
                                 "plugin can't do";
                    } else if (!m_credentials.mayOwn(r.get("owner", "").asString())) {
                        f.supported = false;
                        f.note = "In another TP-Link account than the one on the Settings tab";
                    } else if (m_credentials.tpap.empty()) {
                        f.supported = false;
                        f.note = "Uses TP-Link's newest login (TPAP). Enter the Kasa/Tapo account on the Settings "
                                 "tab (again, if it was saved before this version), then Discover again";
                    }
                }
                found[ip] = f;
            }
        },
        ctx.cancel);

    std::vector<Found> out;
    for (auto& kv : found) {
        out.push_back(kv.second);
    }
    if (!ctx.cancelled()) {
        if (ctx.progress) {
            ctx.progress("Reading names from Tapo and KLAP devices");
        }
        lookupNames(out, ctx.cancel);
    }
    return out;
}

void KasaDriver::lookupNames(std::vector<Found>& found, std::atomic<bool> const* cancel) {
    std::vector<std::string> ips;
    for (auto const& f : found) {
        if (f.extra.get("protocol", "").asString() == "klap" && f.supported) {
            ips.push_back(f.ip);
        }
    }
    std::mutex m;
    forEachParallel(
        ips, 8,
        [&](std::string const& ip) {
            Found* f = nullptr;
            {
                std::lock_guard<std::mutex> l(m);
                for (auto& x : found) {
                    if (x.ip == ip) {
                        f = &x;
                    }
                }
            }
            if (!f) {
                return;
            }
            uint16_t const port = static_cast<uint16_t>(f->extra.get("httpPort", 80).asUInt());
            tplink::tapo::Client client(ip, m_credentials, port);
            if (f->extra.get("login", "").asString() == "tpap") {
                client.preferTpap();
            }
            tplink::tapo::Options o;
            o.connectTimeout = std::chrono::milliseconds(1500);
            o.ioTimeout = std::chrono::milliseconds(2500);
            o.cancel = cancel;
            std::string err;
            std::string name;
            std::vector<std::string> outlets;
            bool ok = false;
            if (f->extra.get("deviceType", "").asString().rfind("IOT.", 0) == 0) {
                std::string reply;
                if (client.request("{\"system\":{\"get_sysinfo\":{}}}", reply, o, &err)) {
                    Json::Value const sys = parseJson(reply)["system"]["get_sysinfo"];
                    ok = sys.isObject();
                    name = sys.get("alias", "").asString();
                    if (sys["children"].isArray()) {
                        for (auto const& c : sys["children"]) {
                            outlets.push_back(c.get("alias", "").asString());
                        }
                    }
                }
            } else {
                tplink::json::Value info;
                if (client.call("get_device_info", "", info, o, &err)) {
                    ok = true;
                    if (auto const* n = info.member("nickname")) {
                        name = b64decode(n->asString());
                    }
                    tplink::json::Value kids;
                    std::string kerr;
                    if (client.call("get_child_device_list", "{\"start_index\":0}", kids, o, &kerr)) {
                        if (auto const* list = kids.member("child_device_list")) {
                            std::vector<std::pair<int, std::string>> byPos;
                            for (size_t i = 0; i < list->values.size(); ++i) {
                                auto const& c = list->values[i];
                                int pos = static_cast<int>(i + 1);
                                if (auto const* p = c.member("position")) {
                                    pos = std::atoi(p->text.c_str());
                                }
                                std::string n;
                                if (auto const* nn = c.member("nickname")) {
                                    n = b64decode(nn->asString());
                                }
                                byPos.emplace_back(pos, n);
                            }
                            std::sort(byPos.begin(), byPos.end());
                            for (auto const& p : byPos) {
                                outlets.push_back(p.second);
                            }
                        }
                    }
                }
            }
            std::lock_guard<std::mutex> l(m);
            if (ok) {
                f->name = name;
                if (!outlets.empty()) {
                    f->outletNames = outlets;
                }
            } else {
                f->note = "Name unknown: " + (err.empty() ? std::string("no answer") : err);
            }
        },
        cancel);
}

namespace {

// Wraps one of the plugin's original device objects.
class ItemEndpoint : public Endpoint {
public:
    ItemEndpoint(std::unique_ptr<BaseItem> item, Kind kind, int kelvin, std::function<Status()> query)
        : m_item(std::move(item)), m_kind(kind), m_kelvin(kelvin), m_query(std::move(query)) {}

    bool apply(State const& s, std::atomic<bool> const&) override {
        if (auto* sw = dynamic_cast<BaseSwitch*>(m_item.get())) {
            return s.kind == State::Kind::Off ? sw->setRelayOff() : sw->setRelayOn();
        }
        auto* light = dynamic_cast<BaseLight*>(m_item.get());
        if (!light) {
            return false;
        }
        switch (s.kind) {
        case State::Kind::Off: return light->setLightOff();
        case State::Kind::On: return light->setLightOnHSV(0, 0, 100, m_kelvin);
        case State::Kind::RGB: return light->setLightOnRGB(s.a, s.b, s.c);
        case State::Kind::White: return light->setLightOnHSV(0, 0, std::max(1, s.a * 100 / 255), m_kelvin);
        }
        return false;
    }
    bool white(int kelvin, int percent) override {
        auto* light = dynamic_cast<BaseLight*>(m_item.get());
        if (!light) {
            std::atomic<bool> stop{ false };
            return apply(percent > 0 ? State::on() : State::off(), stop);
        }
        return percent <= 0 ? light->setLightOff() : light->setLightOnHSV(0, 0, percent, kelvin);
    }
    Status query() override { return m_query ? m_query() : Status{}; }

private:
    std::unique_ptr<BaseItem> m_item;
    Kind m_kind;
    int m_kelvin;
    std::function<Status()> m_query;
};

}  // namespace

std::unique_ptr<Endpoint> KasaDriver::open(DeviceRecord const& d) {
    bool const klap = d.extra.get("protocol", "").asString() == "klap" &&
                      d.extra.get("deviceType", "SMART.").asString().rfind("IOT.", 0) != 0;
    bool const light = d.kind == Kind::LightRGB || d.kind == Kind::LightWhite;
    std::unique_ptr<BaseItem> item;
    if (klap) {
        item = light ? std::unique_ptr<BaseItem>(new KasaKLAPLight(d.ip, 0, m_credentials))
                     : std::unique_ptr<BaseItem>(new KasaKLAPSwitch(d.ip, 0, d.outlet, m_credentials));
    } else {
        // TPLink types notice a closed port 9999 and move to KLAP themselves.
        item = light ? std::unique_ptr<BaseItem>(new TPLinkLight(d.ip, 0, m_credentials))
                     : std::unique_ptr<BaseItem>(new TPLinkSwitch(d.ip, 0, d.outlet, m_credentials));
    }
    bool const tpap = d.extra.get("login", "").asString() == "tpap";
    if (tpap) {
        // The item holds the shared client, so this reaches the same one.
        tplink::tapo::Client::shared(d.ip, m_credentials)->preferTpap();
    }
    std::string const ip = d.ip;
    int const outlet = d.outlet;
    uint16_t const legacyPort = tpap ? 0 : m_ports.legacy;
    tplink::tapo::Credentials const creds = m_credentials;
    auto query = [ip, outlet, light, legacyPort, creds]() {
        Status st;
        auto fromSysinfo = [&](Json::Value const& sys) {
            st.online = true;
            st.mac = formatMac(sys.isMember("mac") ? sys["mac"].asString() : sys.get("mic_mac", "").asString());
            if (outlet > 0 && sys["children"].isArray() && static_cast<int>(sys["children"].size()) >= outlet) {
                st.on = sys["children"][outlet - 1].get("state", 0).asInt() ? 1 : 0;
            } else if (sys.isMember("relay_state")) {
                st.on = sys["relay_state"].asInt() ? 1 : 0;
            } else if (sys["light_state"].isObject()) {
                st.on = sys["light_state"].get("on_off", 0).asInt() ? 1 : 0;
                st.level = sys["light_state"].get("brightness", -1).asInt();
            }
            st.detail = sys.get("sw_ver", "").asString();
        };
        std::string const reply = legacyPort == 0 ? std::string()
                                                  : udpRequest(ip, legacyPort,
                                                               xorEncrypt("{\"system\":{\"get_sysinfo\":{}}}"),
                                                               std::chrono::milliseconds(300), 3);
        Json::Value const sys = parseJson(xorDecrypt(reply))["system"]["get_sysinfo"];
        if (sys.isObject()) {
            fromSysinfo(sys);
            return st;
        }
        // A KLAP or TPAP device: ask over that.
        auto client = tplink::tapo::Client::shared(ip, creds);
        tplink::tapo::Options o;
        o.connectTimeout = std::chrono::milliseconds(1500);
        o.ioTimeout = std::chrono::milliseconds(2500);
        std::string err;
        tplink::json::Value info;
        if (client->call("get_device_info", "", info, o, &err)) {
            st.online = true;
            if (auto const* on = info.member("device_on")) {
                st.on = on->text == "true" ? 1 : 0;
            }
            if (auto const* b = info.member("brightness")) {
                st.level = std::atoi(b->text.c_str());
            }
            if (auto const* mac = info.member("mac")) {
                st.mac = formatMac(mac->asString());
            }
            if (outlet > 0) {
                tplink::json::Value kids;
                if (client->call("get_child_device_list", "{\"start_index\":0}", kids, o, &err)) {
                    std::string const childId = tplink::tapo::childIdAt(kids, outlet);
                    if (auto const* list = kids.member("child_device_list")) {
                        for (auto const& c : list->values) {
                            auto const* id = c.member("device_id");
                            auto const* on = c.member("device_on");
                            if (id && on && id->asString() == childId) {
                                st.on = on->text == "true" ? 1 : 0;
                            }
                        }
                    }
                }
            }
            return st;
        }
        std::string sysReply;
        if (client->request("{\"system\":{\"get_sysinfo\":{}}}", sysReply, o, &err)) {
            Json::Value const s2 = parseJson(sysReply)["system"]["get_sysinfo"];
            if (s2.isObject()) {
                fromSysinfo(s2);
                return st;
            }
        }
        st.detail = err.empty() ? "no answer" : err;
        return st;
    };
    return std::make_unique<ItemEndpoint>(std::move(item), d.kind, d.kelvin, query);
}

std::unique_ptr<Endpoint> LegacyGoveeTasmota::open(DeviceRecord const& d) {
    std::unique_ptr<BaseItem> item;
    if (m_brand == "govee") {
        item.reset(new GoveeLight(d.ip, 0));
    } else if (d.kind == Kind::Plug || d.kind == Kind::Outlet) {
        item.reset(new TasmotaSwitch(d.ip, 0, d.outlet));
    } else {
        item.reset(new TasmotaLight(d.ip, 0));
    }
    return std::make_unique<ItemEndpoint>(std::move(item), d.kind, d.kelvin, nullptr);
}

}  // namespace sh
