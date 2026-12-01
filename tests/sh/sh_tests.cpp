// Tests for the Smart Home core (src/sh) and the Kasa and WiZ drivers.
// run_sh_tests.sh starts the fake devices and runs this.
// Usage: sh_tests KASA_LEGACY_PORT KASA_TDP_PORT TAPO_HTTP_PORT WIZ_PORT

#include "../../src/drivers/KasaDriver.h"
#include "../../src/drivers/WizDriver.h"
#include "../../src/sh/Live.h"
#include "../../src/sh/Net.h"
#include "../../src/sh/Registry.h"
#include "../../src/wiz/WizSocket.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <thread>

using namespace std::chrono_literals;

// libfpp expects these from fppd.
std::atomic_int runMainFPPDLoop{ 1 };
std::atomic_int fppdStopSignalled{ 0 };

static int g_checks = 0, g_failures = 0;
#define CHECK(cond)                                                                \
    do {                                                                           \
        ++g_checks;                                                                \
        if (!(cond)) {                                                             \
            ++g_failures;                                                          \
            std::fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                          \
    } while (0)

static Json::Value parse(std::string const& s) {
    Json::Value v;
    Json::CharReaderBuilder b;
    std::unique_ptr<Json::CharReader> r(b.newCharReader());
    std::string e;
    r->parse(s.data(), s.data() + s.size(), &v, &e);
    return v;
}

static void rangesTests() {
    std::puts("address ranges");
    auto r = sh::parseRanges("192.168.1.0/30");
    CHECK(r.hosts == (std::vector<std::string>{ "192.168.1.1", "192.168.1.2" }) && r.error.empty());
    r = sh::parseRanges("10.0.0.20-22, 10.0.0.21 10.0.0.50-10.0.0.51");
    CHECK(r.hosts.size() == 5 && r.hosts[0] == "10.0.0.20" && r.hosts[4] == "10.0.0.51");
    CHECK(sh::parseRanges("10.0.0.0/8").error.find("too many") != std::string::npos);
    CHECK(!sh::parseRanges("kitchen").error.empty());
    CHECK(sh::parseRanges("10.10.13.0/24").hosts.size() == 254);
    CHECK(sh::formatMac("aa-bb-cc-00-00-01") == "AA:BB:CC:00:00:01" && sh::formatMac("abc").empty());
}

static void registryTests() {
    std::puts("migration from the TP-Link and WiZ plugins' files");
    std::string const dir = "/tmp/sh_reg_test";
    std::system(("rm -rf " + dir + " && mkdir -p " + dir).c_str());
    std::ofstream(dir + "/plugin.tplink.json")
        << R"([{"ip":"10.10.13.83","name":"Main Bedroom Switch","mac":"78:8C:B5:3E:2E:F9","startchannel":0,"devicetype":"kasaklapswitch","plugnumber":0},
               {"ip":"10.0.0.5","startchannel":101,"devicetype":"switch","plugnumber":2},
               {"ip":"10.0.0.6","startchannel":0,"devicetype":"light"},
               {"ip":"10.0.0.7","startchannel":0,"devicetype":"goveelight"},
               {"ip":"10.0.0.8","startchannel":0,"devicetype":"tasmotaswitch","plugnumber":1}])";
    std::ofstream(dir + "/plugin.wiz.json")
        << R"([{"ip":"10.0.1.11","mac":"a8bb50000001","name":"Porch","startchannel":1,"devicetype":"rgb","kelvin":0},
               {"ip":"10.0.1.12","name":"Tree","startchannel":0,"devicetype":"switch"}])";
    sh::Registry reg;
    CHECK(reg.migrate(dir + "/plugin.tplink.json", dir + "/plugin.wiz.json") == 7);
    CHECK(reg.devices.size() == 7);
    auto const* bed = reg.find("tplink:788cb53e2ef9");
    CHECK(bed && bed->kind == sh::Kind::Plug && bed->owner == sh::Owner::External &&
          bed->extra["protocol"].asString() == "klap" && bed->name == "Main Bedroom Switch");
    auto const* outlet = reg.find("tplink:10.0.0.5:2");
    CHECK(outlet && outlet->kind == sh::Kind::Outlet && outlet->owner == sh::Owner::Sequence && outlet->channelStart == 101);
    CHECK(reg.find("govee:10.0.0.7") && reg.find("govee:10.0.0.7")->kind == sh::Kind::LightRGB);
    CHECK(reg.find("tasmota:10.0.0.8:1") && reg.find("tasmota:10.0.0.8:1")->kind == sh::Kind::Outlet);
    auto const* porch = reg.find("wiz:a8bb50000001");
    CHECK(porch && porch->channelStart == 1 && porch->kind == sh::Kind::LightRGB && porch->mac == "A8:BB:50:00:00:01");
    CHECK(reg.find("wiz:10.0.1.12") && reg.find("wiz:10.0.1.12")->kind == sh::Kind::Plug);

    std::puts("save and load keep everything");
    reg.channelBase = 200;
    reg.scanRanges = "10.10.13.0/24";
    CHECK(reg.save(dir + "/plugin.smarthome.json"));
    sh::Registry back;
    CHECK(back.load(dir + "/plugin.smarthome.json"));
    CHECK(back.devices.size() == 7 && back.channelBase == 200 && back.scanRanges == "10.10.13.0/24");
    CHECK(back.find("tplink:10.0.0.5:2")->channelStart == 101);

    std::puts("channel allocation: first fit at the base, existing blocks never move, holes reused");
    sh::Registry a;
    a.channelBase = 1000;
    auto mk = [&](std::string id, sh::Kind k, unsigned start = 0) {
        sh::DeviceRecord d;
        d.id = id;
        d.brand = "x";
        d.kind = k;
        d.owner = sh::Owner::Sequence;
        d.channelStart = start;
        a.upsert(d);
    };
    mk("fixed", sh::Kind::Plug, 1004);  // pre-existing block at 1004
    mk("rgb1", sh::Kind::LightRGB);
    mk("plug1", sh::Kind::Plug);
    mk("rgb2", sh::Kind::LightRGB);
    CHECK(a.allocate() == 3);
    CHECK(a.find("rgb1")->channelStart == 1000);   // 1000-1002
    CHECK(a.find("plug1")->channelStart == 1003);  // fits in the hole before 1004
    CHECK(a.find("rgb2")->channelStart == 1005);
    CHECK(a.find("fixed")->channelStart == 1004);
    CHECK(a.overlaps().empty());
    CHECK(a.endChannel() == 1008);
    a.remove("rgb1");
    mk("plug2", sh::Kind::Plug);
    a.allocate();
    CHECK(a.find("plug2")->channelStart == 1000);  // the freed hole
    CHECK(a.find("rgb2")->channelStart == 1005);   // unchanged
    sh::Registry none;
    bool ok = true;
    sh::DeviceRecord d;
    d.id = "z";
    d.owner = sh::Owner::Sequence;
    none.upsert(d);
    CHECK(none.allocate(&ok) == 0 && !ok);  // no base chosen yet
    mk("clash", sh::Kind::LightRGB, 1006);
    CHECK(a.overlaps().size() == 2);
}

static void kasaTests(uint16_t legacy, uint16_t tdp, uint16_t tapoHttp) {
    std::puts("Kasa discovery (C++) finds a legacy strip with outlet names");
    sh::DiscoverContext ctx;
    ctx.broadcastTargets = { "127.0.0.1" };
    ctx.duration = 600ms;
    sh::KasaDriver legacyOnly(tplink::tapo::Credentials(), sh::KasaDriver::Ports{ legacy, 0, 0 });
    auto f = legacyOnly.discover(ctx);
    CHECK(f.size() == 1);
    if (!f.empty()) {
        CHECK(f[0].name == "Porch Strip" && f[0].model == "HS300(US)" && f[0].mac == "AA:BB:CC:00:00:01");
        CHECK(f[0].outletNames == (std::vector<std::string>{ "Tree", "Wreath", "" }));
        CHECK(f[0].kind == sh::Kind::Plug && f[0].extra["protocol"].asString() == "legacy");
    }

    std::puts("Kasa discovery: the TDP probe passes the fake's header, CRC and RSA key checks");
    sh::KasaDriver tdpOnly(tplink::tapo::Credentials(), sh::KasaDriver::Ports{ 1, tdp, 0 });
    ctx.sweep = { "127.0.0.1" };
    ctx.broadcastTargets = {};
    f = tdpOnly.discover(ctx);
    CHECK(f.size() == 1);
    if (!f.empty()) {
        CHECK(f[0].model == "P110(US)" && f[0].protocol == "KLAP" && f[0].mac == "AA:BB:CC:00:00:02");
        CHECK(f[0].kind == sh::Kind::Plug && f[0].extra["protocol"].asString() == "klap");
        CHECK(!f[0].note.empty());  // nothing answers KLAP on port 80 here, so the name is unknown and says why
    }

    std::puts("KLAP name lookup reads the nickname and a strip's outlets");
    auto const creds = tplink::tapo::Credentials::fromPassword("user@example.com", "s3cret!$ \"quoted\"");
    sh::KasaDriver k(creds);
    std::vector<sh::Found> one(1);
    one[0].brand = "tplink";
    one[0].ip = "127.0.0.1";
    one[0].extra["protocol"] = "klap";
    one[0].extra["deviceType"] = "SMART.TAPOPLUG";
    one[0].extra["httpPort"] = tapoHttp;
    k.lookupNames(one);
    CHECK(one[0].name == "Porch Strip \xe2\x9c\xa8");
    CHECK(one[0].outletNames == (std::vector<std::string>{ "Outlet 1", "Outlet 2", "Outlet 3" }));
    CHECK(one[0].note.empty());

    sh::KasaDriver wrong(tplink::tapo::Credentials::fromPassword("someone@else.com", "nope"));
    one[0].name.clear();
    one[0].note.clear();
    wrong.lookupNames(one);
    CHECK(one[0].name.empty() && one[0].note.find("Name unknown") == 0);
}

static void wizTests(uint16_t port) {
    std::puts("WiZ driver: discovery by sweep, kinds from module names");
    sh::WizDriver drv(port);
    sh::DiscoverContext ctx;
    ctx.broadcastTargets = { "127.255.255.255" };
    ctx.sweep = { "127.0.0.1", "127.0.0.2", "127.0.0.3" };
    ctx.duration = 600ms;
    auto f = drv.discover(ctx);
    CHECK(f.size() == 2);
    if (f.size() == 2) {
        CHECK(f[0].ip == "127.0.0.1" && f[0].kind == sh::Kind::LightRGB && f[0].mac == "A8:BB:50:00:00:01");
        CHECK(f[1].ip == "127.0.0.2" && f[1].kind == sh::Kind::Plug);
    }

    std::puts("a live WiZ bulb follows its channels through the shared sender");
    wiz::request("127.0.0.1", "{\"method\":\"test_log\"}", 300ms, 2, port);
    sh::DeviceRecord r;
    r.brand = "wiz";
    r.ip = "127.0.0.1";
    r.kind = sh::Kind::LightRGB;
    r.owner = sh::Owner::Sequence;
    r.channelStart = 2;
    r.id = r.makeId();
    {
        sh::Live live(r, drv.open(r));
        live.start(nullptr, nullptr);
        uint8_t frame[8] = { 0 };
        live.onFrame(frame, sizeof(frame));  // before any playlist: remembered only
        std::this_thread::sleep_for(100ms);
        CHECK(live.sender()->stats().sends == 0);
        frame[1] = 0;
        frame[2] = 255;
        frame[3] = 0;
        live.onFrame(frame, sizeof(frame));
        for (int i = 0; i < 100 && !(live.sender()->idle() && live.sender()->stats().delivered == 1); ++i) {
            std::this_thread::sleep_for(10ms);
        }
        CHECK(live.sender()->stats().delivered == 1);
        live.stop();
    }
    {
        // A device whose very first frame is already lit (added mid-show) is sent it.
        sh::Live live(r, drv.open(r));
        live.start(nullptr, nullptr);
        uint8_t frame[8] = { 0 };
        frame[1] = 0;
        frame[2] = 255;
        live.onFrame(frame, sizeof(frame));
        for (int i = 0; i < 100 && !(live.sender()->idle() && live.sender()->stats().delivered == 1); ++i) {
            std::this_thread::sleep_for(10ms);
        }
        CHECK(live.sender()->stats().delivered == 1);
        sh::Status const s = live.query();
        CHECK(s.online && s.on == 1);
        CHECK(live.apply(sh::State::off()));
        live.stop();
    }
    Json::Value const log = parse(wiz::request("127.0.0.1", "{\"method\":\"test_log\"}", 300ms, 2, port))["result"]["pilots"];
    CHECK(log.size() == 3 && log[0]["g"].asInt() == 255 && log[1]["g"].asInt() == 255 && log[2]["state"].asBool() == false);

    std::puts("an unanswered device reports offline");
    sh::DeviceRecord gone = r;
    gone.ip = "127.0.0.9";
    auto ep = drv.open(gone);
    CHECK(!ep->query().online);
}

// A device on TP-Link's newest login (TPAP): discovery says it can't be used
// yet and what to do, and a KLAP login attempt says the same.
static void tpapTests(uint16_t tdp, uint16_t http) {
    std::puts("Kasa: a TPAP device is reported as not supported yet, with what to do");
    sh::DiscoverContext ctx;
    ctx.duration = 600ms;
    ctx.sweep = { "127.0.0.1" };
    sh::KasaDriver d(tplink::tapo::Credentials(), sh::KasaDriver::Ports{ 1, tdp, 0 });
    auto f = d.discover(ctx);
    CHECK(f.size() == 1);
    if (!f.empty()) {
        CHECK(f[0].model == "P400M(US)" && f[0].protocol == "TPAP" && !f[0].supported);
        CHECK(f[0].kind == sh::Kind::Plug);
        CHECK(f[0].note.find("TPAP") != std::string::npos && f[0].note.find("Third-Party Compatibility") != std::string::npos);
    }
    auto c = tplink::tapo::Client::shared("127.0.0.1", tplink::tapo::Credentials::fromPassword("a@b.c", "x"), http);
    std::string reply, err;
    CHECK(!c->request("{\"system\":{\"get_sysinfo\":{}}}", reply, tplink::tapo::Options(), &err));
    CHECK(err.find("TPAP") != std::string::npos);
}

int main(int argc, char** argv) {
    rangesTests();
    registryTests();
    if (argc >= 5) {
        kasaTests(static_cast<uint16_t>(std::atoi(argv[1])), static_cast<uint16_t>(std::atoi(argv[2])),
                  static_cast<uint16_t>(std::atoi(argv[3])));
        wizTests(static_cast<uint16_t>(std::atoi(argv[4])));
    }
    if (argc >= 7) {
        tpapTests(static_cast<uint16_t>(std::atoi(argv[5])), static_cast<uint16_t>(std::atoi(argv[6])));
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
