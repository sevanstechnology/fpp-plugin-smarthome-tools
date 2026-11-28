// fpp-plugin-smarthome-tools: one FPP plugin made of two parts, the TP-Link
// part (Kasa, Tapo, Govee, Tasmota) and the WiZ part. FPP loads one plugin
// per directory, so this object is what FPP sees; it creates both parts and
// hands every FPP call on to each.

// Include drogon framework header before FPP headers to avoid
// macro conflicts between trantor's LOG_* macros and FPP's LogLevel enum
#include <drogon/HttpAppFramework.h>
#undef LOG_WARN
#undef LOG_INFO
#undef LOG_DEBUG

#include <fpp-pch.h>

#include <functional>
#include <memory>
#include <vector>

#include "Plugin.h"
#include "Plugins.h"
#include "log.h"

#include "SmartHomeParts.h"

class SmartHomeToolsPlugin : public FPPPlugin {
public:
    SmartHomeToolsPlugin() : FPPPlugin("fpp-plugin-smarthome-tools") {
        LogInfo(VB_PLUGIN, "Initializing Smart Home Tools Plugin\n");
        m_parts.emplace_back(createTPLinkPart());
        m_parts.emplace_back(createWizPart());
    }

    // The parts are destroyed in reverse order of creation.
    ~SmartHomeToolsPlugin() override {
        while (!m_parts.empty()) {
            m_parts.pop_back();
        }
    }

    // Both parts are asked to stop; FPP waits until both say they are done.
    std::function<bool()> shutdown() override {
        std::vector<std::function<bool()>> waits;
        for (auto& p : m_parts) {
            if (auto w = p->shutdown()) {
                waits.push_back(std::move(w));
            }
        }
        if (waits.empty()) {
            return nullptr;
        }
        return [waits]() {
            for (auto const& w : waits) {
                if (!w()) {
                    return false;
                }
            }
            return true;
        };
    }

    void registerApis() override {
        for (auto& p : m_parts) {
            p->registerApis();
        }
    }
    void unregisterApis() override {
        for (auto& p : m_parts) {
            p->unregisterApis();
        }
    }

    void modifySequenceData(int ms, uint8_t* seqData) override {
        for (auto& p : m_parts) {
            p->modifySequenceData(ms, seqData);
        }
    }
    void modifyChannelData(int ms, uint8_t* seqData) override {
        for (auto& p : m_parts) {
            p->modifyChannelData(ms, seqData);
        }
    }

    void playlistCallback(const Json::Value& playlist, const std::string& action, const std::string& section,
                          int item) override {
        for (auto& p : m_parts) {
            p->playlistCallback(playlist, action, section, item);
        }
    }
    void mediaCallback(const Json::Value& playlist, const MediaDetails& mediaDetails) override {
        for (auto& p : m_parts) {
            p->mediaCallback(playlist, mediaDetails);
        }
    }
    void eventCallback(const char* id, const char* impetus) override {
        for (auto& p : m_parts) {
            p->eventCallback(id, impetus);
        }
    }

private:
    std::vector<std::unique_ptr<FPPPlugin>> m_parts;
};

extern "C" {
FPPPlugin* createPlugin() {
    return new SmartHomeToolsPlugin();
}
}
