// Tests for the Smart Home core (src/sh) and the Kasa and WiZ drivers.
// run_sh_tests.sh starts the fake devices and runs this.
// Usage: sh_tests KASA_LEGACY_PORT KASA_TDP_PORT TAPO_HTTP_PORT WIZ_PORT

#include "../../src/core/Klap.h"
#include "../../src/core/Tpap.h"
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

// TPAP's crypto against kasa-rs's known answers (crates/kasa-core/src/crypto,
// "independently calculated with Python"), so the C++ and the fake device
// can't simply agree with each other.
static std::string unhex(std::string const& h) {
    std::string out;
    for (size_t i = 0; i + 1 < h.size(); i += 2) {
        out += static_cast<char>(std::stoi(h.substr(i, 2), nullptr, 16));
    }
    return out;
}

static void tpapCryptoTests() {
    using namespace tplink::tpap;
    std::puts("TPAP: SPAKE2+ and AES-CCM give kasa-rs's known answers");
    std::string w0, w1;
    CHECK(deriveW0W1("test_password", "test_salt", 1000, w0, w1));
    CHECK(hexOf(w0) == "484f91d05fb7999ef5c77486a19c975eff51e1cb84acfd748d8f369fd9109512");
    ShareResult r;
    std::string err;
    CHECK(spake2pShare("test_password", "test_salt", 1000, std::string(32, '\x11'), std::string(32, '\x22'),
                       unhex("040687678d0527f892715286a71e0fb789e4ea7e48b1db38cc1cc454a88a48e2291b3e155312d00030b03"
                             "fd329371307328668809a17341a86eb8c15154172a9b2"),
                       r, &err, unhex("123456")));
    CHECK(hexOf(r.userShare) == "04c682853c89401aac37b56028bc32bf58c990cd3d73e63c116287f5513b06adc05ed6f28453fba7dc"
                                "af29d2c866fa747e23fd8f752ea4d470e4ba1fb86cfc49e2");
    CHECK(hexOf(r.userConfirm) == "b994298e0e998d0cd42e5ac45a02041d49d83e3baf524530b1ca6f333f7442cd");
    CHECK(hexOf(r.devConfirm) == "7fb9ba49c2de296073f4faa129fb82bc8e60d0da999b643d625b1c6ca62bc0f0");
    CHECK(hexOf(r.sharedKey) == "0d3a92dbfe879b6eacc0e16fa0bbb64b620b30f46fbd670111dc40e333a023e6");
    CHECK(!spake2pShare("p", "s", 10, std::string(32, '\0'), std::string(32, '\0'), "\x04 not a point", r, &err));

    SessionCipher c("aes_128_ccm", std::string(32, '\x42'));
    std::string ct, pt;
    CHECK(c.encrypt("{\"method\":\"get_device_info\"}", 7, ct));
    CHECK(hexOf(ct) == "abbc054120f949c204aaae3601077d1560d4daa10fdffd8028db036e60ae3361aaa7b9dc2c7f213857052b24");
    CHECK(c.decrypt(ct, 7, pt) && pt == "{\"method\":\"get_device_info\"}");
    ct[2] ^= 1;
    CHECK(!c.decrypt(ct, 7, pt));
    std::string framed;
    CHECK(c.frame("hello", 0x01020304, framed) && framed.substr(0, 4) == "\x01\x02\x03\x04");
    CHECK(c.unframe(framed, pt) && pt == "hello");
    CHECK(!SessionCipher("rot13", "k").ok());
    // python-kasa's password_shadow 2: sha1("password") as hex.
    CHECK(passwordShadow2(tplink::klap::sha1("password")) == "5baa61e4c9b93f3f0682250b6cf8331b7ee68fd8");

    tplink::tapo::Credentials a = tplink::tapo::Credentials::fromPassword("Me@Example.com", "pw");
    CHECK(a.mayOwn(hexOf(tplink::klap::md5("me@example.com"))) && a.mayOwn(""));
    CHECK(!a.mayOwn(hexOf(tplink::klap::md5("someone@else.com"))));
    CHECK(a.tpap.size() == 20 && tplink::tapo::Credentials::fromBase64("", "", tplink::klap::base64(a.tpap)).tpap == a.tpap);
}

static std::string const kTpapUser = "tpap@example.com";  // the account fake_tpap.py's device is in
static std::string const kTpapPass = "Tp4p pass!";

static Json::Value tpapState(uint16_t http) { return parse(sh::httpRequest("GET", "127.0.0.1", http, "/test/state").body); }
static void tpapSet(uint16_t http, std::string const& json) { sh::httpRequest("POST", "127.0.0.1", http, "/test/set", json); }
static void tpapReset(uint16_t http) { sh::httpRequest("POST", "127.0.0.1", http, "/test/reset", "{}"); }

// A KP125M on TP-Link's newest login (TPAP), from discovery to on and off.
static void tpapTests(uint16_t tdp, uint16_t http) {
    using tplink::tapo::Client;
    using tplink::tapo::Credentials;
    using tplink::tpap::hexOf;
    sh::DiscoverContext ctx;
    ctx.duration = 600ms;
    ctx.sweep = { "127.0.0.1" };

    std::puts("Kasa: a TPAP device without an account (or without its TPAP hash) asks for one");
    {
        sh::KasaDriver d(Credentials(), sh::KasaDriver::Ports{ 1, tdp, 0 });
        auto f = d.discover(ctx);
        CHECK(f.size() == 1);
        if (!f.empty()) {
            CHECK(f[0].model == "KP125M(US)" && f[0].protocol == "TPAP" && !f[0].supported);
            CHECK(f[0].kind == sh::Kind::Plug);
            CHECK(f[0].note.find("TPAP") != std::string::npos && f[0].note.find("Settings") != std::string::npos);
        }
        // An account saved by an older version has only the KLAP hashes.
        Credentials full = Credentials::fromPassword(kTpapUser, kTpapPass);
        Credentials old = Credentials::fromBase64(tplink::klap::base64(full.authV1), tplink::klap::base64(full.authV2));
        Client c("127.0.0.1", old, http);
        tplink::json::Value info;
        std::string err;
        CHECK(!c.call("get_device_info", "", info, tplink::tapo::Options(), &err));
        CHECK(c.usesTpap() && err.find("Settings") != std::string::npos);
    }

    std::puts("Kasa: with the account, a TPAP device is found, named and controlled");
    tpapReset(http);
    Credentials const creds = Credentials::fromPassword(kTpapUser, kTpapPass);
    {
        sh::KasaDriver d(creds, sh::KasaDriver::Ports{ 1, tdp, 0 });
        auto f = d.discover(ctx);
        CHECK(f.size() == 1);
        if (!f.empty()) {
            CHECK(f[0].supported && f[0].protocol == "TPAP" && f[0].extra["login"].asString() == "tpap");
            // The reply says port 80; the fake is elsewhere.
            f[0].extra["httpPort"] = http;
            f[0].note.clear();
            d.lookupNames(f);
            CHECK(f[0].name == "Garage Plug" && f[0].note.empty());
        }
        // Discovery said TPAP, so the KLAP handshake was never tried.
        CHECK(tpapState(http)["klap_tries"].asInt() == 0);
    }
    tpapReset(http);
    {
        auto c = Client::shared("127.0.0.1", creds, http);
        tplink::tapo::Options o;
        tplink::json::Value r;
        std::string err;
        CHECK(c->call("set_device_info", "{\"device_on\":true}", r, o, &err));
        CHECK(c->usesTpap() && tpapState(http)["device_on"].asBool());
        CHECK(c->call("get_device_info", "", r, o, &err));
        CHECK(r.member("device_on") && r.member("device_on")->text == "true");
        CHECK(c->call("set_device_info", "{\"device_on\":false}", r, o, &err));
        Json::Value st = tpapState(http);
        CHECK(!st["device_on"].asBool());
        // A KLAP try first (no hint here), then one login for all three requests.
        CHECK(st["klap_tries"].asInt() == 1 && st["shares"].asInt() == 1 && st["requests"].size() == 3);
        CHECK(st["requests"][0]["method"].asString() == "set_device_info" && st["requests"][0].isMember("terminal_uuid"));

        std::puts("TPAP: a dropped session logs in again");
        tpapSet(http, "{\"drop_session\":true}");
        CHECK(c->call("get_device_info", "", r, o, &err));
        CHECK(tpapState(http)["shares"].asInt() == 2);
        CHECK(!c->call("get_child_device_list", "{\"start_index\":0}", r, o, &err) && err.find("-1002") != std::string::npos);
    }

    std::puts("TPAP: a wrong password fails once, clearly, and isn't retried straight away");
    tpapReset(http);
    {
        Client c("127.0.0.1", Credentials::fromPassword(kTpapUser, "wrong"), http);
        tplink::json::Value r;
        std::string err, err2;
        CHECK(!c.call("get_device_info", "", r, tplink::tapo::Options(), &err));
        CHECK(err.find("password") != std::string::npos);
        CHECK(!c.call("get_device_info", "", r, tplink::tapo::Options(), &err2));
        CHECK(err2.find("not trying again") != std::string::npos);
        Json::Value st = tpapState(http);
        CHECK(st["shares"].asInt() == 1 && st["bad_shares"].asInt() == 1);
        // Nor by another client for the same device and account, as Discover makes.
        Client again("127.0.0.1", Credentials::fromPassword(kTpapUser, "wrong"), http);
        CHECK(!again.call("get_device_info", "", r, tplink::tapo::Options(), &err2));
        CHECK(err2.find("not trying again") != std::string::npos && tpapState(http)["shares"].asInt() == 1);
        // The right password isn't held up by the wrong one, and no message carries a hash or password.
        Client right("127.0.0.1", creds, http);
        CHECK(right.call("get_device_info", "", r, tplink::tapo::Options(), &err));
        std::string const wrongHash = tplink::klap::sha1("wrong");
        CHECK(err2.find("wrong\"") == std::string::npos && err2.find(hexOf(wrongHash)) == std::string::npos &&
              err2.find(tplink::klap::base64(wrongHash)) == std::string::npos);
    }

    std::puts("TPAP: devices the plugin can't log in to say why");
    tpapReset(http);
    {
        Credentials const other = Credentials::fromPassword("someone@else.com", kTpapPass);
        sh::KasaDriver d(other, sh::KasaDriver::Ports{ 1, tdp, 0 });
        auto f = d.discover(ctx);
        CHECK(f.size() == 1 && !f[0].supported && f[0].note.find("another TP-Link account") != std::string::npos);
        CHECK(tpapState(http)["registers"].asInt() == 0);
    }
    auto failsWith = [&](std::string const& setJson, char const* words) {
        tpapReset(http);
        tpapSet(http, setJson);
        Client c("127.0.0.1", creds, http);
        tplink::json::Value r;
        std::string err;
        CHECK(!c.call("get_device_info", "", r, tplink::tapo::Options(), &err));
        CHECK(err.find(words) != std::string::npos);
        if (err.find(words) == std::string::npos) {
            std::fprintf(stderr, "    got: %s\n", err.c_str());
        }
    };
    failsWith("{\"tls\":2}", "TLS (tls 2, with a TP-Link client certificate)");
    failsWith("{\"pake\":[0]}", "doesn't take the account password");
    failsWith("{\"passwd_id\":3}", "password_shadow 3");
    CHECK(tpapState(http)["shares"].asInt() == 0);
    failsWith("{\"stok\":\"a/ds HTTP/1.1\\r\\nX: y\"}", "malformed session id");
}

int main(int argc, char** argv) {
    rangesTests();
    registryTests();
    tpapCryptoTests();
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
