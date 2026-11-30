#pragma once

// A device as the running plugin holds it: its record, its brand's endpoint,
// its sender for sequence control, and what it last reported. Brand-neutral;
// the frame rules are the ones WiZ devices used (src/wiz/WizDevice.cpp).

#include "Device.h"
#include "Driver.h"
#include "Sender.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace sh {

class Live {
public:
    using LogFn = std::function<void(std::string const&)>;
    // Called on the sender thread after several unanswered sends.
    using LostFn = std::function<void(Live&)>;

    Live(DeviceRecord record, std::unique_ptr<Endpoint> endpoint);
    ~Live();

    Live(Live const&) = delete;
    Live& operator=(Live const&) = delete;

    // Starts sequence control when the device is sequence-owned with channels.
    void start(LogFn log, LostFn lost);
    void requestStop();
    void stop();

    // FPP's frame thread.
    void onFrame(uint8_t const* data, size_t frameSize);
    // A playlist is starting: its first frame is sent even if unchanged.
    void resync() { m_resync = true; }

    // Commands and the control page: runs on the caller's thread, one at a
    // time per device with the sender.
    bool apply(State const& s);
    bool white(int kelvin, int percent);
    bool scene(int id, int percent, int speed);
    bool level(int percent);
    Json::Value presets();
    Status query();

    DeviceRecord record() const;
    void setIp(std::string const& ip);
    // Takes over name, group, model and MAC (fields that don't change how the device is driven).
    void updateMeta(DeviceRecord const& r);
    std::string ip() const;
    std::string const& id() const { return m_id; }

    Status lastStatus() const;
    std::chrono::system_clock::time_point lastSeen() const;
    Sender const* sender() const { return m_sender.get(); }

    std::string describe() const;
    bool hasEndpoint() const { return m_endpoint != nullptr; }

private:
    void noteResult(bool ok);

    std::string const m_id;
    mutable std::mutex m_recordMutex;
    DeviceRecord m_record;
    std::unique_ptr<Endpoint> m_endpoint;
    std::mutex m_ioMutex;  // one exchange with the device at a time
    std::unique_ptr<Sender> m_sender;
    LogFn m_log;

    std::atomic<bool> m_resync{ false };
    bool m_primed = false;  // frame thread only
    unsigned m_start = 0;
    unsigned m_count = 0;
    Kind m_kind;
    bool m_streams = false;

    mutable std::mutex m_statusMutex;
    Status m_status;
    std::chrono::system_clock::time_point m_lastSeen{};
};

}  // namespace sh
