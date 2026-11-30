#pragma once

// The brands added in Smart Home Tools v2. All local, no cloud. Every driver
// takes its ports in the constructor so the tests can point it at fakes.
//
//   Govee     LAN API: scan on multicast 239.255.255.250:4001, replies to
//             port 4002, commands to 4003. Needs "LAN Control" on in the app.
//   LIFX      LAN protocol, binary UDP on 56700.
//   Twinkly   UDP 5555 discovery, HTTP /xled/v1 API, real-time pixel frames
//             on UDP 7777.
//   Shelly    HTTP: Gen1 (/shelly, /relay, /color) and Gen2+ (/rpc).
//   Tasmota   HTTP /cm?cmnd=...
//   Yeelight  SSDP on 239.255.255.250:1982, JSON over TCP 55443. Needs "LAN
//             Control" on; about 60 commands a minute at most.
//   WLED      mDNS _wled._tcp plus HTTP /json/info; JSON API for commands,
//             DDP (UDP 4048) per pixel for shows.

#include "../sh/Driver.h"

#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace sh {

void addNewDrivers(std::map<std::string, std::unique_ptr<Driver>>& drivers);

class GoveeDriver : public Driver {
public:
    struct Ports {
        uint16_t scan = 4001;
        uint16_t reply = 4002;
        uint16_t control = 4003;
        std::string group = "239.255.255.250";
    };
    GoveeDriver() = default;
    explicit GoveeDriver(Ports p) : m_ports(std::move(p)) {}
    std::string brand() const override { return "govee"; }
    std::string label() const override { return "Govee"; }
    std::vector<Found> discover(DiscoverContext const& ctx) override;
    std::unique_ptr<Endpoint> open(DeviceRecord const& d) override;
    // Govee answers to a fixed port, so only one exchange can listen at a time.
    static std::mutex& replyPortMutex();

private:
    Ports m_ports;
};

class LifxDriver : public Driver {
public:
    explicit LifxDriver(uint16_t port = 56700) : m_port(port) {}
    std::string brand() const override { return "lifx"; }
    std::string label() const override { return "LIFX"; }
    std::vector<Found> discover(DiscoverContext const& ctx) override;
    std::unique_ptr<Endpoint> open(DeviceRecord const& d) override;

    // Exposed for the tests.
    static std::string packet(uint16_t type, std::string const& payload, uint64_t target, bool tagged, bool ack,
                              bool res, uint8_t seq, uint32_t source = 0x53455653);
    static void rgbToHsbk(uint8_t r, uint8_t g, uint8_t b, uint16_t& h, uint16_t& s, uint16_t& v);

private:
    uint16_t m_port;
};

class TwinklyDriver : public Driver {
public:
    struct Ports {
        uint16_t discovery = 5555;
        uint16_t http = 80;
        uint16_t realtime = 7777;
    };
    TwinklyDriver() = default;
    explicit TwinklyDriver(Ports p) : m_ports(p) {}
    std::string brand() const override { return "twinkly"; }
    std::string label() const override { return "Twinkly"; }
    std::vector<Found> discover(DiscoverContext const& ctx) override;
    std::unique_ptr<Endpoint> open(DeviceRecord const& d) override;

private:
    Ports m_ports;
};

class ShellyDriver : public Driver {
public:
    explicit ShellyDriver(uint16_t httpPort = 80) : m_port(httpPort) {}
    std::string brand() const override { return "shelly"; }
    std::string label() const override { return "Shelly"; }
    std::vector<Found> discover(DiscoverContext const& ctx) override;
    std::unique_ptr<Endpoint> open(DeviceRecord const& d) override;

private:
    uint16_t m_port;
};

class TasmotaDriver : public Driver {
public:
    explicit TasmotaDriver(uint16_t httpPort = 80) : m_port(httpPort) {}
    std::string brand() const override { return "tasmota"; }
    std::string label() const override { return "Tasmota"; }
    std::vector<Found> discover(DiscoverContext const& ctx) override;
    std::unique_ptr<Endpoint> open(DeviceRecord const& d) override;

private:
    uint16_t m_port;
};

// Philips Hue: lights behind a Hue Bridge, through the bridge's local REST API
// (v1, HTTP). The bridge is found by SSDP or by asking each address for
// /api/config; it has to be paired once (press its link button, then Pair),
// which gives a username the plugin keeps. Each light is a device of its own
// (the record's ip/mac are the bridge's, its outlet the light's number).
// A bridge takes about 10 commands a second in all, so commands to one
// bridge are spaced 100 ms apart.
class HueDriver : public Driver {
public:
    explicit HueDriver(uint16_t httpPort = 80, uint16_t ssdpPort = 1900) : m_port(httpPort), m_ssdp(ssdpPort) {}
    std::string brand() const override { return "hue"; }
    std::string label() const override { return "Philips Hue"; }
    std::vector<Found> discover(DiscoverContext const& ctx) override;
    std::unique_ptr<Endpoint> open(DeviceRecord const& d) override;

    // Usernames by bridge MAC ("AA:BB:..."), as the plugin stores them.
    void setUser(std::string const& bridgeMac, std::string const& username);
    std::string user(std::string const& bridgeMac) const;
    // Asks the bridge for a username; works within 30 s of pressing its link
    // button. Gives back the username and the bridge's MAC.
    bool pair(std::string const& ip, std::string& username, std::string& mac, std::string& error);

    static void rgbToXy(uint8_t r, uint8_t g, uint8_t b, double& x, double& y);

private:
    uint16_t m_port;
    uint16_t m_ssdp;
    mutable std::mutex m_users;
    std::map<std::string, std::string> m_byMac;
};

class YeelightDriver : public Driver {
public:
    struct Ports {
        uint16_t ssdp = 1982;
        uint16_t control = 55443;
        std::string group = "239.255.255.250";
    };
    YeelightDriver() = default;
    explicit YeelightDriver(Ports p) : m_ports(std::move(p)) {}
    std::string brand() const override { return "yeelight"; }
    std::string label() const override { return "Yeelight"; }
    std::vector<Found> discover(DiscoverContext const& ctx) override;
    std::unique_ptr<Endpoint> open(DeviceRecord const& d) override;

private:
    Ports m_ports;
};

class WledDriver : public Driver {
public:
    struct Ports {
        uint16_t http = 80;
        uint16_t ddp = 4048;
        uint16_t mdns = 5353;
        std::string mdnsGroup = "224.0.0.251";  // "" sends to the context's broadcast targets (tests)
        bool avahi = true;                      // also read FPP's avahi cache
    };
    WledDriver() = default;
    explicit WledDriver(Ports p) : m_ports(std::move(p)) {}
    std::string brand() const override { return "wled"; }
    std::string label() const override { return "WLED"; }
    std::vector<Found> discover(DiscoverContext const& ctx) override;
    std::unique_ptr<Endpoint> open(DeviceRecord const& d) override;
    // A Found from a WLED's /json/info.
    static Found foundFromInfo(std::string const& ip, Json::Value const& info);

private:
    Ports m_ports;
};

}  // namespace sh
