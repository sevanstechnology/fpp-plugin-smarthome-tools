// fpp-plugin-smarthome-tools v2: one registry of smart home devices (any
// brand), driven from sequences and FPP commands, with a REST API for the
// plugin's page under /api/plugin-apis/SmartHome/.

// Include drogon framework header before FPP headers to avoid
// macro conflicts between trantor's LOG_* macros and FPP's LogLevel enum
#include <drogon/HttpAppFramework.h>
#undef LOG_WARN
#undef LOG_INFO
#undef LOG_DEBUG

#include <fpp-pch.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <pwd.h>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "Plugin.h"
#include "Plugins.h"
#include "common.h"
#include "fpphttp.h"
#include "log.h"
#include "settings.h"
#include "commands/Commands.h"
#include "channeloutput/ChannelOutput.h"
#include "fppversion_defines.h"

#include "core/TapoClient.h"
#include "drivers/KasaDriver.h"
#include "drivers/WizDriver.h"
#include "drivers/NewDrivers.h"
#include "sh/Live.h"
#include "sh/Net.h"
#include "sh/Registry.h"
#include "wiz/WizProtocol.h"
#include "wiz/WizSocket.h"

using namespace std::chrono_literals;
using sh::DeviceRecord;
using sh::Found;
using sh::Kind;
using sh::Live;
using sh::Owner;
using sh::State;

namespace {

std::string cfg(std::string const& name) { return FPP_DIR_CONFIG("/" + name); }

std::string trim(std::string const& s) {
    auto const b = s.find_first_not_of(" \t\r\n");
    auto const e = s.find_last_not_of(" \t\r\n");
    return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
}

std::string lower(std::string s) {
    for (auto& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::map<std::string, std::string> readSettingsFile(std::string const& path) {
    std::map<std::string, std::string> out;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        auto const eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string v = trim(line.substr(eq + 1));
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"') {
            v = v.substr(1, v.size() - 2);
        }
        out[trim(line.substr(0, eq))] = v;
    }
    return out;
}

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

std::string write(Json::Value const& v) {
    Json::StreamWriterBuilder b;
    b["indentation"] = "";
    return Json::writeString(b, v);
}

int argInt(std::vector<std::string> const& a, size_t i, int def) {
    if (i >= a.size() || a[i].empty()) {
        return def;
    }
    try {
        return std::stoi(a[i]);
    } catch (...) {
        return def;
    }
}
std::string argStr(std::vector<std::string> const& a, size_t i, std::string const& def = "") {
    return i < a.size() ? a[i] : def;
}

Json::Value foundToJson(Found const& f) {
    Json::Value v;
    v["brand"] = f.brand;
    v["kind"] = sh::kindName(f.kind);
    v["ip"] = f.ip;
    v["mac"] = f.mac;
    v["name"] = f.name;
    v["model"] = f.model;
    v["protocol"] = f.protocol;
    v["note"] = f.note;
    v["supported"] = f.supported;
    v["slow"] = f.slow;
    v["pixelCount"] = f.pixelCount;
    v["unit"] = f.unit;
    v["outletNames"] = Json::Value(Json::arrayValue);
    for (auto const& n : f.outletNames) {
        v["outletNames"].append(n);
    }
    v["extra"] = f.extra.isObject() ? f.extra : Json::Value(Json::objectValue);
    return v;
}

Found foundFromJson(Json::Value const& v) {
    Found f;
    f.brand = v.get("brand", "").asString();
    f.kind = sh::kindFromName(v.get("kind", "").asString());
    f.ip = v.get("ip", "").asString();
    f.mac = sh::formatMac(v.get("mac", "").asString());
    f.name = v.get("name", "").asString();
    f.model = v.get("model", "").asString();
    f.protocol = v.get("protocol", "").asString();
    f.pixelCount = v.get("pixelCount", 0).asInt();
    f.unit = v.get("unit", 0).asInt();
    f.supported = v.get("supported", true).asBool();
    f.slow = v.get("slow", false).asBool();
    if (v["outletNames"].isArray()) {
        for (auto const& n : v["outletNames"]) {
            f.outletNames.push_back(n.asString());
        }
    }
    f.extra = v["extra"].isObject() ? v["extra"] : Json::Value(Json::objectValue);
    return f;
}

// What makes two records need a different Live object (anything else, like
// the name or group, can change in place).
std::string controlKey(DeviceRecord const& d) {
    Json::Value e = d.extra;
    return d.brand + "|" + d.ip + "|" + sh::kindName(d.kind) + "|" + std::to_string(d.outlet) + "|" +
           (d.owner == Owner::Sequence ? "s" : "e") + "|" + std::to_string(d.channelStart) + "|" +
           std::to_string(d.kelvin) + "|" + std::to_string(d.pixelCount) + "|" + write(e);
}

// Every IPv4 address FPP's channel outputs send to (DDP, E1.31, ArtNet ...),
// so discovery can say when a device is already one of FPP's outputs.
void collectAddresses(Json::Value const& v, std::set<std::string>& out) {
    if (v.isObject()) {
        for (auto const& k : v.getMemberNames()) {
            Json::Value const& c = v[k];
            if (c.isString() && (k == "address" || k == "ip" || k == "host") && sh::isIPv4(c.asString())) {
                out.insert(c.asString());
            } else {
                collectAddresses(c, out);
            }
        }
    } else if (v.isArray()) {
        for (auto const& c : v) {
            collectAddresses(c, out);
        }
    }
}

std::set<std::string> fppOutputAddresses() {
    std::set<std::string> out;
    for (char const* f : { "co-universes.json", "co-other.json" }) {
        std::ifstream in(cfg(f));
        if (!in) {
            continue;
        }
        std::stringstream ss;
        ss << in.rdbuf();
        collectAddresses(parseJson(ss.str()), out);
    }
    return out;
}

// FPP reads from a sequence only the channels its outputs ask for. This
// output asks for the plugin's block (an entry of type
// "fpp-plugin-smarthome-tools" in co-other.json, kept by the plugin), so the
// devices get their channels on an FPP whose real outputs end below them.
// The data itself reaches the devices through modifySequenceData.
class SmartHomeOutput : public ChannelOutput {
public:
    SmartHomeOutput(unsigned start, unsigned count) : ChannelOutput(start, count) {}
    std::string GetOutputType() const override { return "Smart Home Tools"; }
    int SendData(unsigned char*) override { return m_channelCount; }
    void GetRequiredChannelRanges(const std::function<void(int, int)>& addRange) override {
        if (m_channelCount > 0) {
            addRange(m_startChannel, m_startChannel + m_channelCount - 1);
        }
    }
};

constexpr char const* kPluginName = "fpp-plugin-smarthome-tools";

}  // namespace

class SmartHomePlugin : public FPPPlugin {
public:
    SmartHomePlugin() : FPPPlugin(kPluginName) {
        LogInfo(VB_PLUGIN, "Initializing Smart Home Tools Plugin\n");
        readCredentials();
        m_drivers["tplink"] = std::make_unique<sh::KasaDriver>(m_credentials);
        m_drivers["wiz"] = std::make_unique<sh::WizDriver>();
        sh::addNewDrivers(m_drivers);
        loadRegistry();
        loadSecrets();
        rebuild();
        registerCommands();
        m_worker = std::thread(&SmartHomePlugin::workerLoop, this);
    }

    ~SmartHomePlugin() override { stopEverything(); }

    std::function<bool()> shutdown() override {
        stopEverything();
        for (Command* c : m_commands) {
            CommandManager::INSTANCE.removeCommand(c);
            delete c;
        }
        m_commands.clear();
        long long const until = GetTimeMS() + 12000;
        return [until]() { return GetTimeMS() >= until; };
    }

    // ---- frames -------------------------------------------------------------

    void modifySequenceData(int ms, uint8_t* seqData) override {
        auto snap = std::atomic_load(&m_live);
        for (auto& d : *snap) {
            d->onFrame(seqData, FPPD_MAX_CHANNELS);
        }
    }

    void playlistCallback(const Json::Value& playlist, const std::string& action, const std::string& section,
                          int item) override {
        if (action == "start") {
            auto snap = std::atomic_load(&m_live);
            for (auto& d : *snap) {
                d->resync();
            }
        }
    }

    // ---- registry and live devices -----------------------------------------

    void readCredentials() {
        auto s = readSettingsFile(cfg("plugin.fpp-plugin-smarthome-tools"));
        if (s["TapoAuthV2"].empty() && s["TapoAuthV1"].empty() && s["TapoAuthTpap"].empty()) {
            s = readSettingsFile(cfg("plugin.fpp-plugin-tplink"));
        }
        m_credentials = tplink::tapo::Credentials::fromBase64(s["TapoAuthV1"], s["TapoAuthV2"], s["TapoAuthTpap"]);
        m_credentials.username = s["TapoUsername"];
        if (m_credentials.empty() && !s["TapoPassword"].empty()) {
            m_credentials = tplink::tapo::Credentials::fromPassword(s["TapoUsername"], s["TapoPassword"]);
        }
    }

    void loadRegistry() {
        std::lock_guard<std::mutex> l(m_regMutex);
        if (!m_reg.load(cfg("plugin.smarthome.json"))) {
            int const n = m_reg.migrate(cfg("plugin.tplink.json"), cfg("plugin.wiz.json"));
            LogInfo(VB_PLUGIN, "Smart Home: created plugin.smarthome.json from %d earlier TP-Link/WiZ entries\n", n);
            m_reg.save(cfg("plugin.smarthome.json"));
        }
        // Existing installs get their channel output entry; FPP sets up its
        // outputs after loading plugins, so this start already uses it.
        syncOutputEntry(false);
    }

    void loadSecrets() {
        std::lock_guard<std::mutex> l(m_regMutex);
        if (auto* hue = dynamic_cast<sh::HueDriver*>(driver("hue"))) {
            Json::Value const& h = m_reg.secrets["hue"];
            if (h.isObject()) {
                for (auto const& mac : h.getMemberNames()) {
                    hue->setUser(mac, h[mac].asString());
                }
            }
        }
    }

    Json::Value pair(Json::Value const& b) {
        Json::Value v;
        auto* hue = dynamic_cast<sh::HueDriver*>(driver(b.get("brand", "hue").asString()));
        if (!hue) {
            v["error"] = "This brand doesn't pair";
            return v;
        }
        std::string user, mac, err;
        if (!hue->pair(b.get("ip", "").asString(), user, mac, err)) {
            v["error"] = err;
            return v;
        }
        {
            std::lock_guard<std::mutex> l(m_regMutex);
            m_reg.secrets["hue"][mac] = user;
            saveRegistry();
        }
        rebuild("hue");
        v["ok"] = true;
        v["mac"] = mac;
        return v;
    }

    // Caller holds m_regMutex.
    bool saveRegistry() {
        if (!m_reg.save(cfg("plugin.smarthome.json"))) {
            LogWarn(VB_PLUGIN, "Smart Home: could not save plugin.smarthome.json\n");
            return false;
        }
        syncOutputEntry();
        return true;
    }

    // ---- the channel output that makes FPP read the plugin's channels -------

    ChannelOutput* createChannelOutput(unsigned int startChannel, unsigned int channelCount) override {
        m_outStart = startChannel + 1;
        m_outCount = channelCount;
        LogInfo(VB_PLUGIN, "Smart Home: FPP reads channels %u-%u for the devices\n", m_outStart, m_outStart + channelCount - 1);
        return new SmartHomeOutput(startChannel, channelCount);
    }

    // The block the devices in shows use: 1-based start and count (0 = none).
    void wantedOutput(unsigned& start, unsigned& count) const {
        start = count = 0;
        unsigned lo = 0, hi = 0;
        for (auto const& d : m_reg.devices) {
            if (d.owner == Owner::Sequence && d.channelStart > 0 && d.channelCount() > 0) {
                lo = lo == 0 ? d.channelStart : std::min(lo, d.channelStart);
                hi = std::max(hi, d.channelStart + d.channelCount() - 1);
            }
        }
        if (lo > 0) {
            start = lo;
            count = hi - lo + 1;
        }
    }

    static Json::Value readOtherOutputs() {
        std::ifstream in(cfg("co-other.json"));
        if (!in) {
            return Json::Value();
        }
        std::stringstream ss;
        ss << in.rdbuf();
        return parseJson(ss.str());
    }
    // This plugin's entry in co-other.json (1-based; 0 = none).
    static void configuredOutput(Json::Value const& co, unsigned& start, unsigned& count) {
        start = count = 0;
        for (auto const& o : co["channelOutputs"]) {
            if (o.get("type", "").asString() == kPluginName && o.get("enabled", 1).asInt()) {
                start = o.get("startChannel", 0).asUInt();
                count = o.get("channelCount", 0).asUInt();
            }
        }
    }

    // Keeps one entry of the plugin's type in co-other.json covering the
    // devices' channels (none when no device is in shows). FPP picks a change
    // up when FPPD restarts, so a change raises FPP's "restart needed" flag.
    void syncOutputEntry(bool flagRestart = true) {
        unsigned ws, wc;
        wantedOutput(ws, wc);
        Json::Value co = readOtherOutputs();
        unsigned cs, cc;
        configuredOutput(co, cs, cc);
        if (cs == ws && cc == wc) {
            return;
        }
        if (!co.isObject()) {
            co = Json::Value(Json::objectValue);
        }
        Json::Value outs(Json::arrayValue);
        for (auto const& o : co["channelOutputs"]) {
            if (o.get("type", "").asString() != kPluginName) {
                outs.append(o);
            }
        }
        if (wc > 0) {
            Json::Value e;
            e["type"] = kPluginName;
            e["enabled"] = 1;
            e["startChannel"] = ws;
            e["channelCount"] = wc;
            e["description"] = "Smart Home Tools devices (kept by the plugin)";
            outs.append(e);
        }
        co["channelOutputs"] = outs;
        std::string const path = cfg("co-other.json");
        {
            std::ofstream out(path, std::ios::trunc);
            if (!out) {
                LogWarn(VB_PLUGIN, "Smart Home: could not write %s\n", path.c_str());
                return;
            }
            out << write(co);
        }
        if (struct passwd* pw = ::getpwnam("fpp")) {
            if (::chown(path.c_str(), pw->pw_uid, pw->pw_gid) != 0) {
                // not fatal: fppd reads it as root either way
            }
        }
        LogInfo(VB_PLUGIN, "Smart Home: channel output set to %u channels from %u; restart FPPD to apply\n", wc, ws);
        if (flagRestart && (wc != m_outCount || (wc > 0 && ws != m_outStart))) {
            setSetting("restartFlag", "1", true);
        }
    }

    sh::Driver* driver(std::string const& brand) {
        auto it = m_drivers.find(brand);
        return it == m_drivers.end() ? nullptr : it->second.get();
    }

    // Makes the live device list match the registry. Devices whose control
    // fields didn't change are kept as they are.
    // `reopenBrand`: reopen every device of that brand (e.g. after pairing).
    void rebuild(std::string const& reopenBrand = "") {
        std::vector<DeviceRecord> records;
        {
            std::lock_guard<std::mutex> l(m_regMutex);
            records = m_reg.devices;
        }
        std::lock_guard<std::mutex> rl(m_rebuildMutex);
        auto old = std::atomic_load(&m_live);
        std::map<std::string, std::shared_ptr<Live>> byId;
        for (auto& d : *old) {
            byId[d->id()] = d;
        }
        auto next = std::make_shared<std::vector<std::shared_ptr<Live>>>();
        std::set<Live*> kept;
        for (auto const& r : records) {
            auto it = byId.find(r.id);
            if (it != byId.end() && controlKey(it->second->record()) == controlKey(r) && it->second->hasEndpoint() &&
                r.brand != reopenBrand) {
                it->second->updateMeta(r);
                next->push_back(it->second);
                kept.insert(it->second.get());
                continue;
            }
            sh::Driver* drv = driver(r.brand);
            if (!drv) {
                LogWarn(VB_PLUGIN, "Smart Home: no driver for brand '%s' (%s)\n", r.brand.c_str(), r.ip.c_str());
                continue;
            }
            auto live = std::make_shared<Live>(r, drv->open(r));
            live->start([](std::string const& m) { LogInfo(VB_PLUGIN, "Smart Home: %s\n", m.c_str()); },
                        [this](Live& lost) { deviceLost(lost.id()); });
            next->push_back(live);
        }
        std::atomic_store(&m_live, std::shared_ptr<const std::vector<std::shared_ptr<Live>>>(next));
        // The frame thread may still hold the old list for one frame; the
        // worker lets go of replaced devices a few seconds later.
        std::lock_guard<std::mutex> gl(m_graveMutex);
        for (auto& d : *old) {
            if (!kept.count(d.get())) {
                d->requestStop();
                m_grave.push_back({ std::chrono::steady_clock::now(), d });
            }
        }
    }

    std::shared_ptr<Live> live(std::string const& id) {
        auto snap = std::atomic_load(&m_live);
        for (auto& d : *snap) {
            if (d->id() == id) {
                return d;
            }
        }
        return nullptr;
    }

    // ---- targets and control ------------------------------------------------

    // Names, ids, groups, IPs, "all", "lights", "plugs" (comma separated).
    std::vector<std::shared_ptr<Live>> resolve(std::string const& targets, std::vector<std::string>* unmatchedIps = nullptr) {
        std::vector<std::shared_ptr<Live>> out;
        std::set<Live*> seen;
        auto snap = std::atomic_load(&m_live);
        auto add = [&](std::shared_ptr<Live> const& d) {
            if (seen.insert(d.get()).second) {
                out.push_back(d);
            }
        };
        for (auto const& raw : split(targets, ',')) {
            std::string const t = lower(trim(raw));
            if (t.empty()) {
                continue;
            }
            bool matched = false;
            for (auto& d : *snap) {
                auto const r = d->record();
                bool const isPlug = r.kind == Kind::Plug || r.kind == Kind::Outlet;
                if (t == "all" || (t == "lights" && !isPlug) || (t == "plugs" && isPlug) || lower(r.name) == t ||
                    lower(r.id) == t || (!r.group.empty() && lower(r.group) == t) || r.ip == t) {
                    add(d);
                    matched = true;
                }
            }
            if (!matched) {
                if (sh::isIPv4(t) && unmatchedIps) {
                    unmatchedIps->push_back(t);
                } else {
                    LogWarn(VB_PLUGIN, "Smart Home: '%s' matches no device, group or IP\n", t.c_str());
                }
            }
        }
        return out;
    }

    // Runs `fn` on every device at once and waits; returns how many succeeded.
    // Starts a WLED preset given as a number ("3") or a name ("World of Color",
    // matched without regard to case against that WLED's own presets).
    static int presetId(Live& d, std::string const& which) {
        std::string const w = lower(trim(which));
        if (w.empty()) {
            return 0;
        }
        if (w.find_first_not_of("0123456789") == std::string::npos) {
            return std::atoi(w.c_str());
        }
        Json::Value const list = d.presets();
        if (list.isArray()) {
            for (auto const& p : list) {
                if (lower(p.get("name", "").asString()) == w) {
                    return p.get("id", 0).asInt();
                }
            }
        }
        return 0;
    }
    static bool startPreset(Live& d, std::string const& which, int percent) {
        if (d.record().brand != "wled") {
            return false;
        }
        int const id = presetId(d, which);
        if (id < 1) {
            LogWarn(VB_PLUGIN, "Smart Home: %s has no preset '%s'\n", d.record().name.c_str(), which.c_str());
            return false;
        }
        bool const ok = d.scene(id, percent, 100);
        if (ok) {
            d.query();  // so the page shows the preset it is now on
        }
        return ok;
    }
    Json::Value wledPresetNames() {
        std::vector<std::shared_ptr<Live>> wled;
        for (auto& d : *std::atomic_load(&m_live)) {
            if (d->record().brand == "wled" && d->lastStatus().online) {
                wled.push_back(d);
            }
        }
        std::vector<Json::Value> lists(wled.size());
        std::vector<std::thread> ts;
        for (size_t i = 0; i < wled.size(); ++i) {
            ts.emplace_back([&lists, &wled, i]() { lists[i] = wled[i]->presets(); });
        }
        for (auto& t : ts) {
            t.join();
        }
        // Ordered by preset number, each name once.
        std::map<int, std::vector<std::string>> byId;
        std::set<std::string> seen;
        for (auto const& l : lists) {
            if (!l.isArray()) {
                continue;
            }
            for (auto const& p : l) {
                byId[p.get("id", 0).asInt()].push_back(p.get("name", "").asString());
            }
        }
        Json::Value out(Json::arrayValue);
        for (auto const& kv : byId) {
            for (auto const& n : kv.second) {
                if (!n.empty() && seen.insert(lower(n)).second) {
                    out.append(n);
                }
            }
        }
        // Then the numbers, so a playlist entry saved with a number keeps it
        // when edited (FPP shows this list as a drop-down).
        for (auto const& kv : byId) {
            if (kv.first > 0) {
                out.append(std::to_string(kv.first));
            }
        }
        return out;
    }

    int each(std::vector<std::shared_ptr<Live>> const& devs, std::function<bool(Live&)> const& fn) {
        std::atomic<int> ok{ 0 };
        std::vector<std::thread> ts;
        for (auto const& d : devs) {
            ts.emplace_back([&ok, d, &fn]() {
                if (fn(*d)) {
                    ++ok;
                }
            });
        }
        for (auto& t : ts) {
            t.join();
        }
        return ok;
    }

    static State colorState(int r, int g, int b, int percent) {
        percent = std::clamp(percent, 0, 100);
        return State::rgb(static_cast<uint8_t>(r * percent / 100), static_cast<uint8_t>(g * percent / 100),
                          static_cast<uint8_t>(b * percent / 100));
    }

    bool toggle(Live& d) {
        int on = d.lastStatus().on;
        if (on < 0) {
            on = d.query().on;
        }
        return d.apply(on == 1 ? State::off() : State::on());
    }

    // Blinks a device so it can be found, then puts it back on or off.
    bool identify(Live& d) {
        sh::Status const before = d.query();
        if (!before.online) {
            return false;
        }
        bool const light = sh::isLight(d.record().kind);
        for (int i = 0; i < 3; ++i) {
            d.apply(State::off());
            std::this_thread::sleep_for(400ms);
            d.apply(light ? State::rgb(255, 0, 0) : State::on());
            std::this_thread::sleep_for(400ms);
        }
        return d.apply(before.on == 0 ? State::off() : (light ? State::on() : State::on()));
    }

    // ---- commands -----------------------------------------------------------

    class FnCommand : public Command {
    public:
        using Fn = std::function<std::string(std::vector<std::string> const&)>;
        FnCommand(std::string const& name, std::string const& desc, Fn fn) : Command(name, desc), m_fn(std::move(fn)) {}
        std::unique_ptr<Command::Result> run(const std::vector<std::string>& args) override {
            return std::make_unique<Command::Result>(m_fn(args));
        }

    private:
        Fn m_fn;
    };

    FnCommand* add(std::string const& name, std::string const& desc, FnCommand::Fn fn) {
        auto* c = new FnCommand(name, desc, std::move(fn));
        m_commands.push_back(c);
        return c;
    }

    static Command::CommandArg targetsArg() {
        return Command::CommandArg("targets", "string", "Devices, groups or IPs (comma separated; all, lights, plugs)");
    }
    static Command::CommandArg percentArg(char const* name = "brightness") {
        return Command::CommandArg(name, "int", "Brightness %").setRange(0, 100).setDefaultValue("100");
    }

    // A one-off endpoint for an IP the registry doesn't know (old commands).
    bool transient(std::string const& brand, std::string const& ip, Kind kind, int outlet, std::string const& protocol,
                   std::function<bool(sh::Endpoint&)> const& fn) {
        sh::Driver* drv = driver(brand);
        if (!drv) {
            return false;
        }
        DeviceRecord r;
        r.brand = brand;
        r.ip = ip;
        r.kind = kind;
        r.outlet = outlet;
        if (!protocol.empty()) {
            r.extra["protocol"] = protocol;
        }
        auto ep = drv->open(r);
        return ep && fn(*ep);
    }

    void registerCommands() {
        // Brand-neutral commands.
        auto* c = add("SmartHome Set", "Turn smart home devices on or off", [this](auto const& a) {
            std::string const st = lower(argStr(a, 1, "on"));
            auto devs = resolve(argStr(a, 0));
            int const n = each(devs, [&](Live& d) {
                return st == "toggle" ? toggle(d) : d.apply(st == "off" || st == "false" ? State::off() : State::on());
            });
            return std::to_string(n) + "/" + std::to_string(devs.size()) + " devices set";
        });
        c->args.push_back(targetsArg());
        c->args.push_back(Command::CommandArg("state", "string", "State").setContentList({ "on", "off", "toggle" }).setDefaultValue("on"));

        c = add("SmartHome Color", "Set smart lights to a colour", [this](auto const& a) {
            State const s = colorState(argInt(a, 1, 255), argInt(a, 2, 255), argInt(a, 3, 255), argInt(a, 4, 100));
            auto devs = resolve(argStr(a, 0));
            return std::to_string(each(devs, [&](Live& d) { return d.apply(s); })) + " set";
        });
        c->args.push_back(targetsArg());
        c->args.push_back(Command::CommandArg("r", "int", "Red").setRange(0, 255).setDefaultValue("255"));
        c->args.push_back(Command::CommandArg("g", "int", "Green").setRange(0, 255).setDefaultValue("255"));
        c->args.push_back(Command::CommandArg("b", "int", "Blue").setRange(0, 255).setDefaultValue("255"));
        c->args.push_back(percentArg());

        c = add("SmartHome White", "Set smart lights to white", [this](auto const& a) {
            int const k = argInt(a, 1, 2700), p = argInt(a, 2, 100);
            auto devs = resolve(argStr(a, 0));
            return std::to_string(each(devs, [&](Live& d) { return d.white(k, p); })) + " set";
        });
        c->args.push_back(targetsArg());
        c->args.push_back(Command::CommandArg("kelvin", "int", "Colour temperature (K)").setRange(2200, 6500).setDefaultValue("2700"));
        c->args.push_back(percentArg());

        size_t count = 0;
        char const* const* names = wiz::sceneNames(count);
        std::vector<std::string> scenes(names, names + count);
        c = add("SmartHome Scene", "Start a built-in scene (WiZ)", [this](auto const& a) {
            int const id = wiz::sceneId(argStr(a, 1));
            auto devs = resolve(argStr(a, 0));
            return std::to_string(each(devs, [&](Live& d) { return d.scene(id, argInt(a, 2, 100), argInt(a, 3, 100)); })) + " set";
        });
        c->args.push_back(targetsArg());
        c->args.push_back(Command::CommandArg("scene", "string", "Scene").setContentList(scenes).setDefaultValue("Christmas"));
        c->args.push_back(percentArg());
        c->args.push_back(Command::CommandArg("speed", "int", "Speed %").setRange(10, 200).setDefaultValue("100"));

        c = add("SmartHome WLED Preset", "Start a preset saved on WLED controllers", [this](auto const& a) {
            std::string const which = argStr(a, 1, "1");
            std::vector<std::shared_ptr<Live>> wled;
            for (auto& d : resolve(argStr(a, 0))) {
                if (d->record().brand == "wled") {
                    wled.push_back(d);
                }
            }
            return std::to_string(each(wled, [&](Live& d) { return startPreset(d, which, argInt(a, 2, 100)); })) + "/" +
                   std::to_string(wled.size()) + " WLED set";
        });
        c->args.push_back(targetsArg());
        // The editor lists the preset names saved on this FPP's WLEDs; a number
        // (1-250) also works, as in playlists saved before names were offered.
        c->args.push_back(Command::CommandArg("preset", "string", "Preset (name or number)")
                              .setContentListUrl("api/plugin-apis/SmartHome/wled/presets", true)
                              .setDefaultValue("1"));
        c->args.push_back(percentArg());

        add("SmartHome All Off", "Turn every smart home device off",
            [this](auto const&) { return std::to_string(each(resolve("all"), [](Live& d) { return d.apply(State::off()); })) + " off"; });
        add("SmartHome All On", "Turn every smart home device on",
            [this](auto const&) { return std::to_string(each(resolve("all"), [](Live& d) { return d.apply(State::on()); })) + " on"; });

        registerAliases();

        for (Command* cmd : m_commands) {
            CommandManager::INSTANCE.addCommand(cmd);
        }
    }

    // The commands the TP-Link and WiZ plugins had, so playlists keep working.
    void registerAliases() {
        auto tplinkType = [](std::string const& type, std::string& brand, std::string& protocol) {
            std::string const t = lower(type);
            brand = "tplink";
            protocol = "legacy";
            if (t.find("tasmota") != std::string::npos) {
                brand = "tasmota";
            } else if (t.find("govee") != std::string::npos) {
                brand = "govee";
            } else if (t.find("kasaklap") != std::string::npos || t.find("tapo") != std::string::npos) {
                protocol = "klap";
            }
        };
        // Known devices go through their Live object; unknown IPs get a one-off endpoint.
        auto onIps = [this](std::string const& ips, std::function<bool(Live&)> const& known,
                            std::function<void(std::string const&)> const& unknown) {
            std::vector<std::string> rest;
            auto devs = resolve(ips, &rest);
            each(devs, known);
            for (auto const& ip : rest) {
                unknown(ip);
            }
        };
        auto setSwitch = [this, tplinkType, onIps](std::string const& ips, bool on, int plug, std::string const& type) {
            std::string brand, protocol;
            tplinkType(type, brand, protocol);
            onIps(
                ips, [&](Live& d) { return d.record().outlet == plug ? d.apply(on ? State::on() : State::off()) : true; },
                [&](std::string const& ip) {
                    transient(brand, ip, plug > 0 ? Kind::Outlet : Kind::Plug, plug, protocol, [on](sh::Endpoint& e) {
                        std::atomic<bool> stop{ false };
                        return e.apply(on ? State::on() : State::off(), stop);
                    });
                });
        };

        auto* c = add("TPLink Set Switch", "Turn a TP-Link (or Tasmota) plug on or off", [setSwitch](auto const& a) {
            setSwitch(argStr(a, 0), argStr(a, 1, "true") == "true", argInt(a, 2, 0), argStr(a, 3, "tplink"));
            return std::string("TPLink Switch Set");
        });
        c->args.push_back(Command::CommandArg("IP", "string", "IP Address"));
        c->args.push_back(Command::CommandArg("state", "bool", "Set Switch On or Off").setDefaultValue("true"));
        c->args.push_back(Command::CommandArg("plug", "int", "Set Plug Number").setRange(0, 255).setDefaultValue("0"));
        c->args.push_back(Command::CommandArg("type", "string", "Switch Type").setContentList({ "tplink", "tasmota", "kasaklap" }).setDefaultValue("tplink"));

        c = add("TPLink Toggle Switch", "Turn a TP-Link plug off, then on", [setSwitch](auto const& a) {
            setSwitch(argStr(a, 0), false, argInt(a, 2, 0), argStr(a, 3, "tplink"));
            std::this_thread::sleep_for(std::chrono::milliseconds(std::clamp(argInt(a, 1, 100), 1, 10000)));
            setSwitch(argStr(a, 0), true, argInt(a, 2, 0), argStr(a, 3, "tplink"));
            return std::string("TPLink Switch Toggle");
        });
        c->args.push_back(Command::CommandArg("IP", "string", "IP Address"));
        c->args.push_back(Command::CommandArg("delay", "int", "Delay MS").setRange(1, 10000).setDefaultValue("100"));
        c->args.push_back(Command::CommandArg("plug", "int", "Set Plug Number").setRange(0, 255).setDefaultValue("0"));
        c->args.push_back(Command::CommandArg("type", "string", "Switch Type").setContentList({ "tplink", "tasmota", "kasaklap" }).setDefaultValue("tplink"));

        auto lightIps = [this, tplinkType, onIps](std::string const& ips, std::string const& type, State const& s) {
            std::string brand, protocol;
            tplinkType(type, brand, protocol);
            onIps(ips, [&](Live& d) { return d.apply(s); },
                  [&](std::string const& ip) {
                      transient(brand, ip, Kind::LightRGB, 0, protocol, [&s](sh::Endpoint& e) {
                          std::atomic<bool> stop{ false };
                          return e.apply(s, stop);
                      });
                  });
        };
        c = add("TPLink Set Light RGB", "Set a TP-Link (or Govee/Tasmota) light's colour", [lightIps](auto const& a) {
            lightIps(argStr(a, 0), argStr(a, 6, "tplink"),
                     State::rgb(static_cast<uint8_t>(argInt(a, 1, 255)), static_cast<uint8_t>(argInt(a, 2, 255)),
                                static_cast<uint8_t>(argInt(a, 3, 255))));
            return std::string("TPLink Light RGB Set");
        });
        c->args.push_back(Command::CommandArg("IP", "string", "IP Address"));
        for (char const* k : { "r", "g", "b" }) {
            c->args.push_back(Command::CommandArg(k, "int", k).setRange(0, 255).setDefaultValue("255"));
        }
        c->args.push_back(Command::CommandArg("color_temp", "int", "Color Temp").setRange(0, 9000).setDefaultValue("0"));
        c->args.push_back(Command::CommandArg("period", "int", "Delay in ms").setRange(0, 30000).setDefaultValue("0"));
        c->args.push_back(Command::CommandArg("type", "string", "Light Type").setContentList({ "tplink", "tasmota", "govee", "kasaklap" }).setDefaultValue("tplink"));

        c = add("TPLink Set Light Off", "Turn a TP-Link (or Govee/Tasmota) light off", [lightIps](auto const& a) {
            lightIps(argStr(a, 0), argStr(a, 1, "tplink"), State::off());
            return std::string("TPLink Light Off Set");
        });
        c->args.push_back(Command::CommandArg("IP", "string", "IP Address"));
        c->args.push_back(Command::CommandArg("type", "string", "Light Type").setContentList({ "tplink", "tasmota", "govee", "kasaklap" }).setDefaultValue("tplink"));

        auto allOf = [this](bool lights, State const& s) {
            each(resolve(lights ? "lights" : "plugs"), [&s](Live& d) { return d.apply(s); });
        };
        add("TPLink All Switches On", "Turn every plug on", [allOf](auto const&) { allOf(false, State::on()); return std::string("done"); });
        add("TPLink All Switches Off", "Turn every plug off", [allOf](auto const&) { allOf(false, State::off()); return std::string("done"); });
        add("TPLink All Lights Off", "Turn every light off", [allOf](auto const&) { allOf(true, State::off()); return std::string("done"); });

        // WiZ: targets were IPs or names already.
        auto wizOn = [this, onIps](std::string const& t, std::string const& json, std::function<bool(Live&)> const& known) {
            onIps(t, known, [json](std::string const& ip) { wiz::request(ip, json, 300ms, 3, wiz::kPort); });
        };
        c = add("WiZ Set Light RGB", "Set WiZ lights to a colour", [wizOn](auto const& a) {
            int const r = argInt(a, 1, 255), g = argInt(a, 2, 255), b = argInt(a, 3, 255), p = argInt(a, 4, 100);
            State const s = colorState(r, g, b, p);
            wizOn(argStr(a, 0), wiz::setPilotRGB(r, g, b, p), [s](Live& d) { return d.apply(s); });
            return std::string("done");
        });
        c->args.push_back(targetsArg());
        for (char const* k : { "r", "g", "b" }) {
            c->args.push_back(Command::CommandArg(k, "int", k).setRange(0, 255).setDefaultValue("255"));
        }
        c->args.push_back(Command::CommandArg("dimming", "int", "Brightness %").setRange(10, 100).setDefaultValue("100"));

        c = add("WiZ Set Light White", "Set WiZ lights to white", [wizOn](auto const& a) {
            int const k = argInt(a, 1, 2700), p = argInt(a, 2, 100);
            wizOn(argStr(a, 0), wiz::setPilotWhite(k, p), [k, p](Live& d) { return d.white(k, p); });
            return std::string("done");
        });
        c->args.push_back(targetsArg());
        c->args.push_back(Command::CommandArg("kelvin", "int", "Colour temperature (K)").setRange(2200, 6500).setDefaultValue("2700"));
        c->args.push_back(Command::CommandArg("dimming", "int", "Brightness %").setRange(10, 100).setDefaultValue("100"));

        size_t count = 0;
        char const* const* names = wiz::sceneNames(count);
        std::vector<std::string> scenes(names, names + count);
        c = add("WiZ Set Light Scene", "Start a WiZ scene", [wizOn](auto const& a) {
            int const id = wiz::sceneId(argStr(a, 1)), p = argInt(a, 2, 100), sp = argInt(a, 3, 100);
            if (id) {
                wizOn(argStr(a, 0), wiz::setPilotScene(id, p, sp), [id, p, sp](Live& d) { return d.scene(id, p, sp); });
            }
            return std::string("done");
        });
        c->args.push_back(targetsArg());
        c->args.push_back(Command::CommandArg("scene", "string", "Scene").setContentList(scenes).setDefaultValue("Christmas"));
        c->args.push_back(Command::CommandArg("dimming", "int", "Brightness %").setRange(10, 100).setDefaultValue("100"));
        c->args.push_back(Command::CommandArg("speed", "int", "Speed %").setRange(10, 200).setDefaultValue("100"));

        c = add("WiZ Set Light Off", "Turn WiZ lights off", [wizOn](auto const& a) {
            wizOn(argStr(a, 0), wiz::setPilotState(false), [](Live& d) { return d.apply(State::off()); });
            return std::string("done");
        });
        c->args.push_back(targetsArg());

        c = add("WiZ Set Switch", "Turn WiZ plugs (or lights) on or off", [wizOn](auto const& a) {
            bool const on = argStr(a, 1, "true") == "true";
            wizOn(argStr(a, 0), wiz::setPilotState(on), [on](Live& d) { return d.apply(on ? State::on() : State::off()); });
            return std::string("done");
        });
        c->args.push_back(targetsArg());
        c->args.push_back(Command::CommandArg("state", "bool", "On").setDefaultValue("true"));
    }

    // ---- discovery jobs -----------------------------------------------------

    struct Job {
        std::atomic<bool> done{ false };
        std::atomic<bool> cancel{ false };
        std::mutex m;
        std::vector<std::string> progress;
        std::vector<Found> found;
        std::string error;
        std::thread thread;
    };

    std::string startDiscovery(Json::Value const& req) {
        auto job = std::make_shared<Job>();
        std::string const id = std::to_string(++m_jobCounter);
        std::vector<std::string> brands;
        if (req["brands"].isArray()) {
            for (auto const& b : req["brands"]) {
                brands.push_back(b.asString());
            }
        }
        if (brands.empty()) {
            for (auto const& kv : m_drivers) {
                brands.push_back(kv.first);
            }
        }
        sh::DiscoverContext ctx;
        ctx.broadcastTargets = sh::broadcastTargets();
        std::string const ranges = req.get("ranges", "").asString();
        if (req.get("local", false).asBool()) {
            ctx.sweep = sh::localSweepHosts();
        }
        if (!trim(ranges).empty()) {
            sh::Ranges r = sh::parseRanges(ranges);
            job->error = r.error;
            for (auto& h : r.hosts) {
                if (std::find(ctx.sweep.begin(), ctx.sweep.end(), h) == ctx.sweep.end()) {
                    ctx.sweep.push_back(h);
                }
            }
            std::lock_guard<std::mutex> l(m_regMutex);
            m_reg.scanRanges = ranges;
            saveRegistry();
        }
        ctx.duration = ctx.sweep.empty() ? 2500ms : 4000ms;
        ctx.cancel = &job->cancel;
        Job* jp = job.get();
        ctx.progress = [jp](std::string const& s) {
            std::lock_guard<std::mutex> l(jp->m);
            jp->progress.push_back(s);
        };
        {
            std::lock_guard<std::mutex> l(m_jobsMutex);
            m_jobs[id] = job;
        }
        job->thread = std::thread([this, job, brands, ctx]() {
            std::vector<std::thread> ts;
            std::mutex fm;
            for (auto const& b : brands) {
                sh::Driver* drv = driver(b);
                if (!drv) {
                    continue;
                }
                ts.emplace_back([drv, &ctx, &fm, job]() {
                    auto f = drv->discover(ctx);
                    std::lock_guard<std::mutex> l(fm);
                    std::lock_guard<std::mutex> l2(job->m);
                    job->found.insert(job->found.end(), f.begin(), f.end());
                });
            }
            for (auto& t : ts) {
                t.join();
            }
            {
                std::lock_guard<std::mutex> l(job->m);
                std::sort(job->found.begin(), job->found.end(),
                          [](Found const& a, Found const& b) { return sh::ipValue(a.ip) < sh::ipValue(b.ip); });
                job->progress.push_back("Done");
            }
            job->done = true;
        });
        return id;
    }

    // How a found device relates to the registry.
    Json::Value matchJson(Found const& f) {
        Json::Value m;
        std::lock_guard<std::mutex> l(m_regMutex);
        std::string status = "new";
        Json::Value ids(Json::arrayValue);
        std::string movedFrom;
        for (auto const& d : m_reg.devices) {
            if (d.brand != f.brand) {
                continue;
            }
            if (f.unit > 0 && d.outlet != f.unit) {
                continue;  // another light on the same bridge
            }
            bool const sameMac = !f.mac.empty() && d.mac == f.mac;
            if (sameMac && d.ip != f.ip) {
                status = "moved";
                movedFrom = d.ip;
                ids.append(d.id);
            } else if (d.ip == f.ip && (sameMac || d.mac.empty() || f.mac.empty())) {
                if (status != "moved") {
                    status = "added";
                }
                ids.append(d.id);
            }
        }
        m["status"] = status;
        m["ids"] = ids;
        m["movedFrom"] = movedFrom;
        return m;
    }

    Json::Value jobJson(std::string const& id) {
        std::shared_ptr<Job> job;
        {
            std::lock_guard<std::mutex> l(m_jobsMutex);
            auto it = m_jobs.find(id);
            if (it == m_jobs.end()) {
                return Json::Value();
            }
            job = it->second;
        }
        Json::Value v;
        std::vector<Found> found;
        {
            std::lock_guard<std::mutex> l(job->m);
            v["done"] = job->done.load();
            v["error"] = job->error;
            v["progress"] = Json::Value(Json::arrayValue);
            for (auto const& p : job->progress) {
                v["progress"].append(p);
            }
            found = job->found;
        }
        v["found"] = Json::Value(Json::arrayValue);
        std::set<std::string> const outputs = fppOutputAddresses();
        for (auto const& f : found) {
            Json::Value j = foundToJson(f);
            j["match"] = matchJson(f);
            if (outputs.count(f.ip)) {
                j["fppOutput"] = true;
                std::string const n = "Already one of this FPP's channel outputs: leave it on Home / commands so shows don't drive it twice";
                j["note"] = j.get("note", "").asString().empty() ? n : j["note"].asString() + "; " + n;
            }
            v["found"].append(j);
        }
        return v;
    }

    // Adds found devices: one record per outlet for strips.
    Json::Value addFound(Json::Value const& req) {
        Json::Value added(Json::arrayValue);
        {
            std::lock_guard<std::mutex> l(m_regMutex);
            for (auto const& item : req["devices"]) {
                Found const f = foundFromJson(item);
                if (!f.supported) {
                    continue;
                }
                std::string const owner = item.get("owner", "external").asString();
                std::string const group = item.get("group", "").asString();
                std::string const name = item.get("name", f.name).asString();
                auto make = [&](int outlet, std::string const& n, Kind kind) {
                    DeviceRecord d;
                    d.brand = f.brand;
                    d.kind = kind;
                    d.ip = f.ip;
                    d.mac = f.mac;
                    d.name = n;
                    d.model = f.model;
                    d.outlet = outlet;
                    d.group = group;
                    d.owner = owner == "sequence" ? Owner::Sequence : Owner::External;
                    d.pixelCount = f.pixelCount;
                    d.kelvin = kind == Kind::LightWhite ? 2700 : 0;
                    d.extra = f.extra;
                    if (f.slow) {
                        d.extra["slow"] = true;
                    }
                    d.id = d.makeId();
                    if (!m_reg.find(d.id)) {
                        added.append(m_reg.upsert(d).id);
                    }
                };
                if (!f.outletNames.empty()) {
                    for (size_t i = 0; i < f.outletNames.size(); ++i) {
                        std::string const n = f.outletNames[i].empty() ? name + " " + std::to_string(i + 1) : f.outletNames[i];
                        make(static_cast<int>(i + 1), n, Kind::Outlet);
                    }
                } else {
                    make(f.unit, name, f.kind);
                }
            }
            m_reg.allocate();
            saveRegistry();
        }
        rebuild();
        Json::Value v;
        v["added"] = added;
        return v;
    }

    Json::Value updateDevice(std::string const& id, Json::Value const& b) {
        Json::Value v;
        {
            std::lock_guard<std::mutex> l(m_regMutex);
            DeviceRecord* d = m_reg.find(id);
            if (!d) {
                v["error"] = "no such device";
                return v;
            }
            if (b.isMember("name")) d->name = b["name"].asString();
            if (b.isMember("group")) d->group = b["group"].asString();
            if (b.isMember("ip") && sh::isIPv4(b["ip"].asString())) d->ip = b["ip"].asString();
            if (b.isMember("mac")) d->mac = sh::formatMac(b["mac"].asString());
            if (b.isMember("kelvin")) d->kelvin = b["kelvin"].asInt();
            if (b.isMember("kind")) d->kind = sh::kindFromName(b["kind"].asString());
            if (b.isMember("pixelCount")) d->pixelCount = b["pixelCount"].asInt();
            if (b.isMember("owner")) {
                d->owner = b["owner"].asString() == "sequence" ? Owner::Sequence : Owner::External;
                if (d->owner == Owner::External) {
                    d->channelStart = 0;  // its block becomes free
                }
            }
            if (b.isMember("channelStart")) d->channelStart = b["channelStart"].asUInt();
            m_reg.allocate();
            saveRegistry();
            v["device"] = d->toJson();
        }
        rebuild();
        return v;
    }

    // Sets a group's members in one save: {"name": "Porch", "ids": [...],
    // "from": "Old name"}. Devices in ids join `name`; devices in the old group
    // (`from`, or `name` when there is no from) that aren't in ids leave it. An
    // empty name with no ids deletes the group `from`.
    Json::Value setGroup(Json::Value const& b) {
        Json::Value v;
        std::string const name = trim(b.get("name", "").asString());
        std::string const from = b.isMember("from") ? b["from"].asString() : name;
        std::set<std::string> ids;
        for (auto const& i : b["ids"]) {
            ids.insert(i.asString());
        }
        if (name.empty() && !ids.empty()) {
            v["error"] = "the group needs a name";
            return v;
        }
        int changed = 0;
        {
            std::lock_guard<std::mutex> l(m_regMutex);
            for (auto& d : m_reg.devices) {
                std::string g = d.group;
                if (ids.count(d.id)) {
                    g = name;
                } else if (!from.empty() && d.group == from) {
                    g = "";
                }
                if (g != d.group) {
                    d.group = g;
                    ++changed;
                }
            }
            if (changed) {
                saveRegistry();
            }
        }
        if (changed) {
            rebuild();
        }
        v["ok"] = true;
        v["changed"] = changed;
        return v;
    }

    Json::Value devicesJson() {
        Json::Value v;
        std::vector<DeviceRecord> recs;
        {
            std::lock_guard<std::mutex> l(m_regMutex);
            recs = m_reg.devices;
            v["channelBase"] = m_reg.channelBase;
            v["scanRanges"] = m_reg.scanRanges;
            v["endChannel"] = m_reg.endChannel();
            unsigned ws, wc, cs, cc;
            wantedOutput(ws, wc);
            configuredOutput(readOtherOutputs(), cs, cc);
            v["fppReads"]["wantedStart"] = ws;
            v["fppReads"]["wantedCount"] = wc;
            v["fppReads"]["configuredStart"] = cs;
            v["fppReads"]["configuredCount"] = cc;
            v["fppReads"]["activeStart"] = m_outStart;
            v["fppReads"]["activeCount"] = m_outCount;
            v["overlaps"] = Json::Value(Json::arrayValue);
            for (auto const& o : m_reg.overlaps()) {
                v["overlaps"].append(o);
            }
        }
        v["devices"] = Json::Value(Json::arrayValue);
        for (auto const& r : recs) {
            Json::Value j = r.toJson();
            if (auto d = live(r.id)) {
                sh::Status const s = d->lastStatus();
                j["status"]["online"] = s.online;
                j["status"]["on"] = s.on;
                j["status"]["level"] = s.level;
                j["status"]["detail"] = s.detail;
                if (s.preset > 0) {
                    j["status"]["preset"] = s.preset;
                }
                auto const seen = d->lastSeen();
                j["status"]["lastSeen"] = seen.time_since_epoch().count() == 0
                                              ? Json::Value(0)
                                              : Json::Value(static_cast<Json::Int64>(std::chrono::duration_cast<std::chrono::seconds>(seen.time_since_epoch()).count()));
                j["status"]["movedFrom"] = r.extra.get("movedFrom", "").asString();
            }
            v["devices"].append(j);
        }
        v["brands"] = Json::Value(Json::arrayValue);
        for (auto const& kv : m_drivers) {
            Json::Value b;
            b["brand"] = kv.first;
            b["label"] = kv.second->label();
            v["brands"].append(b);
        }
        return v;
    }

    Json::Value control(Json::Value const& b) {
        std::string targets;
        if (b["ids"].isArray()) {
            for (auto const& i : b["ids"]) {
                targets += (targets.empty() ? "" : ",") + i.asString();
            }
        } else {
            targets = b.get("targets", "").asString();
        }
        std::string const action = b.get("action", "on").asString();
        auto devs = resolve(targets);
        int ok = 0;
        if (action == "on" || action == "off") {
            ok = each(devs, [&](Live& d) { return d.apply(action == "on" ? State::on() : State::off()); });
        } else if (action == "toggle") {
            ok = each(devs, [&](Live& d) { return toggle(d); });
        } else if (action == "color") {
            State const s = colorState(b.get("r", 255).asInt(), b.get("g", 255).asInt(), b.get("b", 255).asInt(), b.get("level", 100).asInt());
            ok = each(devs, [&](Live& d) { return d.apply(s); });
        } else if (action == "level") {
            int const p = b.get("level", 100).asInt();
            ok = each(devs, [&](Live& d) { return d.level(p); });
        } else if (action == "white") {
            ok = each(devs, [&](Live& d) { return d.white(b.get("kelvin", 2700).asInt(), b.get("level", 100).asInt()); });
        } else if (action == "identify") {
            ok = each(devs, [&](Live& d) { return identify(d); });
        } else if (action == "preset") {
            // By number ("preset": 3) or by name ("preset": "World of Color"),
            // which each WLED looks up in its own presets.
            Json::Value const pv = b.get("preset", 0);
            std::string const which = pv.isString() ? pv.asString() : std::to_string(pv.asInt());
            int const p = b.get("level", 100).asInt();
            ok = each(devs, [&](Live& d) { return startPreset(d, which, p); });
        } else if (action == "refresh") {
            ok = each(devs, [&](Live& d) { return d.query().online; });
        }
        Json::Value v;
        v["ok"] = ok;
        v["total"] = static_cast<int>(devs.size());
        return v;
    }

    // ---- HTTP API -------------------------------------------------------------

    void registerApis() override {
        FPPPlugins::registerPluginApi(
            "/SmartHome",
            [this](const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& callback) {
                int code = 200;
                std::string body;
                try {
                    body = handle(req, code);
                } catch (std::exception const& e) {
                    code = 500;
                    Json::Value v;
                    v["error"] = e.what();
                    body = write(v);
                }
                callback(makeStringResponse(body, code, "application/json"));
            },
            { drogon::Get, drogon::Post, drogon::Delete }, true);
    }
    void unregisterApis() override { FPPPlugins::unregisterPluginApi("/SmartHome"); }

    std::string handle(HttpRequestPtr const& req, int& code) {
        std::string path = req->getPath();
        auto const at = path.find("/SmartHome");
        path = at == std::string::npos ? "" : path.substr(at + 10);
        while (!path.empty() && path.back() == '/') {
            path.pop_back();
        }
        auto parts = split(path, '/');
        parts.erase(std::remove(parts.begin(), parts.end(), std::string()), parts.end());
        bool const post = req->method() == drogon::Post;
        bool const del = req->method() == drogon::Delete;
        Json::Value const b = parseJson(std::string(req->getBody()));
        auto nf = [&code]() {
            code = 404;
            return std::string("{\"error\":\"not found\"}");
        };
        if (parts.empty() || parts[0] == "devices") {
            if (post) {
                return write(addFound(b));
            }
            return write(devicesJson());
        }
        if (parts[0] == "device" && parts.size() >= 2) {
            if (del) {
                {
                    std::lock_guard<std::mutex> l(m_regMutex);
                    m_reg.remove(parts[1]);
                    saveRegistry();
                }
                rebuild();
                return "{\"ok\":true}";
            }
            if (post) {
                return write(updateDevice(parts[1], b));
            }
            if (parts.size() >= 3 && parts[2] == "presets") {
                auto d = live(parts[1]);
                if (!d) {
                    return nf();
                }
                Json::Value v;
                v["presets"] = d->presets();
                return write(v);
            }
            return nf();
        }
        if (parts[0] == "control" && post) {
            return write(control(b));
        }
        if (parts[0] == "group" && post) {
            return write(setGroup(b));
        }
        if (parts[0] == "wled" && parts.size() >= 2 && parts[1] == "presets") {
            // Every preset name saved on the WLEDs that answer, for FPP's command
            // editor: a plain JSON array of names.
            return write(wledPresetNames());
        }
        if (parts[0] == "discover") {
            if (post) {
                Json::Value v;
                v["job"] = startDiscovery(b);
                return write(v);
            }
            if (parts.size() >= 2) {
                Json::Value v = jobJson(parts[1]);
                return v.isNull() ? nf() : write(v);
            }
            return nf();
        }
        if (parts[0] == "settings" && post) {
            {
                std::lock_guard<std::mutex> l(m_regMutex);
                if (b.isMember("channelBase")) {
                    m_reg.channelBase = b["channelBase"].asUInt();
                }
                if (b.isMember("scanRanges")) {
                    m_reg.scanRanges = b["scanRanges"].asString();
                }
                m_reg.allocate();
                saveRegistry();
            }
            rebuild();
            return write(devicesJson());
        }
        if (parts[0] == "pair" && post) {
            return write(pair(b));
        }
        if (parts[0] == "credentials" && post) {
            // The page saved a new Kasa/Tapo account (as hashes) in the plugin settings.
            readCredentials();
            if (auto* k = dynamic_cast<sh::KasaDriver*>(driver("tplink"))) {
                k->setCredentials(m_credentials);
            }
            return "{\"ok\":true}";
        }
        return nf();
    }

    // ---- background: health, moved devices, retired devices ------------------

    void deviceLost(std::string const& id) {
        std::lock_guard<std::mutex> l(m_workerMutex);
        m_lost.insert(id);
        m_workerWake.notify_one();
    }

    void workerLoop() {
        auto nextPoll = std::chrono::steady_clock::now() + 5s;
        auto lastHeal = std::chrono::steady_clock::now() - 1h;
        while (!m_stop) {
            {
                std::unique_lock<std::mutex> l(m_workerMutex);
                m_workerWake.wait_for(l, 2s, [this] { return m_stop.load() || !m_lost.empty(); });
            }
            if (m_stop) {
                break;
            }
            {
                std::lock_guard<std::mutex> gl(m_graveMutex);
                auto const cutoff = std::chrono::steady_clock::now() - 3s;
                while (!m_grave.empty() && m_grave.front().first < cutoff) {
                    m_grave.pop_front();
                }
            }
            auto const now = std::chrono::steady_clock::now();
            if (now >= nextPoll) {
                nextPoll = now + 60s;
                auto snap = std::atomic_load(&m_live);
                std::vector<std::shared_ptr<Live>> all(snap->begin(), snap->end());
                std::vector<std::string> ids;
                for (auto& d : all) {
                    ids.push_back(d->id());
                }
                sh::forEachParallel(ids, 8, [&](std::string const& id) {
                    if (auto d = live(id)) {
                        if (!d->query().online && !d->record().mac.empty()) {
                            std::lock_guard<std::mutex> l(m_workerMutex);
                            m_lost.insert(id);
                        }
                    }
                }, &m_stop);
            }
            std::set<std::string> lost;
            {
                std::lock_guard<std::mutex> l(m_workerMutex);
                if (!m_lost.empty() && std::chrono::steady_clock::now() - lastHeal > 30s) {
                    lost.swap(m_lost);
                }
            }
            if (!lost.empty()) {
                lastHeal = std::chrono::steady_clock::now();
                heal(lost);
            }
        }
    }

    // Looks for lost devices by MAC, on the brands they belong to.
    void heal(std::set<std::string> const& ids) {
        std::set<std::string> brands;
        std::map<std::string, std::string> macToId;
        std::string ranges;
        {
            std::lock_guard<std::mutex> l(m_regMutex);
            ranges = m_reg.scanRanges;
            for (auto const& id : ids) {
                if (auto const* d = m_reg.find(id)) {
                    if (!d->mac.empty()) {
                        brands.insert(d->brand);
                        macToId[d->brand + d->mac] = id;
                    }
                }
            }
        }
        if (brands.empty()) {
            return;
        }
        sh::DiscoverContext ctx;
        ctx.broadcastTargets = sh::broadcastTargets();
        ctx.sweep = sh::parseRanges(ranges).hosts;
        ctx.duration = 2000ms;
        ctx.cancel = &m_stop;
        bool changed = false;
        for (auto const& b : brands) {
            sh::Driver* drv = driver(b);
            if (!drv) {
                continue;
            }
            for (auto const& f : drv->discover(ctx)) {
                std::lock_guard<std::mutex> l(m_regMutex);
                for (auto& d : m_reg.devices) {
                    if (d.brand == f.brand && !f.mac.empty() && d.mac == f.mac && d.ip != f.ip) {
                        LogInfo(VB_PLUGIN, "Smart Home: %s (%s) moved from %s to %s; using the new address\n",
                                d.name.c_str(), d.mac.c_str(), d.ip.c_str(), f.ip.c_str());
                        d.extra["movedFrom"] = d.ip;
                        d.ip = f.ip;
                        changed = true;
                    }
                }
            }
        }
        if (changed) {
            {
                std::lock_guard<std::mutex> l(m_regMutex);
                saveRegistry();
            }
            rebuild();
        }
    }

private:
    void stopEverything() {
        m_stop = true;
        m_workerWake.notify_all();
        if (m_worker.joinable()) {
            m_worker.join();
        }
        {
            std::lock_guard<std::mutex> l(m_jobsMutex);
            for (auto& kv : m_jobs) {
                kv.second->cancel = true;
            }
            for (auto& kv : m_jobs) {
                if (kv.second->thread.joinable()) {
                    kv.second->thread.join();
                }
            }
            m_jobs.clear();
        }
        auto snap = std::atomic_load(&m_live);
        for (auto& d : *snap) {
            d->requestStop();
        }
        for (auto& d : *snap) {
            d->stop();
        }
        std::lock_guard<std::mutex> gl(m_graveMutex);
        m_grave.clear();
    }

    tplink::tapo::Credentials m_credentials;
    std::map<std::string, std::unique_ptr<sh::Driver>> m_drivers;

    std::mutex m_regMutex;
    sh::Registry m_reg;
    unsigned m_outStart = 0, m_outCount = 0;  // the channel output FPP created for us (1-based)

    std::mutex m_rebuildMutex;
    std::shared_ptr<const std::vector<std::shared_ptr<Live>>> m_live =
        std::make_shared<const std::vector<std::shared_ptr<Live>>>();
    std::mutex m_graveMutex;
    std::deque<std::pair<std::chrono::steady_clock::time_point, std::shared_ptr<Live>>> m_grave;

    std::vector<Command*> m_commands;

    std::mutex m_jobsMutex;
    std::map<std::string, std::shared_ptr<Job>> m_jobs;
    std::atomic<int> m_jobCounter{ 0 };

    std::thread m_worker;
    std::mutex m_workerMutex;
    std::condition_variable m_workerWake;
    std::set<std::string> m_lost;
    std::atomic<bool> m_stop{ false };
};

extern "C" {
FPPPlugin* createPlugin() {
    return new SmartHomePlugin();
}
}
