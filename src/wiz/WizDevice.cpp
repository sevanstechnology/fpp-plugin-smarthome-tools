#include "WizDevice.h"

#include "WizSocket.h"

#include <algorithm>
#include <cctype>

namespace wiz {

namespace {

std::string lower(std::string s) {
    for (auto& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

}  // namespace

Device::Type Device::typeFromConfig(std::string const& devicetype) {
    std::string const t = lower(devicetype);
    if (t.find("switch") != std::string::npos || t.find("plug") != std::string::npos ||
        t.find("socket") != std::string::npos) {
        return Type::Switch;
    }
    if (t.find("white") != std::string::npos || t.find("dim") != std::string::npos) {
        return Type::White;
    }
    return Type::RGB;
}

char const* Device::typeName(Type t) {
    switch (t) {
    case Type::RGB: return "WiZ RGB Light";
    case Type::White: return "WiZ White Light";
    case Type::Switch: return "WiZ Plug";
    }
    return "";
}

unsigned Device::channelsFor(Type t) { return t == Type::RGB ? 3 : 1; }

Device::Device(std::string name, std::string ip, std::string mac, unsigned startChannel, Type type, int kelvin,
               uint16_t port)
    : m_name(std::move(name)), m_ip(std::move(ip)), m_mac(normalizeMac(mac)), m_startChannel(startChannel),
      m_type(type), m_kelvin(kelvin), m_port(port) {}

Device::~Device() { stop(); }

void Device::start(LogFn log, LostFn lost) {
    m_log = std::move(log);
    if (m_startChannel == 0 || m_sender) {
        return;
    }
    Sender::Timing const timing = m_type == Type::Switch ? Sender::plugTiming() : Sender::lightTiming();
    int const kelvin = m_kelvin;
    m_sender = std::make_unique<Sender>(
        [this, kelvin](State s, std::atomic<bool> const& stop) {
            std::string const reply = request(ip(), pilotFor(s, kelvin), std::chrono::milliseconds(250), 1, m_port, &stop);
            Reply const r = parseReply(reply);
            return r.parsed && r.success && !r.hasError;
        },
        timing,
        [this](State, unsigned tries) {
            if (m_log) {
                m_log("WiZ " + describe() + ": gave up on a change after " + std::to_string(tries) +
                      " tries; the next change will try again");
            }
        },
        [this, lost](unsigned inARow) {
            if (m_log && inARow == 4) {
                m_log("WiZ " + describe() + " is not answering");
            }
            if (lost) {
                lost(*this);
            }
        });
    m_sender->start();
}

void Device::requestStop() {
    if (m_sender) {
        m_sender->requestStop();
    }
}

void Device::stop() {
    if (m_sender) {
        m_sender->stop();
    }
}

State Device::stateFor(uint8_t const* ch) const {
    switch (m_type) {
    case Type::RGB:
        return State::rgb(ch[0], ch[1], ch[2]);
    case Type::White:
        return State::white(ch[0]);
    case Type::Switch:
        return ch[0] >= 127 ? State::on() : State::off();
    }
    return State::off();
}

void Device::onFrame(uint8_t const* data, size_t frameSize) {
    if (!m_sender || m_startChannel == 0 || m_startChannel - 1 + channelsFor(m_type) > frameSize) {
        return;
    }
    State const s = stateFor(data + (m_startChannel - 1));
    if (m_resync.exchange(false)) {
        m_primed = true;
        m_sender->force(s);
    } else if (!m_primed) {
        m_primed = true;
        if (s.kind == State::Kind::Off) {
            m_sender->prime(s);  // FPP idling at start: don't switch it off
        } else {
            m_sender->request(s);
        }
    } else {
        m_sender->request(s);
    }
}

bool Device::send(std::string const& json, int tries) {
    Reply const r = parseReply(request(ip(), json, std::chrono::milliseconds(300), tries, m_port));
    return r.parsed && r.success && !r.hasError;
}

std::string Device::ip() const {
    std::lock_guard<std::mutex> lock(m_ipMutex);
    return m_ip;
}

void Device::setIp(std::string const& ip) {
    std::lock_guard<std::mutex> lock(m_ipMutex);
    m_ip = ip;
}

std::string Device::describe() const {
    std::string s = m_name.empty() ? ip() : m_name + " (" + ip() + ")";
    return s;
}

}  // namespace wiz
