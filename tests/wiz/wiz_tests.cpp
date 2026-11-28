// Tests for src/core. run_tests.sh starts fake_wiz.py and runs this.
// Usage: wiz_tests PORT   (the fakes are 127.0.0.1 = RGB bulb, 127.0.0.2 = plug)

#include "../../src/wiz/WizDevice.h"
#include "../../src/wiz/WizProtocol.h"
#include "../../src/wiz/WizSender.h"
#include "../../src/wiz/WizSocket.h"

#include <json/json.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

static int g_checks = 0;
static int g_failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

static Json::Value parse(std::string const& s) {
    Json::Value v;
    Json::CharReaderBuilder b;
    std::string errs;
    std::unique_ptr<Json::CharReader> r(b.newCharReader());
    r->parse(s.data(), s.data() + s.size(), &v, &errs);
    return v;
}

static bool waitFor(std::function<bool()> cond, std::chrono::milliseconds limit = 3000ms) {
    auto const until = Clock::now() + limit;
    while (Clock::now() < until) {
        if (cond()) {
            return true;
        }
        std::this_thread::sleep_for(5ms);
    }
    return cond();
}

static uint16_t g_port = 0;

static Json::Value fakeLog(std::string const& ip) {
    return parse(wiz::request(ip, "{\"method\":\"test_log\"}", 500ms, 2, g_port))["result"]["pilots"];
}
static void fakeSet(std::string const& ip, std::string const& params) {
    wiz::request(ip, "{\"method\":\"test_set\",\"params\":" + params + "}", 500ms, 2, g_port);
}
static void fakeReset(std::string const& ip) { wiz::request(ip, "{\"method\":\"test_reset\"}", 500ms, 2, g_port); }

static void protocolTests() {
    std::puts("module names are classified like pywizlight does");
    CHECK(wiz::classify("ESP01_SHRGB1C_31") == wiz::DeviceClass::RGB);
    CHECK(wiz::classify("ESP03_SHRGBP_01") == wiz::DeviceClass::RGB);
    CHECK(wiz::classify("ESP06_SHDW9_01") == wiz::DeviceClass::DimmableWhite);
    CHECK(wiz::classify("ESP05_SHTW_21") == wiz::DeviceClass::TunableWhite);
    CHECK(wiz::classify("ESP10_SOCKET_06") == wiz::DeviceClass::Socket);
    CHECK(wiz::classify("ESP03_FANDIMS_31") == wiz::DeviceClass::Fan);
    CHECK(wiz::classify("") == wiz::DeviceClass::Unknown);

    std::puts("levels become WiZ dimming 10-100");
    CHECK(wiz::dimmingFor(0) == 0);
    CHECK(wiz::dimmingFor(1) == 10);
    CHECK(wiz::dimmingFor(255) == 100);
    CHECK(wiz::dimmingFor(128) == 55);

    std::puts("an RGB state is sent as full colour plus dimming");
    Json::Value p = parse(wiz::pilotFor(wiz::State::rgb(64, 32, 0)))["params"];
    CHECK(p["r"].asInt() == 255 && p["g"].asInt() == 128 && p["b"].asInt() == 0);
    CHECK(p["dimming"].asInt() == wiz::dimmingFor(64));
    CHECK(p["state"].asBool());
    CHECK(parse(wiz::pilotFor(wiz::State::rgb(0, 0, 0)))["params"]["state"].asBool() == false);
    p = parse(wiz::pilotFor(wiz::State::white(255), 4000))["params"];
    CHECK(p["temp"].asInt() == 4000 && p["dimming"].asInt() == 100 && !p.isMember("r"));
    CHECK(!parse(wiz::pilotFor(wiz::State::white(255), 0))["params"].isMember("temp"));
    CHECK(parse(wiz::pilotFor(wiz::State::on()))["params"].size() == 1);
    CHECK(parse(wiz::setPilotWhite(9000, 5))["params"]["temp"].asInt() == 6500);
    CHECK(parse(wiz::setPilotWhite(9000, 5))["params"]["dimming"].asInt() == 10);
    CHECK(parse(wiz::setPilotScene(27, 80, 0))["params"]["sceneId"].asInt() == 27);
    CHECK(!parse(wiz::setPilotScene(27, 80, 0))["params"].isMember("speed"));

    std::puts("states pack into 32 bits and back");
    wiz::State s = wiz::State::rgb(1, 2, 3);
    CHECK(wiz::State::unpack(s.pack()) == s);
    CHECK(wiz::State::unpack(wiz::State::on().pack()).kind == wiz::State::Kind::On);

    std::puts("scenes by name or id");
    CHECK(wiz::sceneId("Ocean") == 1);
    CHECK(wiz::sceneId("christmas") == 27);
    CHECK(wiz::sceneId("27") == 27);
    CHECK(wiz::sceneId("Rhythm") == 1000);
    CHECK(wiz::sceneId("Disco") == 0);
    CHECK(wiz::sceneId("99") == 0);

    std::puts("replies");
    wiz::Reply r = wiz::parseReply(
        "{\"method\":\"getSystemConfig\",\"env\":\"pro\",\"result\":{\"mac\":\"a8bb5006033d\",\"homeId\":5,"
        "\"roomId\":7,\"moduleName\":\"ESP01_SHRGB1C_31\",\"fwVersion\":\"1.22.0\"}}");
    CHECK(r.parsed && r.success && r.mac == "a8bb5006033d" && r.moduleName == "ESP01_SHRGB1C_31");
    CHECK(r.homeId == 5 && r.roomId == 7 && r.fwVersion == "1.22.0");
    r = wiz::parseReply("{\"method\":\"setPilot\",\"error\":{\"code\":-32602,\"message\":\"Invalid params\"}}");
    CHECK(r.parsed && r.hasError && !r.success && r.errorCode == -32602);
    CHECK(!wiz::parseReply("not json").parsed);
    CHECK(wiz::normalizeMac("a8:bb:50:06:03:3d") == "A8BB5006033D");
    CHECK(wiz::normalizeMac("a8bb50") == "");
    CHECK(wiz::formatMac("a8bb5006033d") == "A8:BB:50:06:03:3D");

    std::puts("config device types");
    CHECK(wiz::Device::typeFromConfig("rgb") == wiz::Device::Type::RGB);
    CHECK(wiz::Device::typeFromConfig("white") == wiz::Device::Type::White);
    CHECK(wiz::Device::typeFromConfig("switch") == wiz::Device::Type::Switch);
    CHECK(wiz::Device::typeFromConfig("") == wiz::Device::Type::RGB);
}

static void senderTests() {
    std::puts("the sender sends only the newest state when the device is slow");
    {
        std::mutex m;
        std::vector<uint32_t> sent;
        wiz::Sender::Timing t;
        t.minInterval = 0ms;
        wiz::Sender s(
            [&](wiz::State st, std::atomic<bool> const&) {
                std::this_thread::sleep_for(60ms);
                std::lock_guard<std::mutex> l(m);
                sent.push_back(st.pack());
                return true;
            },
            t);
        s.start();
        for (int i = 1; i <= 50; ++i) {
            s.request(wiz::State::rgb(uint8_t(i), 0, 0));
            std::this_thread::sleep_for(2ms);
        }
        CHECK(waitFor([&] { return s.idle(); }));
        std::lock_guard<std::mutex> l(m);
        CHECK(sent.size() >= 2 && sent.size() <= 5);
        CHECK(!sent.empty() && sent.back() == wiz::State::rgb(50, 0, 0).pack());
    }

    std::puts("an unchanged state is not sent again, unless forced");
    {
        std::atomic<int> sends{0};
        wiz::Sender::Timing t;
        t.minInterval = 0ms;
        wiz::Sender s([&](wiz::State, std::atomic<bool> const&) { ++sends; return true; }, t);
        s.start();
        s.request(wiz::State::off());
        CHECK(waitFor([&] { return sends == 1 && s.idle(); }));
        s.request(wiz::State::off());
        s.request(wiz::State::off());
        std::this_thread::sleep_for(50ms);
        CHECK(sends == 1);
        s.force(wiz::State::off());
        CHECK(waitFor([&] { return sends == 2; }));
    }

    std::puts("sends are kept minInterval apart");
    {
        std::mutex m;
        std::vector<Clock::time_point> at;
        wiz::Sender::Timing t;
        t.minInterval = 40ms;
        wiz::Sender s([&](wiz::State, std::atomic<bool> const&) {
            std::lock_guard<std::mutex> l(m);
            at.push_back(Clock::now());
            return true;
        }, t);
        s.start();
        for (int i = 1; i <= 4; ++i) {
            s.request(wiz::State::rgb(uint8_t(i), 1, 1));
            CHECK(waitFor([&] { return s.idle(); }));
        }
        std::lock_guard<std::mutex> l(m);
        CHECK(at.size() == 4);
        for (size_t i = 1; i < at.size(); ++i) {
            CHECK(at[i] - at[i - 1] >= 38ms);
        }
    }

    std::puts("failed sends are retried, then dropped");
    {
        std::atomic<int> sends{0};
        std::atomic<int> gaveUp{0};
        std::atomic<int> lost{0};
        wiz::Sender::Timing t;
        t.minInterval = 0ms;
        t.firstRetry = 10ms;
        t.maxRetry = 40ms;
        t.giveUpAfter = 200ms;
        t.unreachableAfter = 3;
        wiz::Sender s([&](wiz::State, std::atomic<bool> const&) { ++sends; return false; }, t,
                      [&](wiz::State, unsigned) { ++gaveUp; }, [&](unsigned) { ++lost; });
        s.start();
        s.request(wiz::State::on());
        CHECK(waitFor([&] { return gaveUp == 1; }));
        CHECK(sends >= 4 && sends <= 10);
        CHECK(lost >= 1);
        CHECK(s.idle());
        CHECK(s.stats().abandoned == 1);
    }

    std::puts("a newer state cuts a retry wait short");
    {
        std::atomic<int> sends{0};
        std::atomic<uint32_t> last{0};
        wiz::Sender::Timing t;
        t.minInterval = 0ms;
        t.firstRetry = 2000ms;
        wiz::Sender s([&](wiz::State st, std::atomic<bool> const&) {
            last = st.pack();
            return ++sends > 1;  // the first send fails
        }, t);
        s.start();
        s.request(wiz::State::off());
        CHECK(waitFor([&] { return sends == 1; }));
        auto const t0 = Clock::now();
        s.request(wiz::State::on());
        CHECK(waitFor([&] { return s.idle(); }, 500ms));
        CHECK(Clock::now() - t0 < 500ms);
        CHECK(last == wiz::State::on().pack());
    }

    std::puts("the current state is refreshed when nothing has gone out for a while");
    {
        std::atomic<int> sends{0};
        wiz::Sender::Timing t;
        t.minInterval = 0ms;
        t.refreshEvery = 80ms;
        wiz::Sender s([&](wiz::State, std::atomic<bool> const&) { ++sends; return true; }, t);
        s.start();
        s.request(wiz::State::rgb(9, 9, 9));
        CHECK(waitFor([&] { return sends >= 3; }, 1000ms));
        CHECK(s.stats().refreshes >= 2);
    }

    std::puts("stop ends a sender that is waiting to retry");
    {
        wiz::Sender::Timing t;
        t.firstRetry = 10s;
        wiz::Sender s([&](wiz::State, std::atomic<bool> const&) { return false; }, t);
        s.start();
        s.request(wiz::State::on());
        std::this_thread::sleep_for(30ms);
        auto const t0 = Clock::now();
        s.stop();
        CHECK(Clock::now() - t0 < 500ms);
    }
}

static void networkTests() {
    std::string const bulb = "127.0.0.1";
    std::string const plug = "127.0.0.2";
    fakeReset(bulb);
    fakeReset(plug);

    std::puts("request and reply");
    wiz::Reply r = wiz::parseReply(wiz::request(bulb, wiz::getSystemConfig(), 300ms, 2, g_port));
    CHECK(r.parsed && r.moduleName == "ESP01_SHRGB1C_31" && wiz::normalizeMac(r.mac) == "A8BB50000001");
    r = wiz::parseReply(wiz::request(bulb, "{\"method\":\"setPilot\",\"params\":{\"dimming\":5}}", 300ms, 1, g_port));
    CHECK(r.parsed && r.hasError);

    std::puts("a dropped request is resent");
    fakeSet(bulb, "{\"drop\":2}");
    auto t0 = Clock::now();
    r = wiz::parseReply(wiz::request(bulb, wiz::getPilot(), 100ms, 3, g_port));
    CHECK(r.parsed && r.success);
    CHECK(Clock::now() - t0 >= 190ms);

    std::puts("nobody answering fails within the timeout");
    t0 = Clock::now();
    CHECK(wiz::request("127.0.0.9", wiz::getPilot(), 100ms, 2, g_port).empty());
    CHECK(Clock::now() - t0 < 400ms);

    std::puts("discovery by probing addresses finds bulb and plug, with module names");
    wiz::DiscoverOptions o;
    o.duration = 600ms;
    o.broadcastTargets = { "127.255.255.255" };
    o.sweep = { "127.0.0.1", "127.0.0.2", "127.0.0.3" };
    o.port = g_port;
    auto found = wiz::discover(o);
    CHECK(found.size() == 2);
    if (found.size() == 2) {
        CHECK(found[0].ip == bulb && found[0].mac == "A8BB50000001" && found[0].moduleName == "ESP01_SHRGB1C_31");
        CHECK(found[1].ip == plug && found[1].mac == "A8BB50000002" && found[1].moduleName == "ESP10_SOCKET_06");
        CHECK(found[0].homeId == 1234 && found[0].roomId == 55 && found[0].fwVersion == "1.31.0");
    }

    std::puts("a sequence drives an RGB bulb");
    fakeLog(bulb);
    {
        wiz::Device d("Porch", bulb, "a8:bb:50:00:00:01", 4, wiz::Device::Type::RGB, 0, g_port);
        d.start(nullptr, nullptr);
        uint8_t frame[16] = {0};
        d.resync();
        frame[3] = 200;  // channel 4..6
        frame[4] = 100;
        frame[5] = 0;
        for (int i = 0; i < 10; ++i) {
            d.onFrame(frame, sizeof(frame));
            std::this_thread::sleep_for(5ms);
        }
        CHECK(waitFor([&] { return d.sender()->idle() && d.sender()->stats().delivered >= 1; }));
        frame[3] = frame[4] = 0;
        d.onFrame(frame, sizeof(frame));
        CHECK(waitFor([&] { return d.sender()->idle() && d.sender()->stats().delivered >= 2; }));
        d.stop();
    }
    Json::Value log = fakeLog(bulb);
    CHECK(log.size() == 2);
    if (log.size() == 2) {
        CHECK(log[0]["r"].asInt() == 255 && log[0]["g"].asInt() == 128 && log[0]["b"].asInt() == 0);
        CHECK(log[0]["dimming"].asInt() == wiz::dimmingFor(200));
        CHECK(log[1]["state"].asBool() == false);
    }

    std::puts("a sequence switches a plug at half");
    {
        wiz::Device d("Tree", plug, "", 1, wiz::Device::Type::Switch, 0, g_port);
        d.start(nullptr, nullptr);
        uint8_t frame[4] = {0};
        d.resync();                       // a playlist starts:
        d.onFrame(frame, sizeof(frame));  // its first frame always sends, even off
        CHECK(waitFor([&] { return d.sender()->idle() && d.sender()->stats().delivered == 1; }));
        frame[0] = 126;
        d.onFrame(frame, sizeof(frame));  // still off
        frame[0] = 127;
        d.onFrame(frame, sizeof(frame));
        CHECK(waitFor([&] { return d.sender()->idle() && d.sender()->stats().delivered == 2; }));
        d.resync();
        d.onFrame(frame, sizeof(frame));  // a new playlist sends again
        CHECK(waitFor([&] { return d.sender()->idle() && d.sender()->stats().delivered == 3; }));
        d.stop();
    }
    log = fakeLog(plug);
    CHECK(log.size() == 3);
    if (log.size() == 3) {
        CHECK(log[0]["state"].asBool() == false && log[1]["state"].asBool() && log[2]["state"].asBool());
    }

    std::puts("frames before any playlist don't switch a device until they change");
    fakeLog(plug);
    {
        wiz::Device d("Tree", plug, "", 1, wiz::Device::Type::Switch, 0, g_port);
        d.start(nullptr, nullptr);
        uint8_t frame[1] = {0};
        for (int i = 0; i < 5; ++i) {
            d.onFrame(frame, sizeof(frame));
        }
        std::this_thread::sleep_for(100ms);
        CHECK(d.sender()->stats().sends == 0);
        frame[0] = 255;
        d.onFrame(frame, sizeof(frame));
        CHECK(waitFor([&] { return d.sender()->idle() && d.sender()->stats().delivered == 1; }));
        d.stop();
    }
    log = fakeLog(plug);
    CHECK(log.size() == 1 && log[0]["state"].asBool());

    std::puts("a primed sender doesn't refresh what it never sent");
    {
        std::atomic<int> sends{0};
        wiz::Sender::Timing t;
        t.refreshEvery = 30ms;
        wiz::Sender s([&](wiz::State, std::atomic<bool> const&) { ++sends; return true; }, t);
        s.start();
        s.prime(wiz::State::off());
        std::this_thread::sleep_for(120ms);
        CHECK(sends == 0);
    }

    std::puts("channels past the end of the frame are ignored");
    {
        wiz::Device d("", bulb, "", 15, wiz::Device::Type::RGB, 0, g_port);
        d.start(nullptr, nullptr);
        uint8_t frame[16] = {0};
        d.onFrame(frame, sizeof(frame));
        std::this_thread::sleep_for(50ms);
        CHECK(d.sender()->stats().sends == 0);
    }

    std::puts("a device that stops answering is reported lost");
    {
        fakeSet(bulb, "{\"silent\":true}");
        std::atomic<int> lost{0};
        wiz::Device d("", bulb, "a8bb50000001", 1, wiz::Device::Type::RGB, 0, g_port);
        d.start(nullptr, [&](wiz::Device&) { ++lost; });
        uint8_t frame[3] = {255, 0, 0};
        d.resync();
        d.onFrame(frame, sizeof(frame));
        CHECK(waitFor([&] { return lost >= 1; }, 5000ms));
        d.stop();
        fakeSet(bulb, "{\"silent\":false}");
    }
}

int main(int argc, char** argv) {
    protocolTests();
    senderTests();
    if (argc > 1) {
        g_port = static_cast<uint16_t>(std::atoi(argv[1]));
        networkTests();
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
