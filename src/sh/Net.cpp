#include "Net.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>
#include <thread>

namespace sh {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

namespace {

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

std::string ipText(uint32_t v) {
    in_addr a{};
    a.s_addr = htonl(v);
    char buf[INET_ADDRSTRLEN];
    return ::inet_ntop(AF_INET, &a, buf, sizeof(buf)) ? std::string(buf) : std::string();
}

bool toAddr(std::string const& ip, uint16_t port, sockaddr_in& out) {
    out = sockaddr_in{};
    out.sin_family = AF_INET;
    out.sin_port = htons(port);
    return ::inet_pton(AF_INET, ip.c_str(), &out.sin_addr) == 1;
}

struct LocalNet {
    uint32_t ip, mask;
};

std::vector<LocalNet> localNets() {
    std::vector<LocalNet> out;
    ifaddrs* list = nullptr;
    if (::getifaddrs(&list) != 0) {
        return out;
    }
    for (ifaddrs* i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !i->ifa_netmask || (i->ifa_flags & IFF_LOOPBACK) ||
            !(i->ifa_flags & IFF_UP)) {
            continue;
        }
        out.push_back({ ntohl(reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr.s_addr),
                        ntohl(reinterpret_cast<sockaddr_in*>(i->ifa_netmask)->sin_addr.s_addr) });
    }
    ::freeifaddrs(list);
    return out;
}

}  // namespace

uint32_t ipValue(std::string const& ip) {
    in_addr a{};
    return ::inet_pton(AF_INET, ip.c_str(), &a) == 1 ? ntohl(a.s_addr) : 0;
}

bool isIPv4(std::string const& s) {
    in_addr a{};
    return ::inet_pton(AF_INET, s.c_str(), &a) == 1;
}

Ranges parseRanges(std::string const& text) {
    Ranges r;
    std::set<uint32_t> seen;
    std::vector<std::string> errors;
    std::string token;
    std::vector<std::string> parts;
    for (char c : text + ",") {
        if (c == ',' || c == ';' || std::isspace(static_cast<unsigned char>(c))) {
            if (!token.empty()) {
                parts.push_back(token);
            }
            token.clear();
        } else {
            token += c;
        }
    }
    static std::regex const cidr(R"(^(\d+\.\d+\.\d+\.\d+)/(\d{1,2})$)");
    static std::regex const range(R"(^(\d+\.\d+\.\d+\.\d+)-(\d+\.\d+\.\d+\.\d+|\d+)$)");
    for (auto const& part : parts) {
        uint32_t first = 0, last = 0;
        bool ok = false;
        std::smatch m;
        if (std::regex_match(part, m, cidr)) {
            uint32_t const base = ipValue(m[1]);
            int const bits = std::atoi(m[2].str().c_str());
            if (isIPv4(m[1]) && bits >= 8 && bits <= 32) {
                uint32_t const mask = bits == 32 ? 0xffffffffu : ~((1u << (32 - bits)) - 1);
                uint32_t const net = base & mask;
                uint32_t const bc = net | ~mask;
                first = bits >= 31 ? net : net + 1;
                last = bits >= 31 ? bc : bc - 1;
                ok = true;
            }
        } else if (std::regex_match(part, m, range)) {
            if (isIPv4(m[1])) {
                first = ipValue(m[1]);
                std::string const end = m[2];
                if (end.find('.') == std::string::npos) {
                    last = (first & 0xffffff00u) | (static_cast<uint32_t>(std::atoi(end.c_str())) & 0xffu);
                    ok = true;
                } else if (isIPv4(end)) {
                    last = ipValue(end);
                    ok = true;
                }
            }
        } else if (isIPv4(part)) {
            first = last = ipValue(part);
            ok = true;
        }
        if (!ok || last < first) {
            errors.push_back("'" + part + "' is not an address, a range like 192.168.1.20-80, or a subnet like 192.168.1.0/24");
            continue;
        }
        if (r.hosts.size() + (last - first + 1) > kMaxSweep) {
            errors.push_back("'" + part + "' has too many addresses; a scan covers at most 4096 (a /20)");
            continue;
        }
        for (uint64_t a = first; a <= last; ++a) {
            if (seen.insert(static_cast<uint32_t>(a)).second) {
                r.hosts.push_back(ipText(static_cast<uint32_t>(a)));
            }
        }
    }
    for (size_t i = 0; i < errors.size(); ++i) {
        r.error += (i ? "; " : "") + errors[i];
    }
    return r;
}

std::vector<std::string> localSweepHosts() {
    std::vector<std::string> out;
    std::set<uint32_t> seen;
    for (auto const& n : localNets()) {
        uint32_t mask = n.mask;
        if (static_cast<uint64_t>(~mask) + 1 > 1024) {
            mask = 0xffffff00u;
        }
        uint32_t const net = n.ip & mask;
        uint32_t const bc = net | ~mask;
        for (uint64_t a = net + 1; a < bc; ++a) {
            if (a != n.ip && seen.insert(static_cast<uint32_t>(a)).second) {
                out.push_back(ipText(static_cast<uint32_t>(a)));
            }
        }
    }
    return out;
}

std::vector<std::string> broadcastTargets() {
    std::vector<std::string> out{ "255.255.255.255" };
    for (auto const& n : localNets()) {
        std::string const b = ipText((n.ip & n.mask) | ~n.mask);
        if (std::find(out.begin(), out.end(), b) == out.end()) {
            out.push_back(b);
        }
    }
    return out;
}

bool udpSweep(std::vector<std::string> const& targets, std::vector<Probe> const& probes, milliseconds duration,
              int rounds, uint16_t localPort,
              std::function<void(std::string const&, uint16_t, std::string const&, SendTo const&)> const& onReply,
              std::atomic<bool> const* cancel, std::string const& multicastGroup) {
    Fd fd(::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
    if (!fd.ok()) {
        return false;
    }
    int one = 1;
    ::setsockopt(fd.get(), SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    ::setsockopt(fd.get(), SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    int rcv = 1 << 20;
    ::setsockopt(fd.get(), SOL_SOCKET, SO_RCVBUF, &rcv, sizeof(rcv));
    if (localPort != 0) {
        sockaddr_in me{};
        me.sin_family = AF_INET;
        me.sin_port = htons(localPort);
        me.sin_addr.s_addr = htonl(INADDR_ANY);
        if (::bind(fd.get(), reinterpret_cast<sockaddr*>(&me), sizeof(me)) != 0) {
            return false;
        }
    }
    if (!multicastGroup.empty()) {
        ip_mreq mr{};
        ::inet_pton(AF_INET, multicastGroup.c_str(), &mr.imr_multiaddr);
        mr.imr_interface.s_addr = htonl(INADDR_ANY);
        ::setsockopt(fd.get(), IPPROTO_IP, IP_ADD_MEMBERSHIP, &mr, sizeof(mr));
        unsigned char ttl = 4;
        ::setsockopt(fd.get(), IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
    }
    SendTo sendTo = [&fd](std::string const& ip, uint16_t port, std::string const& payload) {
        sockaddr_in to;
        if (toAddr(ip, port, to)) {
            ::sendto(fd.get(), payload.data(), payload.size(), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
        }
    };

    auto const start = Clock::now();
    auto const deadline = start + duration;
    int round = 0;
    auto nextRound = start;
    size_t pos = targets.size();
    char buf[65536];
    rounds = std::max(1, rounds);
    while (!(cancel && cancel->load())) {
        auto const now = Clock::now();
        if (round < rounds && now >= nextRound && pos >= targets.size()) {
            pos = 0;
            ++round;
            nextRound = now + duration / rounds;
        }
        if (pos >= targets.size() && now >= deadline) {
            break;
        }
        for (size_t n = 0; n < 32 && pos < targets.size(); ++n, ++pos) {
            for (auto const& p : probes) {
                sendTo(targets[pos], p.port, p.payload);
            }
        }
        pollfd pfd{ fd.get(), POLLIN, 0 };
        if (::poll(&pfd, 1, pos < targets.size() ? 2 : 50) <= 0) {
            continue;
        }
        while (true) {
            sockaddr_in from{};
            socklen_t len = sizeof(from);
            ssize_t const got = ::recvfrom(fd.get(), buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &len);
            if (got <= 0) {
                break;
            }
            char ip[INET_ADDRSTRLEN];
            if (::inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip))) {
                onReply(ip, ntohs(from.sin_port), std::string(buf, static_cast<size_t>(got)), sendTo);
            }
        }
    }
    return true;
}

std::string udpRequest(std::string const& ip, uint16_t port, std::string const& payload, milliseconds timeout,
                       int tries, std::atomic<bool> const* cancel) {
    sockaddr_in to;
    if (!toAddr(ip, port, to)) {
        return "";
    }
    Fd fd(::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0));
    if (!fd.ok() || ::connect(fd.get(), reinterpret_cast<sockaddr*>(&to), sizeof(to)) != 0) {
        return "";
    }
    char buf[65536];
    for (int t = 0; t < std::max(1, tries); ++t) {
        ::send(fd.get(), payload.data(), payload.size(), 0);
        auto const until = Clock::now() + timeout;
        while (Clock::now() < until) {
            if (cancel && cancel->load()) {
                return "";
            }
            pollfd p{ fd.get(), POLLIN, 0 };
            if (::poll(&p, 1, 20) <= 0) {
                continue;
            }
            ssize_t const got = ::recv(fd.get(), buf, sizeof(buf), 0);
            if (got > 0) {
                return std::string(buf, static_cast<size_t>(got));
            }
            break;
        }
    }
    return "";
}

bool udpSend(std::string const& ip, uint16_t port, std::string const& payload) {
    sockaddr_in to;
    if (!toAddr(ip, port, to)) {
        return false;
    }
    Fd fd(::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0));
    if (!fd.ok()) {
        return false;
    }
    return ::sendto(fd.get(), payload.data(), payload.size(), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to)) ==
           static_cast<ssize_t>(payload.size());
}

namespace {

// Connects with a timeout; -1 on failure.
int connectTimeout(std::string const& ip, uint16_t port, milliseconds timeout) {
    sockaddr_in to;
    if (!toAddr(ip, port, to)) {
        return -1;
    }
    int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) {
        return -1;
    }
    if (::connect(fd, reinterpret_cast<sockaddr*>(&to), sizeof(to)) != 0) {
        if (errno != EINPROGRESS) {
            ::close(fd);
            return -1;
        }
        pollfd p{ fd, POLLOUT, 0 };
        int err = 0;
        socklen_t len = sizeof(err);
        if (::poll(&p, 1, static_cast<int>(timeout.count())) <= 0 ||
            ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err != 0) {
            ::close(fd);
            return -1;
        }
    }
    return fd;
}

bool sendAll(int fd, std::string const& data, Clock::time_point until) {
    size_t off = 0;
    while (off < data.size()) {
        pollfd p{ fd, POLLOUT, 0 };
        auto const left = std::chrono::duration_cast<milliseconds>(until - Clock::now()).count();
        if (left <= 0 || ::poll(&p, 1, static_cast<int>(left)) <= 0) {
            return false;
        }
        ssize_t const n = ::send(fd, data.data() + off, data.size() - off, MSG_NOSIGNAL);
        if (n <= 0) {
            return false;
        }
        off += static_cast<size_t>(n);
    }
    return true;
}

}  // namespace

HttpResult httpRequest(std::string const& method, std::string const& ip, uint16_t port, std::string const& path,
                       std::string const& body, std::string const& contentType,
                       std::vector<std::string> const& headers, milliseconds timeout) {
    HttpResult r;
    auto const until = Clock::now() + timeout;
    int const fd = connectTimeout(ip, port, timeout);
    if (fd < 0) {
        return r;
    }
    Fd guard(fd);
    std::ostringstream req;
    req << method << " " << path << " HTTP/1.1\r\nHost: " << ip << "\r\nConnection: close\r\nAccept: */*\r\n";
    for (auto const& h : headers) {
        req << h << "\r\n";
    }
    if (!body.empty() || method == "POST" || method == "PUT") {
        req << "Content-Type: " << contentType << "\r\nContent-Length: " << body.size() << "\r\n";
    }
    req << "\r\n" << body;
    if (!sendAll(fd, req.str(), until)) {
        return r;
    }
    std::string raw;
    char buf[8192];
    while (true) {
        auto const left = std::chrono::duration_cast<milliseconds>(until - Clock::now()).count();
        if (left <= 0) {
            break;
        }
        pollfd p{ fd, POLLIN, 0 };
        if (::poll(&p, 1, static_cast<int>(left)) <= 0) {
            break;
        }
        ssize_t const n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            break;
        }
        raw.append(buf, static_cast<size_t>(n));
        // Stop early once a Content-Length body is complete.
        auto const he = raw.find("\r\n\r\n");
        if (he != std::string::npos) {
            std::string head = raw.substr(0, he);
            std::string lower;
            for (char c : head) {
                lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            auto const cl = lower.find("content-length:");
            if (cl != std::string::npos && raw.size() >= he + 4 + std::strtoul(head.c_str() + cl + 15, nullptr, 10)) {
                break;
            }
        }
    }
    auto const he = raw.find("\r\n\r\n");
    if (he == std::string::npos || raw.compare(0, 5, "HTTP/") != 0) {
        return r;
    }
    r.status = std::atoi(raw.c_str() + raw.find(' ') + 1);
    std::string head = raw.substr(0, he);
    std::string rest = raw.substr(he + 4);
    std::string lower;
    for (char c : head) {
        lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (lower.find("transfer-encoding: chunked") != std::string::npos) {
        std::string out;
        size_t pos = 0;
        while (pos < rest.size()) {
            auto const eol = rest.find("\r\n", pos);
            if (eol == std::string::npos) {
                break;
            }
            unsigned long const len = std::strtoul(rest.substr(pos, eol - pos).c_str(), nullptr, 16);
            if (len == 0) {
                break;
            }
            out += rest.substr(eol + 2, len);
            pos = eol + 2 + len + 2;
        }
        rest = out;
    } else {
        auto const cl = lower.find("content-length:");
        if (cl != std::string::npos) {
            rest = rest.substr(0, std::strtoul(head.c_str() + cl + 15, nullptr, 10));
        }
    }
    r.body = rest;
    return r;
}

void forEachParallel(std::vector<std::string> const& hosts, size_t parallel,
                     std::function<void(std::string const&)> const& fn, std::atomic<bool> const* cancel) {
    std::mutex m;
    size_t next = 0;
    std::vector<std::thread> workers;
    for (size_t w = 0; w < std::max<size_t>(1, std::min(parallel, hosts.size())); ++w) {
        workers.emplace_back([&]() {
            while (true) {
                size_t i;
                {
                    std::lock_guard<std::mutex> l(m);
                    if (next >= hosts.size() || (cancel && cancel->load())) {
                        return;
                    }
                    i = next++;
                }
                fn(hosts[i]);
            }
        });
    }
    for (auto& t : workers) {
        t.join();
    }
}

std::string tcpRequestLine(std::string const& ip, uint16_t port, std::string const& line, milliseconds timeout) {
    auto const until = Clock::now() + timeout;
    int const fd = connectTimeout(ip, port, timeout);
    if (fd < 0) {
        return "";
    }
    Fd guard(fd);
    if (!sendAll(fd, line, until)) {
        return "";
    }
    std::string got;
    char buf[2048];
    while (got.find('\n') == std::string::npos) {
        auto const left = std::chrono::duration_cast<milliseconds>(until - Clock::now()).count();
        pollfd p{ fd, POLLIN, 0 };
        if (left <= 0 || ::poll(&p, 1, static_cast<int>(left)) <= 0) {
            break;
        }
        ssize_t const n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            break;
        }
        got.append(buf, static_cast<size_t>(n));
    }
    return got.substr(0, got.find('\n'));
}

}  // namespace sh
