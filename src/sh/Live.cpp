#include "Live.h"

namespace sh {

Live::Live(DeviceRecord record, std::unique_ptr<Endpoint> endpoint)
    : m_id(record.id), m_record(std::move(record)), m_endpoint(std::move(endpoint)), m_kind(m_record.kind) {
    if (m_record.owner == Owner::Sequence && m_record.channelStart > 0) {
        m_start = m_record.channelStart;
        m_count = m_record.channelCount();
    }
    m_streams = m_endpoint && m_endpoint->streams();
}

Live::~Live() { stop(); }

void Live::start(LogFn log, LostFn lost) {
    m_log = std::move(log);
    if (m_start == 0 || m_count == 0 || !m_endpoint || m_streams || m_sender) {
        return;
    }
    bool const plug = m_kind == Kind::Plug || m_kind == Kind::Outlet;
    Sender::Timing timing = plug ? Sender::plugTiming() : Sender::lightTiming();
    if (m_record.extra.get("slow", false).asBool()) {
        // Devices that limit their command rate (Yeelight: about 1 a second).
        timing.minInterval = std::chrono::milliseconds(1100);
    }
    m_sender = std::make_unique<Sender>(
        [this](State s, std::atomic<bool> const& stop) {
            bool ok;
            {
                std::lock_guard<std::mutex> l(m_ioMutex);
                ok = m_endpoint->apply(s, stop);
            }
            noteResult(ok);
            return ok;
        },
        timing,
        [this](State, unsigned tries) {
            if (m_log) {
                m_log(describe() + ": gave up on a change after " + std::to_string(tries) +
                      " tries; the next change will try again");
            }
        },
        [this, lost](unsigned inARow) {
            if (m_log && inARow == 4) {
                m_log(describe() + " is not answering");
            }
            if (lost) {
                lost(*this);
            }
        });
    m_sender->start();
}

void Live::requestStop() {
    if (m_sender) {
        m_sender->requestStop();
    }
}

void Live::stop() {
    if (m_sender) {
        m_sender->stop();
    }
}

void Live::onFrame(uint8_t const* data, size_t frameSize) {
    if (m_start == 0 || m_count == 0 || m_start - 1 + m_count > frameSize) {
        return;
    }
    uint8_t const* ch = data + (m_start - 1);
    if (m_streams) {
        m_endpoint->frame(ch, m_count);
        return;
    }
    if (!m_sender) {
        return;
    }
    State s;
    switch (m_kind) {
    case Kind::LightRGB: s = State::rgb(ch[0], ch[1], ch[2]); break;
    case Kind::LightWhite: s = State::white(ch[0]); break;
    default: s = ch[0] >= 127 ? State::on() : State::off(); break;
    }
    if (m_resync.exchange(false)) {
        m_primed = true;
        m_sender->force(s);
    } else if (!m_primed) {
        // The first frame this device sees: if it only says "off" (FPP idling
        // at start), remember it without sending, so starting FPP doesn't
        // switch devices off. Anything lit is sent.
        m_primed = true;
        if (s.kind == State::Kind::Off) {
            m_sender->prime(s);
        } else {
            m_sender->request(s);
        }
    } else {
        m_sender->request(s);
    }
}

void Live::noteResult(bool ok) {
    std::lock_guard<std::mutex> l(m_statusMutex);
    m_status.online = ok;
    if (ok) {
        m_lastSeen = std::chrono::system_clock::now();
    }
}

bool Live::apply(State const& s) {
    if (!m_endpoint) {
        return false;
    }
    std::atomic<bool> stop{ false };
    bool ok;
    {
        std::lock_guard<std::mutex> l(m_ioMutex);
        ok = m_endpoint->apply(s, stop);
    }
    noteResult(ok);
    if (ok) {
        std::lock_guard<std::mutex> l(m_statusMutex);
        m_status.on = s.kind == State::Kind::Off ? 0 : 1;
    }
    return ok;
}

bool Live::white(int kelvin, int percent) {
    if (!m_endpoint) {
        return false;
    }
    bool ok;
    {
        std::lock_guard<std::mutex> l(m_ioMutex);
        ok = m_endpoint->white(kelvin, percent);
    }
    noteResult(ok);
    return ok;
}

bool Live::level(int percent) {
    if (!m_endpoint) {
        return false;
    }
    bool ok;
    {
        std::lock_guard<std::mutex> l(m_ioMutex);
        ok = m_endpoint->level(percent);
    }
    noteResult(ok);
    return ok;
}

bool Live::scene(int id, int percent, int speed) {
    if (!m_endpoint) {
        return false;
    }
    std::lock_guard<std::mutex> l(m_ioMutex);
    return m_endpoint->scene(id, percent, speed);
}

Json::Value Live::presets() {
    if (!m_endpoint) {
        return Json::Value(Json::nullValue);
    }
    std::lock_guard<std::mutex> l(m_ioMutex);
    return m_endpoint->presets();
}

Status Live::query() {
    if (!m_endpoint) {
        return Status{};
    }
    Status s;
    {
        std::lock_guard<std::mutex> l(m_ioMutex);
        s = m_endpoint->query();
    }
    std::lock_guard<std::mutex> l(m_statusMutex);
    m_status = s;
    if (s.online) {
        m_lastSeen = std::chrono::system_clock::now();
    }
    return s;
}

DeviceRecord Live::record() const {
    std::lock_guard<std::mutex> l(m_recordMutex);
    return m_record;
}

std::string Live::ip() const {
    std::lock_guard<std::mutex> l(m_recordMutex);
    return m_record.ip;
}

void Live::updateMeta(DeviceRecord const& r) {
    std::lock_guard<std::mutex> l(m_recordMutex);
    m_record.name = r.name;
    m_record.group = r.group;
    m_record.model = r.model;
    m_record.mac = r.mac;
}

void Live::setIp(std::string const& ip) {
    std::lock_guard<std::mutex> l(m_recordMutex);
    m_record.ip = ip;
}

Status Live::lastStatus() const {
    std::lock_guard<std::mutex> l(m_statusMutex);
    return m_status;
}

std::chrono::system_clock::time_point Live::lastSeen() const {
    std::lock_guard<std::mutex> l(m_statusMutex);
    return m_lastSeen;
}

std::string Live::describe() const {
    auto const r = record();
    std::string s = r.name.empty() ? r.ip : r.name + " (" + r.ip + ")";
    if (r.outlet > 0) {
        s += " outlet " + std::to_string(r.outlet);
    }
    return s;
}

}  // namespace sh
