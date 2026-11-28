#pragma once

// UDP for WiZ: one request, one reply, with a timeout; and discovery by
// broadcast and by probing addresses one by one. POSIX sockets only, nothing
// from FPP.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace wiz {

// Sends `json` to ip:port and waits for a reply from that address, resending
// up to `tries` times, `timeout` apart. Returns the reply's text, or "" if the
// device never answered. Stops early when `cancel` turns true.
std::string request(std::string const& ip, std::string const& json, std::chrono::milliseconds timeout,
                    int tries, uint16_t port, std::atomic<bool> const* cancel = nullptr);

struct Found {
    std::string ip;
    std::string mac;         // normalized, 12 hex digits
    std::string moduleName;  // "" when the device didn't say
    std::string fwVersion;
    long homeId = 0;
    long roomId = 0;
};

struct DiscoverOptions {
    std::chrono::milliseconds duration{2000};
    // Where to broadcast. Empty means 255.255.255.255 and every interface's
    // own broadcast address.
    std::vector<std::string> broadcastTargets;
    // Addresses to probe one by one as well (for networks that drop
    // broadcasts, and other subnets).
    std::vector<std::string> sweep;
    uint16_t port = 38899;
    // Ask each device that answered for its getSystemConfig, so moduleName
    // (bulb or plug) is known.
    bool fetchModule = true;
};

// Finds WiZ devices. Sorted by IP.
std::vector<Found> discover(DiscoverOptions const& options);

// The broadcast address of each IPv4 interface (not loopback).
std::vector<std::string> interfaceBroadcasts();

}  // namespace wiz
