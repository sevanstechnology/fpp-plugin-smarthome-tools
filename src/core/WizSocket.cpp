#include "WizSocket.h"

#include "WizProtocol.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <set>

namespace wiz {

namespace {

using Clock = std::chrono::steady_clock;

class Fd {
public:
    explicit Fd(int fd) : m_fd(fd) {}
    ~Fd() {
        if (m_fd >= 0) {
            ::close(m_fd);
        }
    }
    Fd(Fd const&) = delete;
    Fd& operator=(Fd const&) = delete;
    int get() const { return m_fd; }
    bool ok() const { return m_fd >= 0; }

private:
    int m_fd;
};

bool toAddr(std::string const& ip, uint16_t port, sockaddr_in& out) {
    out = sockaddr_in{};
    out.sin_family = AF_INET;
    out.sin_port = htons(port);
    return ::inet_pton(AF_INET, ip.c_str(), &out.sin_addr) == 1;
}

uint32_t ipValue(std::string const& ip) {
    in_addr a{};
    return ::inet_pton(AF_INET, ip.c_str(), &a) == 1 ? ntohl(a.s_addr) : 0;
}

}  // namespace

std::string request(std::string const& ip, std::string const& json, std::chrono::milliseconds timeout, int tries,
                    uint16_t port, std::atomic<bool> const* cancel) {
    sockaddr_in to;
    if (!toAddr(ip, port, to)) {
        return "";
    }
    Fd fd(::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0));
    if (!fd.ok()) {
        return "";
    }
    // Connected, so only this device's replies arrive, and an ICMP
    // "unreachable" ends the wait early instead of running out the timeout.
    if (::connect(fd.get(), reinterpret_cast<sockaddr*>(&to), sizeof(to)) != 0) {
        return "";
    }
    char buf[2048];
    for (int attempt = 0; attempt < std::max(1, tries); ++attempt) {
        if (cancel && cancel->load()) {
            return "";
        }
        if (::send(fd.get(), json.data(), json.size(), 0) < 0) {
            // Refused by an earlier ICMP error: try again after the wait.
        }
        auto const until = Clock::now() + timeout;
        while (Clock::now() < until) {
            if (cancel && cancel->load()) {
                return "";
            }
            auto const left = std::chrono::duration_cast<std::chrono::milliseconds>(until - Clock::now()).count();
            pollfd p{fd.get(), POLLIN, 0};
            int const n = ::poll(&p, 1, static_cast<int>(std::max<long long>(1, std::min<long long>(left, 20))));
            if (n <= 0) {
                continue;
            }
            ssize_t const got = ::recv(fd.get(), buf, sizeof(buf), 0);
            if (got > 0) {
                return std::string(buf, static_cast<size_t>(got));
            }
            if (got < 0) {
                // ECONNREFUSED: nothing on that port. Wait out this try.
                break;
            }
        }
    }
    return "";
}

std::vector<std::string> interfaceBroadcasts() {
    std::vector<std::string> out;
    ifaddrs* list = nullptr;
    if (::getifaddrs(&list) != 0) {
        return out;
    }
    for (ifaddrs* i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !i->ifa_netmask || (i->ifa_flags & IFF_LOOPBACK) ||
            !(i->ifa_flags & IFF_UP)) {
            continue;
        }
        uint32_t const ip = ntohl(reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr.s_addr);
        uint32_t const mask = ntohl(reinterpret_cast<sockaddr_in*>(i->ifa_netmask)->sin_addr.s_addr);
        in_addr b{};
        b.s_addr = htonl((ip & mask) | ~mask);
        char text[INET_ADDRSTRLEN];
        if (::inet_ntop(AF_INET, &b, text, sizeof(text))) {
            out.emplace_back(text);
        }
    }
    ::freeifaddrs(list);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<Found> discover(DiscoverOptions const& options) {
    std::vector<Found> result;
    Fd fd(::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
    if (!fd.ok()) {
        return result;
    }
    int one = 1;
    ::setsockopt(fd.get(), SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    int rcvbuf = 1 << 20;
    ::setsockopt(fd.get(), SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

    std::vector<std::string> targets = options.broadcastTargets;
    if (targets.empty()) {
        targets.push_back("255.255.255.255");
        for (auto const& b : interfaceBroadcasts()) {
            targets.push_back(b);
        }
    }
    std::string const reg = registration();
    std::string const cfg = getSystemConfig();
    auto sendTo = [&](std::string const& ip, std::string const& msg) {
        sockaddr_in to;
        if (toAddr(ip, options.port, to)) {
            ::sendto(fd.get(), msg.data(), msg.size(), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
        }
    };

    std::map<std::string, Found> found;
    std::set<std::string> asked;  // sent a unicast getSystemConfig already
    auto const start = Clock::now();
    auto const deadline = start + options.duration;
    int const rounds = 3;
    int round = 0;
    auto nextRound = start;
    std::vector<std::string> queue;
    size_t queuePos = 0;
    char buf[2048];

    while (true) {
        auto const now = Clock::now();
        if (round < rounds && now >= nextRound && queuePos >= queue.size()) {
            queue = targets;
            queue.insert(queue.end(), options.sweep.begin(), options.sweep.end());
            queuePos = 0;
            ++round;
            nextRound = now + options.duration / rounds;
        }
        if (queuePos >= queue.size() && now >= deadline) {
            break;
        }
        // A slice of the sweep between reads, so replies are drained as they come.
        for (size_t n = 0; n < 32 && queuePos < queue.size(); ++n, ++queuePos) {
            sendTo(queue[queuePos], reg);
            sendTo(queue[queuePos], cfg);
        }
        pollfd p{fd.get(), POLLIN, 0};
        if (::poll(&p, 1, queuePos < queue.size() ? 2 : 50) <= 0) {
            continue;
        }
        while (true) {
            sockaddr_in from{};
            socklen_t len = sizeof(from);
            ssize_t const got = ::recvfrom(fd.get(), buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &len);
            if (got <= 0) {
                break;
            }
            char text[INET_ADDRSTRLEN];
            if (!::inet_ntop(AF_INET, &from.sin_addr, text, sizeof(text))) {
                continue;
            }
            Reply const r = parseReply(std::string(buf, static_cast<size_t>(got)));
            std::string const mac = normalizeMac(r.mac);
            if (!r.parsed || mac.empty()) {
                continue;
            }
            Found& f = found[text];
            f.ip = text;
            f.mac = mac;
            if (!r.moduleName.empty()) {
                f.moduleName = r.moduleName;
                f.fwVersion = r.fwVersion;
                f.homeId = r.homeId;
                f.roomId = r.roomId;
            } else if (options.fetchModule && asked.insert(f.ip).second) {
                sendTo(f.ip, cfg);
            }
        }
    }

    for (auto& kv : found) {
        result.push_back(kv.second);
    }
    std::sort(result.begin(), result.end(),
              [](Found const& a, Found const& b) { return ipValue(a.ip) < ipValue(b.ip); });
    return result;
}

}  // namespace wiz
