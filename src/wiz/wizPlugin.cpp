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
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "Plugin.h"
#include "Plugins.h"
#include "common.h"
#include "fpphttp.h"
#include "log.h"
#include "settings.h"
#include "commands/Commands.h"
#include "fppversion_defines.h"

#include "WizDevice.h"
#include "WizProtocol.h"
#include "WizSocket.h"
#include "../SmartHomeParts.h"

using namespace std::chrono_literals;

namespace {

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

bool looksLikeIp(std::string const& s) {
    int dots = 0;
    for (char c : s) {
        if (c == '.') {
            ++dots;
        } else if (!std::isdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    return dots == 3;
}

std::string configFile() {
#if FPP_MAJOR_VERSION < 6
    return "/home/fpp/media/config/plugin.wiz.json";
#else
    return FPP_DIR_CONFIG("/plugin.wiz.json");
#endif
}

int argInt(std::vector<std::string> const& args, size_t i, int def) {
    if (i >= args.size() || args[i].empty()) {
        return def;
    }
    try {
        return std::stoi(args[i]);
    } catch (...) {
        return def;
    }
}

std::string argStr(std::vector<std::string> const& args, size_t i, std::string const& def = "") {
    return i < args.size() ? args[i] : def;
}

}  // namespace

class WizPlugin : public FPPPlugin {
public:
    WizPlugin() : FPPPlugin("fpp-plugin-smarthome-tools-wiz") {
        LogInfo(VB_PLUGIN, "Initializing WiZ Plugin\n");
        readConfig();
        registerCommands();
        m_finder = std::thread(&WizPlugin::finderLoop, this);
        // Devices with a known MAC are checked once at start, so one DHCP
        // moved while FPP was off is found before the first show.
        lookForMovedDevices();
    }

    ~WizPlugin() override {
        stopEverything();
    }

    // ---- FPP hooks --------------------------------------------------------

    std::function<bool()> shutdown() override {
        stopEverything();
        for (Command* c : m_commands) {
            CommandManager::INSTANCE.removeCommand(c);
            delete c;
        }
        m_commands.clear();
        // The toggle command sleeps up to 10 s before its second send.
        long long const until = GetTimeMS() + 12000;
        return [until]() { return GetTimeMS() >= until; };
    }

    void registerApis() override {
        FPPPlugins::registerPluginApi(
            "/WiZ",
            [this](const HttpRequestPtr&, std::function<void(const HttpResponsePtr&)>&& callback) {
                callback(makeStringResponse(statusJson(), 200, "application/json"));
            },
            { drogon::Get });
    }
    void unregisterApis() override { FPPPlugins::unregisterPluginApi("/WiZ"); }

    void modifySequenceData(int ms, uint8_t* seqData) override {
        for (auto& d : m_devices) {
            d->onFrame(seqData, FPPD_MAX_CHANNELS);
        }
    }

    void playlistCallback(const Json::Value& playlist, const std::string& action, const std::string& section,
                          int item) override {
        if (action == "start") {
            for (auto& d : m_devices) {
                d->resync();
            }
        }
    }

    // ---- commands ---------------------------------------------------------

    // A command's target: comma-separated IPs or configured names. Names match
    // case-insensitively, so playlists keep working when a bulb's IP changes.
    struct Target {
        std::string ip;
        wiz::Device* device = nullptr;
    };
    std::vector<Target> resolve(std::string const& targets) {
        std::vector<Target> out;
        for (auto const& raw : split(targets, ',')) {
            std::string const t = trim(raw);
            if (t.empty()) {
                continue;
            }
            wiz::Device* match = nullptr;
            for (auto& d : m_devices) {
                if ((!d->name().empty() && lower(d->name()) == lower(t)) || d->ip() == t) {
                    match = d.get();
                    break;
                }
            }
            if (match) {
                out.push_back({ match->ip(), match });
            } else if (looksLikeIp(t)) {
                out.push_back({ t, nullptr });
            } else {
                LogWarn(VB_PLUGIN, "WiZ: '%s' is not a configured device name or an IP address\n", t.c_str());
            }
        }
        return out;
    }

    // Sends to every target at once and waits for all of them, so ten bulbs
    // take as long as the slowest one, not ten times as long.
    void sendTo(std::vector<Target> const& targets, std::string const& json) {
        std::vector<std::thread> threads;
        for (auto const& t : targets) {
            threads.emplace_back([t, json]() {
                std::string const reply = wiz::request(t.ip, json, 300ms, 3, wiz::kPort);
                wiz::Reply const r = wiz::parseReply(reply);
                if (!r.parsed) {
                    LogWarn(VB_PLUGIN, "WiZ %s did not answer\n", t.ip.c_str());
                } else if (r.hasError) {
                    LogWarn(VB_PLUGIN, "WiZ %s refused the command: %s\n", t.ip.c_str(), r.errorMessage.c_str());
                }
            });
        }
        for (auto& th : threads) {
            th.join();
        }
    }

    std::vector<Target> all(bool lights) {
        std::vector<Target> out;
        for (auto& d : m_devices) {
            if (d->isLight() == lights) {
                out.push_back({ d->ip(), d.get() });
            }
        }
        return out;
    }

    class WizCommand : public Command {
    public:
        using Fn = std::function<void(std::vector<std::string> const&)>;
        WizCommand(std::string const& name, std::string const& description, Fn fn)
            : Command(name, description), m_fn(std::move(fn)) {}
        std::unique_ptr<Command::Result> run(const std::vector<std::string>& args) override {
            m_fn(args);
            return std::make_unique<Command::Result>(name + " done");
        }

    private:
        Fn m_fn;
    };

    void add(WizCommand* c) { m_commands.push_back(c); }

    static Command::CommandArg targetArg() {
        return Command::CommandArg("target", "string", "IPs or names (comma separated)");
    }
    static Command::CommandArg dimmingArg() {
        return Command::CommandArg("dimming", "int", "Brightness %").setRange(10, 100).setDefaultValue("100");
    }

    void registerCommands() {
        auto* c = new WizCommand("WiZ Set Light RGB", "Set WiZ lights to a colour", [this](auto const& a) {
            sendTo(resolve(argStr(a, 0)), wiz::setPilotRGB(argInt(a, 1, 255), argInt(a, 2, 255), argInt(a, 3, 255),
                                                           argInt(a, 4, 100)));
        });
        c->args.push_back(targetArg());
        c->args.push_back(Command::CommandArg("r", "int", "Red").setRange(0, 255).setDefaultValue("255"));
        c->args.push_back(Command::CommandArg("g", "int", "Green").setRange(0, 255).setDefaultValue("255"));
        c->args.push_back(Command::CommandArg("b", "int", "Blue").setRange(0, 255).setDefaultValue("255"));
        c->args.push_back(dimmingArg());
        add(c);

        c = new WizCommand("WiZ Set Light White", "Set WiZ lights to white", [this](auto const& a) {
            sendTo(resolve(argStr(a, 0)), wiz::setPilotWhite(argInt(a, 1, 2700), argInt(a, 2, 100)));
        });
        c->args.push_back(targetArg());
        c->args.push_back(Command::CommandArg("kelvin", "int", "Colour temperature (K)").setRange(2200, 6500).setDefaultValue("2700"));
        c->args.push_back(dimmingArg());
        add(c);

        size_t count = 0;
        char const* const* names = wiz::sceneNames(count);
        std::vector<std::string> scenes(names, names + count);
        c = new WizCommand("WiZ Set Light Scene", "Start one of a WiZ light's built-in scenes", [this](auto const& a) {
            int const id = wiz::sceneId(argStr(a, 1));
            if (id == 0) {
                LogWarn(VB_PLUGIN, "WiZ: unknown scene '%s'\n", argStr(a, 1).c_str());
                return;
            }
            sendTo(resolve(argStr(a, 0)), wiz::setPilotScene(id, argInt(a, 2, 100), argInt(a, 3, 100)));
        });
        c->args.push_back(targetArg());
        c->args.push_back(Command::CommandArg("scene", "string", "Scene").setContentList(scenes).setDefaultValue("Christmas"));
        c->args.push_back(dimmingArg());
        c->args.push_back(Command::CommandArg("speed", "int", "Speed %").setRange(10, 200).setDefaultValue("100"));
        add(c);

        c = new WizCommand("WiZ Set Light Off", "Turn WiZ lights off", [this](auto const& a) {
            sendTo(resolve(argStr(a, 0)), wiz::setPilotState(false));
        });
        c->args.push_back(targetArg());
        add(c);

        c = new WizCommand("WiZ Set Switch", "Turn WiZ plugs (or lights) on or off", [this](auto const& a) {
            sendTo(resolve(argStr(a, 0)), wiz::setPilotState(argStr(a, 1, "true") == "true"));
        });
        c->args.push_back(targetArg());
        c->args.push_back(Command::CommandArg("state", "bool", "On").setDefaultValue("true"));
        add(c);

        c = new WizCommand("WiZ Toggle Switch", "Turn WiZ plugs off, then on again", [this](auto const& a) {
            auto const targets = resolve(argStr(a, 0));
            sendTo(targets, wiz::setPilotState(false));
            std::this_thread::sleep_for(std::chrono::milliseconds(std::clamp(argInt(a, 1, 1000), 1, 10000)));
            sendTo(targets, wiz::setPilotState(true));
        });
        c->args.push_back(targetArg());
        c->args.push_back(Command::CommandArg("delay", "int", "Delay MS").setRange(1, 10000).setDefaultValue("1000"));
        add(c);

        c = new WizCommand("WiZ All Lights RGB", "Set every configured WiZ light to a colour", [this](auto const& a) {
            sendTo(all(true), wiz::setPilotRGB(argInt(a, 0, 255), argInt(a, 1, 255), argInt(a, 2, 255), argInt(a, 3, 100)));
        });
        c->args.push_back(Command::CommandArg("r", "int", "Red").setRange(0, 255).setDefaultValue("255"));
        c->args.push_back(Command::CommandArg("g", "int", "Green").setRange(0, 255).setDefaultValue("255"));
        c->args.push_back(Command::CommandArg("b", "int", "Blue").setRange(0, 255).setDefaultValue("255"));
        c->args.push_back(dimmingArg());
        add(c);

        c = new WizCommand("WiZ All Lights White", "Set every configured WiZ light to white", [this](auto const& a) {
            sendTo(all(true), wiz::setPilotWhite(argInt(a, 0, 2700), argInt(a, 1, 100)));
        });
        c->args.push_back(Command::CommandArg("kelvin", "int", "Colour temperature (K)").setRange(2200, 6500).setDefaultValue("2700"));
        c->args.push_back(dimmingArg());
        add(c);

        add(new WizCommand("WiZ All Lights Off", "Turn every configured WiZ light off",
                           [this](auto const&) { sendTo(all(true), wiz::setPilotState(false)); }));
        add(new WizCommand("WiZ All Switches On", "Turn every configured WiZ plug on",
                           [this](auto const&) { sendTo(all(false), wiz::setPilotState(true)); }));
        add(new WizCommand("WiZ All Switches Off", "Turn every configured WiZ plug off",
                           [this](auto const&) { sendTo(all(false), wiz::setPilotState(false)); }));

        for (Command* cmd : m_commands) {
            CommandManager::INSTANCE.addCommand(cmd);
        }
    }

    // ---- config -----------------------------------------------------------

    void readConfig() {
        Json::Value cfg;
        if (!LoadJsonFromFile(configFile(), cfg) || !cfg.isArray()) {
            LogInfo(VB_PLUGIN, "WiZ: no devices configured yet\n");
            return;
        }
        for (Json::ArrayIndex i = 0; i < cfg.size(); ++i) {
            Json::Value const& e = cfg[i];
            std::string const ip = trim(e.get("ip", "").asString());
            if (ip.empty()) {
                continue;
            }
            auto d = std::make_unique<wiz::Device>(e.get("name", "").asString(), ip, e.get("mac", "").asString(),
                                                   e.get("startchannel", 0).asUInt(),
                                                   wiz::Device::typeFromConfig(e.get("devicetype", "rgb").asString()),
                                                   e.get("kelvin", 0).asInt());
            LogInfo(VB_PLUGIN, "WiZ: added %s %s, start channel %u\n", wiz::Device::typeName(d->type()),
                    d->describe().c_str(), d->startChannel());
            d->start([](std::string const& msg) { LogInfo(VB_PLUGIN, "%s\n", msg.c_str()); },
                     [this](wiz::Device& lost) { deviceLost(lost); });
            m_devices.push_back(std::move(d));
        }
    }

    // Writes a device's new IP into plugin.wiz.json, so the config page and
    // the next start see it.
    void saveNewIp(std::string const& mac, std::string const& ip) {
        Json::Value cfg;
        if (!LoadJsonFromFile(configFile(), cfg) || !cfg.isArray()) {
            return;
        }
        bool changed = false;
        for (Json::ArrayIndex i = 0; i < cfg.size(); ++i) {
            if (wiz::normalizeMac(cfg[i].get("mac", "").asString()) == mac && cfg[i].get("ip", "").asString() != ip) {
                cfg[i]["ip"] = ip;
                changed = true;
            }
        }
        if (changed && !SaveJsonToFile(cfg, configFile(), "\t")) {
            LogWarn(VB_PLUGIN, "WiZ: could not save the new IP to %s\n", configFile().c_str());
        }
    }

    // ---- finding devices that moved ---------------------------------------

    // Sender threads call this when a device stops answering. It only wakes
    // the finder, which looks at most once every 30 s.
    void deviceLost(wiz::Device& d) {
        if (d.mac().empty()) {
            return;
        }
        lookForMovedDevices();
    }

    void lookForMovedDevices() {
        bool any = false;
        for (auto& d : m_devices) {
            any = any || !d->mac().empty();
        }
        if (!any) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(m_finderMutex);
            m_findWanted = true;
        }
        m_finderWake.notify_one();
    }

    void finderLoop() {
        std::unique_lock<std::mutex> lock(m_finderMutex);
        auto lastRun = std::chrono::steady_clock::now() - 1h;
        while (!m_finderStop) {
            m_finderWake.wait(lock, [this] { return m_finderStop || m_findWanted; });
            if (m_finderStop) {
                break;
            }
            auto const next = lastRun + 30s;
            if (std::chrono::steady_clock::now() < next) {
                m_finderWake.wait_until(lock, next, [this] { return m_finderStop.load(); });
                if (m_finderStop) {
                    break;
                }
            }
            m_findWanted = false;
            lastRun = std::chrono::steady_clock::now();
            lock.unlock();
            findMovedDevices();
            lock.lock();
        }
    }

    void findMovedDevices() {
        wiz::DiscoverOptions o;
        o.duration = 1500ms;
        o.fetchModule = false;
        auto const found = wiz::discover(o);
        for (auto& d : m_devices) {
            if (d->mac().empty()) {
                continue;
            }
            for (auto const& f : found) {
                if (f.mac == d->mac() && f.ip != d->ip()) {
                    LogInfo(VB_PLUGIN, "WiZ %s (%s) moved from %s to %s; using the new address\n",
                            d->name().c_str(), wiz::formatMac(f.mac).c_str(), d->ip().c_str(), f.ip.c_str());
                    d->setIp(f.ip);
                    saveNewIp(f.mac, f.ip);
                }
            }
        }
    }

    // ---- status -----------------------------------------------------------

    std::string statusJson() {
        Json::Value out(Json::arrayValue);
        for (auto& d : m_devices) {
            Json::Value v;
            v["name"] = d->name();
            v["ip"] = d->ip();
            v["mac"] = wiz::formatMac(d->mac());
            v["type"] = wiz::Device::typeName(d->type());
            v["startchannel"] = d->startChannel();
            if (auto const* s = d->sender()) {
                auto const st = s->stats();
                v["sends"] = st.sends;
                v["delivered"] = st.delivered;
                v["failed"] = st.failed;
                v["abandoned"] = st.abandoned;
            }
            out.append(v);
        }
        return SaveJsonToString(out);
    }

private:
    void stopEverything() {
        {
            std::lock_guard<std::mutex> lock(m_finderMutex);
            m_finderStop = true;
        }
        m_finderWake.notify_all();
        if (m_finder.joinable()) {
            m_finder.join();
        }
        for (auto& d : m_devices) {
            d->requestStop();
        }
        for (auto& d : m_devices) {
            d->stop();
        }
    }

    std::vector<std::unique_ptr<wiz::Device>> m_devices;
    std::vector<Command*> m_commands;

    std::thread m_finder;
    std::mutex m_finderMutex;
    std::condition_variable m_finderWake;
    std::atomic<bool> m_finderStop{ false };
    bool m_findWanted = false;
};

FPPPlugin* createWizPart() {
    return new WizPlugin();
}
