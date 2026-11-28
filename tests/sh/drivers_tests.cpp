// Tests for the v2 brand drivers against tests/fakes/fake_brands.py.

#include "../../src/drivers/NewDrivers.h"
#include "../../src/sh/JsonUtil.h"
#include "../../src/sh/Net.h"

#include <cmath>
#include <cstdio>
#include <thread>

using namespace std::chrono_literals;
using sh::Found;
using sh::Kind;
using sh::State;

static int g_checks = 0, g_failures = 0;
#define CHECK(cond)                                                                \
    do {                                                                           \
        ++g_checks;                                                                \
        if (!(cond)) {                                                             \
            ++g_failures;                                                          \
            std::fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                          \
    } while (0)

static Json::Value fakeLog(char const* brand) {
    return sh::parseJson(sh::httpRequest("GET", "127.0.0.9", 18099, std::string("/log?brand=") + brand).body);
}

static sh::DiscoverContext ctx(std::vector<std::string> sweep) {
    sh::DiscoverContext c;
    c.sweep = std::move(sweep);
    c.duration = 600ms;
    return c;
}

static sh::DeviceRecord record(Found const& f, int outlet = 0) {
    sh::DeviceRecord d;
    d.brand = f.brand;
    d.kind = outlet > 0 ? Kind::Outlet : f.kind;
    d.ip = f.ip;
    d.mac = f.mac;
    d.name = f.name;
    d.outlet = outlet > 0 ? outlet : f.unit;
    d.pixelCount = f.pixelCount;
    d.extra = f.extra;
    d.id = d.makeId();
    return d;
}

static void govee() {
    std::puts("Govee: LAN API scan, colour, status");
    sh::GoveeDriver drv(sh::GoveeDriver::Ports{ 14001, 14002, 14003, "" });
    auto f = drv.discover(ctx({ "127.0.0.1" }));
    CHECK(f.size() == 1);
    if (f.empty()) return;
    CHECK(f[0].model == "H6159" && f[0].mac == "C5:32:32:36:72:4E" && f[0].kind == Kind::LightRGB);
    auto ep = drv.open(record(f[0]));
    std::atomic<bool> stop{ false };
    fakeLog("govee");
    CHECK(ep->apply(State::rgb(128, 0, 0), stop));
    // Govee doesn't acknowledge, so give the fake a moment to take them all.
    bool sawColor = false, sawBright = false;
    for (int i = 0; i < 20 && !(sawColor && sawBright); ++i) {
        std::this_thread::sleep_for(50ms);
        for (auto const& m : fakeLog("govee")) {
            if (m["cmd"].asString() == "colorwc" && m["data"]["color"]["r"].asInt() == 255) sawColor = true;
            if (m["cmd"].asString() == "brightness" && m["data"]["value"].asInt() == 50) sawBright = true;
        }
    }
    CHECK(sawColor && sawBright);
    sh::Status const s = ep->query();
    CHECK(s.online && s.on == 1 && s.level == 50);
}

static void lifx() {
    std::puts("LIFX: GetService discovery with label, acked SetColor and power");
    uint16_t h, s, v;
    sh::LifxDriver::rgbToHsbk(0, 0, 255, h, s, v);
    CHECK(std::abs(h - 43690) < 2 && s == 65535 && v == 65535);
    sh::LifxDriver drv(56701);
    auto f = drv.discover(ctx({ "127.0.0.1" }));
    CHECK(f.size() == 1);
    if (f.empty()) return;
    CHECK(f[0].mac == "D0:73:D5:11:22:33" && f[0].name == "Living Room Lamp");
    sh::DeviceRecord r = record(f[0]);
    r.extra["port"] = 56701;
    auto ep = drv.open(r);
    std::atomic<bool> stop{ false };
    fakeLog("lifx");
    CHECK(ep->apply(State::rgb(0, 0, 128), stop));
    Json::Value const log = fakeLog("lifx");
    CHECK(log.size() == 2 && log[0]["type"].asString() == "SetColor" && log[0]["s"].asInt() == 65535 &&
          std::abs(log[0]["b"].asInt() - 128 * 65535 / 255) < 300 && log[1]["level"].asInt() == 65535);
    sh::Status const st = ep->query();
    CHECK(st.online && st.on == 1);
    CHECK(ep->apply(State::off(), stop) && ep->query().on == 0);
}

static void twinkly() {
    std::puts("Twinkly: discovery with LED count, login, colour, real-time frames");
    sh::TwinklyDriver drv(sh::TwinklyDriver::Ports{ 15555, 18090, 17777 });
    auto f = drv.discover(ctx({ "127.0.0.1" }));
    CHECK(f.size() == 1);
    if (f.empty()) return;
    CHECK(f[0].name == "Twinkly_Tree" && f[0].pixelCount == 400 && f[0].kind == Kind::Pixels && f[0].mac == "98:CD:AC:01:02:03");
    auto ep = drv.open(record(f[0]));
    CHECK(ep->streams());
    std::atomic<bool> stop{ false };
    fakeLog("twinkly");
    CHECK(ep->apply(State::rgb(10, 20, 30), stop));
    Json::Value log = fakeLog("twinkly");
    CHECK(log.size() == 2 && log[0]["color"]["blue"].asInt() == 30 && log[1]["mode"].asString() == "color");
    sh::Status st = ep->query();
    CHECK(st.online && st.on == 1);
    // FPP idling (all black, nothing lit yet) doesn't take the Twinkly over.
    std::vector<uint8_t> frame(1200, 0);
    fakeLog("twinkly");
    fakeLog("twinkly_rt");
    ep->frame(frame.data(), frame.size());
    std::this_thread::sleep_for(1500ms);
    CHECK(fakeLog("twinkly_rt").size() == 0 && fakeLog("twinkly").size() == 0);
    // 400 LEDs x 3 = 1200 bytes: two fragments of 900 and 300.
    frame[0] = 255;
    frame[1] = 1;
    frame[2] = 2;
    fakeLog("twinkly_rt");
    ep->frame(frame.data(), frame.size());
    std::this_thread::sleep_for(400ms);
    Json::Value rt = fakeLog("twinkly_rt");
    CHECK(rt.size() >= 2);
    if (rt.size() >= 2) {
        CHECK(rt[0]["ok"].asBool() && rt[0]["frag"].asInt() == 0 && rt[0]["bytes"].asInt() == 900);
        CHECK(rt[1]["frag"].asInt() == 1 && rt[1]["bytes"].asInt() == 300);
        CHECK(rt[0]["first"][0].asInt() == 255 && rt[0]["first"][2].asInt() == 2);
    }
    CHECK(fakeLog("twinkly").size() == 1);  // switched to real-time mode once
    // Back to black and still: frames stop within about 5 s.
    std::fill(frame.begin(), frame.end(), 0);
    ep->frame(frame.data(), frame.size());
    std::this_thread::sleep_for(6500ms);
    fakeLog("twinkly_rt");
    std::this_thread::sleep_for(1500ms);
    CHECK(fakeLog("twinkly_rt").size() == 0);
}

static void shelly() {
    std::puts("Shelly: Gen1 two-relay as outlets, Gen2 RGB light, controls each");
    sh::ShellyDriver drv(18091);
    auto f = drv.discover(ctx({ "127.0.0.3", "127.0.0.4", "127.0.0.5", "127.0.0.7" }));
    CHECK(f.size() == 2);
    Found const* g1 = nullptr;
    Found const* g2 = nullptr;
    for (auto const& x : f) {
        if (x.ip == "127.0.0.3") g1 = &x;
        if (x.ip == "127.0.0.4") g2 = &x;
    }
    CHECK(g1 && g1->name == "Garage Relays" && g1->outletNames.size() == 2 && g1->mac == "C4:5B:BE:6A:0B:1C");
    CHECK(g2 && g2->name == "Porch RGB" && g2->kind == Kind::LightRGB && g2->extra["gen"].asInt() == 2);
    if (!g1 || !g2) return;
    std::atomic<bool> stop{ false };
    sh::DeviceRecord r1 = record(*g1, 2);
    r1.extra["httpPort"] = 18091;
    auto e1 = drv.open(r1);
    fakeLog("shelly1");
    CHECK(e1->apply(State::on(), stop));
    Json::Value l1 = fakeLog("shelly1");
    CHECK(l1.size() == 1 && l1[0]["relay"].asInt() == 1 && l1[0]["turn"].asString() == "on");
    CHECK(e1->query().on == 1);
    sh::DeviceRecord r2 = record(*g2);
    r2.extra["httpPort"] = 18091;
    auto e2 = drv.open(r2);
    fakeLog("shelly2");
    CHECK(e2->apply(State::rgb(0, 128, 0), stop));
    Json::Value l2 = fakeLog("shelly2");
    CHECK(l2.size() == 1 && l2[0]["method"].asString() == "RGB.Set" && l2[0]["params"]["rgb"][1].asInt() == 255 &&
          l2[0]["params"]["brightness"].asInt() == 50);
    CHECK(e2->query().on == 1);
}

static void tasmota() {
    std::puts("Tasmota: Status 0 discovery, colour and power commands");
    sh::TasmotaDriver drv(18091);
    auto f = drv.discover(ctx({ "127.0.0.3", "127.0.0.5" }));
    CHECK(f.size() == 1);
    if (f.empty()) return;
    CHECK(f[0].name == "Desk Bulb" && f[0].kind == Kind::LightRGB && f[0].mac == "84:F3:EB:11:22:33");
    sh::DeviceRecord r = record(f[0]);
    r.extra["httpPort"] = 18091;
    auto ep = drv.open(r);
    std::atomic<bool> stop{ false };
    fakeLog("tasmota");
    CHECK(ep->apply(State::rgb(255, 16, 0), stop));
    CHECK(ep->apply(State::off(), stop));
    Json::Value log = fakeLog("tasmota");
    CHECK(log.size() == 2 && log[0].asString() == "Backlog Power On; Color FF1000" && log[1].asString() == "Power Off");
    CHECK(ep->query().on == 0);
}

static void yeelight() {
    std::puts("Yeelight: SSDP discovery (base64 name), TCP commands");
    sh::YeelightDriver drv(sh::YeelightDriver::Ports{ 11982, 15443, "" });
    auto f = drv.discover(ctx({ "127.0.0.1" }));
    CHECK(f.size() == 1);
    if (f.empty()) return;
    CHECK(f[0].name == "Bedroom Bulb" && f[0].kind == Kind::LightRGB && f[0].slow);
    auto ep = drv.open(record(f[0]));
    std::atomic<bool> stop{ false };
    fakeLog("yeelight");
    CHECK(ep->apply(State::rgb(255, 0, 0), stop));
    Json::Value log = fakeLog("yeelight");
    CHECK(log.size() == 3 && log[1]["method"].asString() == "set_rgb" && log[1]["params"][0].asInt() == 0xFF0000);
    sh::Status st = ep->query();
    CHECK(st.online && st.on == 1);
}

static void hue() {
    std::puts("Hue: bridge found, pairing needs the link button, lights after pairing");
    double x, y;
    sh::HueDriver::rgbToXy(255, 0, 0, x, y);
    CHECK(std::abs(x - 0.7006) < 0.01 && std::abs(y - 0.2993) < 0.01);
    sh::HueDriver drv(18091, 11900);
    auto f = drv.discover(ctx({ "127.0.0.5", "127.0.0.6" }));
    CHECK(f.size() == 1 && !f[0].supported && f[0].extra["needsPairing"].asBool() && f[0].mac == "00:17:88:0A:0B:0C");
    std::string user, mac, err;
    CHECK(!drv.pair("127.0.0.6", user, mac, err) && err.find("link button") != std::string::npos);
    sh::httpRequest("POST", "127.0.0.9", 18099, "/hue/link");
    CHECK(drv.pair("127.0.0.6", user, mac, err) && user == "fppuser123" && mac == "00:17:88:0A:0B:0C");
    f = drv.discover(ctx({ "127.0.0.6" }));
    CHECK(f.size() == 2);
    if (f.size() != 2) return;
    Found const& porch = f[0].unit == 1 ? f[0] : f[1];
    Found const& hall = f[0].unit == 3 ? f[0] : f[1];
    CHECK(porch.name == "Porch Hue" && porch.kind == Kind::LightRGB && porch.unit == 1);
    CHECK(hall.name == "Hall Hue" && hall.kind == Kind::LightWhite);
    sh::DeviceRecord r = record(porch);
    r.extra["httpPort"] = 18091;
    CHECK(r.outlet == 1 && r.makeId() == "hue:0017880a0b0c:1");
    auto ep = drv.open(r);
    std::atomic<bool> stop{ false };
    fakeLog("hue");
    CHECK(ep->apply(State::rgb(255, 0, 0), stop));
    CHECK(ep->white(4000, 50));
    Json::Value log = fakeLog("hue");
    CHECK(log.size() == 2 && log[0]["light"].asString() == "1" && log[0]["state"]["on"].asBool() &&
          log[0]["state"]["bri"].asInt() == 254 && log[0]["state"]["xy"].size() == 2);
    CHECK(log[1]["state"]["ct"].asInt() == 250 && log[1]["state"]["bri"].asInt() == 127);
    CHECK(ep->query().online);
    // Commands to one bridge are spaced about 100 ms apart.
    auto const t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 5; ++i) ep->apply(State::on(), stop);
    CHECK(std::chrono::steady_clock::now() - t0 >= 380ms);
}

int main() {
    govee();
    lifx();
    twinkly();
    shelly();
    tasmota();
    yeelight();
    hue();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
