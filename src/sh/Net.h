#pragma once

// Network helpers shared by the drivers: address ranges, this box's own
// networks, and a small UDP "send to many, collect replies" loop.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace sh {

constexpr size_t kMaxSweep = 4096;  // a /20

struct Ranges {
    std::vector<std::string> hosts;
    std::string error;  // what was skipped, for the user
};

// "192.168.1.0/24, 10.0.0.20-80, 10.0.0.20-10.0.0.40, 10.0.5.7" -> hosts.
// CIDR ranges leave out the network and broadcast addresses.
Ranges parseRanges(std::string const& text);

// Every host of this box's IPv4 networks (a /24 around it for big ones),
// not counting itself.
std::vector<std::string> localSweepHosts();

// 255.255.255.255 plus each interface's broadcast address.
std::vector<std::string> broadcastTargets();

uint32_t ipValue(std::string const& ip);   // 0 if not an IPv4 address
bool isIPv4(std::string const& s);

// Sends `probes` (port, payload) to every target, a slice at a time, `rounds`
// times over `duration`, and hands every reply to `onReply(fromIp, fromPort,
// data)`. `onReply` may call `sendTo` to ask a device something more on the
// same socket. Binds `localPort` when non-zero (for protocols that answer to a
// fixed port, like Govee's 4002). Returns false if the socket can't be opened.
struct Probe {
    uint16_t port;
    std::string payload;
};
using SendTo = std::function<void(std::string const& ip, uint16_t port, std::string const& payload)>;
bool udpSweep(std::vector<std::string> const& targets, std::vector<Probe> const& probes,
              std::chrono::milliseconds duration, int rounds, uint16_t localPort,
              std::function<void(std::string const&, uint16_t, std::string const&, SendTo const&)> const& onReply,
              std::atomic<bool> const* cancel = nullptr, std::string const& multicastGroup = "");

// One UDP request to ip:port, waiting for the reply from that address; tries
// `tries` times, `timeout` apart. "" when nothing answered.
std::string udpRequest(std::string const& ip, uint16_t port, std::string const& payload,
                       std::chrono::milliseconds timeout, int tries, std::atomic<bool> const* cancel = nullptr);

// Fire-and-forget UDP datagram.
bool udpSend(std::string const& ip, uint16_t port, std::string const& payload);

// Minimal HTTP/1.1 client (no TLS): returns the status code (0 when the
// connection failed) and the body. Handles Content-Length and chunked replies.
struct HttpResult {
    int status = 0;
    std::string body;
};
HttpResult httpRequest(std::string const& method, std::string const& ip, uint16_t port, std::string const& path,
                       std::string const& body = "", std::string const& contentType = "application/json",
                       std::vector<std::string> const& headers = {},
                       std::chrono::milliseconds timeout = std::chrono::milliseconds(1500));

// Runs `fn(host)` for each host with up to `parallel` at once.
void forEachParallel(std::vector<std::string> const& hosts, size_t parallel,
                     std::function<void(std::string const&)> const& fn, std::atomic<bool> const* cancel = nullptr);

// A TCP request with a newline-terminated reply (Yeelight).
std::string tcpRequestLine(std::string const& ip, uint16_t port, std::string const& line,
                           std::chrono::milliseconds timeout);

}  // namespace sh
