#pragma once

// One configured WiZ bulb or plug: where it is, which channels drive it, and
// its sender. Nothing here depends on FPP, so the tests drive it directly.

#include "WizProtocol.h"
#include "WizSender.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace wiz {

class Device {
public:
    enum class Type {
        RGB,     // 3 channels: red, green, blue
        White,   // 1 channel: brightness, at the configured colour temperature
        Switch,  // 1 channel: 127 or more is on
    };
    static Type typeFromConfig(std::string const& devicetype);  // "rgb"/"white"/"switch"
    static char const* typeName(Type t);
    static unsigned channelsFor(Type t);

    using LogFn = std::function<void(std::string const&)>;
    // Called from the sender thread when the device has stopped answering, so
    // the plugin can look for it again by MAC.
    using LostFn = std::function<void(Device&)>;

    Device(std::string name, std::string ip, std::string mac, unsigned startChannel, Type type, int kelvin,
           uint16_t port = kPort);
    ~Device();

    Device(Device const&) = delete;
    Device& operator=(Device const&) = delete;

    // Starts the sender when the device has a start channel.
    void start(LogFn log, LostFn lost);
    void stop();
    void requestStop();

    // FPP's frame thread: reads this device's channels from the frame.
    // `frameSize` is how many channels `data` holds.
    void onFrame(uint8_t const* data, size_t frameSize);
    // A playlist is starting: the next frame is sent even if unchanged.
    // Before the first resync, the first frame seen is only remembered, so
    // starting FPP doesn't switch devices off; a change after it is sent.
    void resync() { m_resync = true; }

    // Blocking one-off request (commands). True when the device answered
    // with success.
    bool send(std::string const& json, int tries = 3);

    std::string ip() const;
    void setIp(std::string const& ip);
    std::string const& mac() const { return m_mac; }
    std::string const& name() const { return m_name; }
    unsigned startChannel() const { return m_startChannel; }
    Type type() const { return m_type; }
    int kelvin() const { return m_kelvin; }
    bool isLight() const { return m_type != Type::Switch; }
    Sender const* sender() const { return m_sender.get(); }

    // The state the channels describe, for this device's type.
    State stateFor(uint8_t const* channels) const;

    std::string describe() const;

private:
    std::string m_name;
    mutable std::mutex m_ipMutex;
    std::string m_ip;
    std::string m_mac;
    unsigned m_startChannel;
    Type m_type;
    int m_kelvin;
    uint16_t m_port;
    std::atomic<bool> m_resync{false};
    bool m_primed = false;  // frame thread only
    std::unique_ptr<Sender> m_sender;
    LogFn m_log;
};

}  // namespace wiz
