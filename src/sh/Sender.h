#pragma once

// One sender per device for sequence control (any brand).
//
// FPP's frame thread calls request() with the state the channels ask for;
// that is a compare, and only on a change a short lock and a wake-up. The
// sender's own thread does all of the device's network I/O, so sends never
// overlap or arrive out of order, and it always sends the newest state:
// states superseded while a send was in flight are skipped, which is what
// keeps a fast-changing sequence from piling up behind a slow bulb.
//
// Each send waits for the device's reply. One that goes unanswered is retried
// after Timing::firstRetry, doubling up to Timing::maxRetry, until
// Timing::giveUpAfter has passed since that state was asked for; then it is
// dropped and the sender waits for the next change. A newer state ends any
// wait and goes out at once.
//
// Sends are at least Timing::minInterval apart (WiZ bulbs, for one, drop requests
// that come faster than about 20 a second). With Timing::refreshEvery set, the
// current state is sent again when nothing has gone out for that long, so a
// bulb that lost power comes back to what the sequence shows.

#include "State.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>

namespace sh {

class Sender {
public:
    // Sends one state and returns true when the device acknowledged it.
    // Runs on the sender thread; should give up soon after `stop` turns true.
    using SendFn = std::function<bool(State, std::atomic<bool> const& stop)>;
    // Called on the sender thread when a state is dropped after its retries.
    using GiveUpFn = std::function<void(State, unsigned tries)>;
    // Called on the sender thread after `unreachableAfter` sends in a row went
    // unanswered, and again after each further run of that many.
    using UnreachableFn = std::function<void(unsigned failuresInARow)>;

    struct Timing {
        std::chrono::milliseconds minInterval{50};
        std::chrono::milliseconds firstRetry{150};
        std::chrono::milliseconds maxRetry{4000};
        std::chrono::milliseconds giveUpAfter{std::chrono::seconds(5)};
        std::chrono::milliseconds refreshEvery{0};  // 0 = never
        unsigned unreachableAfter = 4;
    };

    // Lights: retry for a few seconds (a sequence will have moved on by then),
    // refresh every 30 s.
    static Timing lightTiming();
    // Plugs: like the TP-Link plugin, keep trying a state for 2 minutes.
    static Timing plugTiming();

    Sender(SendFn send, Timing timing, GiveUpFn onGiveUp = GiveUpFn(), UnreachableFn onUnreachable = UnreachableFn());
    ~Sender();

    Sender(Sender const&) = delete;
    Sender& operator=(Sender const&) = delete;

    void start();
    // Frame thread. Asks for `s`; does nothing if it is what was last asked for.
    void request(State s);
    // Asks for `s` even if it is what was last asked for (a new playlist, a
    // command): it is sent again.
    void force(State s);
    // Takes `s` as what was last asked for without sending it, so only a
    // change from it is sent. For the frames FPP sends before any show.
    void prime(State s);
    void requestStop();
    void stop();

    // True when the newest state was delivered or dropped.
    bool idle() const;
    State lastRequested() const { return State::unpack(m_state.load()); }

    struct Stats {
        uint32_t sends, delivered, failed, abandoned, refreshes;
    };
    Stats stats() const;

private:
    void run();
    void set(State s, bool always);

    SendFn m_send;
    Timing m_timing;
    GiveUpFn m_onGiveUp;
    UnreachableFn m_onUnreachable;

    std::atomic<uint32_t> m_state{0};
    std::atomic<uint32_t> m_generation{0};
    std::atomic<uint32_t> m_handled{0};  // generation delivered or dropped
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_everRequested{false};

    std::atomic<uint32_t> m_sends{0}, m_delivered{0}, m_failed{0}, m_abandoned{0}, m_refreshes{0};

    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    std::thread m_thread;
};

}  // namespace sh
