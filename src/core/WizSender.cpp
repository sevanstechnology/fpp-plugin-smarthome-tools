#include "WizSender.h"

#include <algorithm>

namespace wiz {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

Sender::Timing Sender::lightTiming() {
    Timing t;
    t.giveUpAfter = std::chrono::seconds(5);
    t.refreshEvery = std::chrono::seconds(30);
    return t;
}

Sender::Timing Sender::plugTiming() {
    Timing t;
    t.minInterval = milliseconds(100);
    t.firstRetry = milliseconds(250);
    t.maxRetry = milliseconds(8000);
    t.giveUpAfter = std::chrono::minutes(2);
    return t;
}

Sender::Sender(SendFn send, Timing timing, GiveUpFn onGiveUp, UnreachableFn onUnreachable)
    : m_send(std::move(send)), m_timing(timing), m_onGiveUp(std::move(onGiveUp)),
      m_onUnreachable(std::move(onUnreachable)) {}

Sender::~Sender() { stop(); }

void Sender::start() {
    if (!m_thread.joinable()) {
        m_stop = false;
        m_thread = std::thread(&Sender::run, this);
    }
}

void Sender::set(State s, bool always) {
    uint32_t const w = s.pack();
    if (!always && m_everRequested.load(std::memory_order_relaxed) && m_state.load(std::memory_order_relaxed) == w) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.store(w);
        m_generation.fetch_add(1);
        m_everRequested = true;
    }
    m_wake.notify_one();
}

void Sender::request(State s) { set(s, false); }

void Sender::prime(State s) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_everRequested) {
        m_state.store(s.pack());
        m_everRequested = true;
        // Nothing to refresh until something has really been sent.
    }
}
void Sender::force(State s) { set(s, true); }

void Sender::requestStop() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stop = true;
    }
    m_wake.notify_all();
}

void Sender::stop() {
    requestStop();
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

bool Sender::idle() const { return m_handled.load() == m_generation.load(); }

Sender::Stats Sender::stats() const {
    return Stats{m_sends.load(), m_delivered.load(), m_failed.load(), m_abandoned.load(), m_refreshes.load()};
}

void Sender::run() {
    std::unique_lock<std::mutex> lock(m_mutex);
    auto lastSend = Clock::time_point{};
    auto lastDelivered = Clock::now();
    unsigned inARow = 0;

    while (!m_stop) {
        // Wait for a new state, or for a refresh to come due.
        bool refresh = false;
        while (!m_stop && m_handled.load() == m_generation.load()) {
            if (m_timing.refreshEvery.count() > 0 && m_generation.load() > 0) {
                auto const due = lastDelivered + m_timing.refreshEvery;
                if (m_wake.wait_until(lock, due) == std::cv_status::timeout && m_handled.load() == m_generation.load()) {
                    refresh = true;
                    break;
                }
            } else {
                m_wake.wait(lock);
            }
        }
        if (m_stop) {
            break;
        }

        uint32_t gen = m_generation.load();
        State state = State::unpack(m_state.load());
        auto const askedAt = Clock::now();
        milliseconds retry = m_timing.firstRetry;
        unsigned tries = 0;

        while (!m_stop) {
            // Keep sends apart; a newer state just replaces this one meanwhile.
            auto const earliest = lastSend + m_timing.minInterval;
            if (Clock::now() < earliest) {
                m_wake.wait_until(lock, earliest, [this] { return m_stop.load(); });
                if (m_stop) {
                    break;
                }
                if (m_generation.load() != gen) {
                    // Newer than what we were about to send (or refresh).
                    refresh = false;
                    gen = m_generation.load();
                    state = State::unpack(m_state.load());
                }
            }
            lock.unlock();
            lastSend = Clock::now();
            ++m_sends;
            ++tries;
            bool const ok = m_send(state, m_stop);
            lock.lock();

            if (ok) {
                ++m_delivered;
                if (refresh) {
                    ++m_refreshes;
                }
                inARow = 0;
                lastDelivered = Clock::now();
                // If something newer came in meanwhile, the outer loop sends it.
                if (!refresh) {
                    m_handled.store(gen);
                }
                break;
            }
            ++m_failed;
            ++inARow;
            if (m_timing.unreachableAfter > 0 && inARow % m_timing.unreachableAfter == 0 && m_onUnreachable) {
                lock.unlock();
                m_onUnreachable(inARow);
                lock.lock();
            }
            if (m_stop) {
                break;
            }
            if (m_generation.load() != gen) {
                break;  // a newer state is waiting; send that instead
            }
            if (refresh || Clock::now() - askedAt >= m_timing.giveUpAfter) {
                if (!refresh) {
                    m_handled.store(gen);
                    ++m_abandoned;
                    if (m_onGiveUp) {
                        lock.unlock();
                        m_onGiveUp(state, tries);
                        lock.lock();
                    }
                }
                // A refresh nobody answered waits for the next one.
                lastDelivered = Clock::now();
                break;
            }
            m_wake.wait_for(lock, retry, [this, gen] { return m_stop.load() || m_generation.load() != gen; });
            retry = std::min(retry * 2, m_timing.maxRetry);
            if (m_generation.load() != gen) {
                break;
            }
        }
    }
}

}  // namespace wiz
