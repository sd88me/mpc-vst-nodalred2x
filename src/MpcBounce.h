#pragma once

#include <atomic>
#include <cstdint>

// Both live playback and Arranger bounce can rebuild the MPC audio graph.
// With an unknown process level, use a burst after that rebuild to distinguish them.
class MpcBounce {
public:
    void stop() { publish(Stopped); }
    void resize() {
        auto value = lifecycle_.load(std::memory_order_relaxed);
        if ((value & phaseMask) == Stopped)
            lifecycle_.compare_exchange_strong(value, (value & ~phaseMask) | Resized, std::memory_order_release);
    }

    void start() {
        auto value = lifecycle_.load(std::memory_order_relaxed);
        uint32_t phase;
        do {
            phase = (value & phaseMask) == Resized ? Observing : Live;
        } while (!lifecycle_.compare_exchange_weak(value, next(value, phase), std::memory_order_release));
    }

    // Lifecycle opcodes may arrive on a different thread from process().
    bool synchronize() {
        const auto value = lifecycle_.load(std::memory_order_acquire);
        if (value == seen_) return false;
        seen_ = value;
        observing_ = (value & phaseMask) == Observing;
        confirmed_ = false;
        lastStart_ = lastPeriod_ = 0;
        fast_ = paced_ = 0;
        return true;
    }

    bool observing() const { return observing_; }

    bool accelerated(int64_t start, int64_t period) {
        if (confirmed_) return true; // Keep a confirmed take across the preroll pause.
        if (!observing_) return false;
        if (lastPeriod_) {
            const auto elapsed = start - lastStart_;
            if (elapsed >= 0 && elapsed < lastPeriod_ / 2) {
                paced_ = 0;
                confirmed_ = ++fast_ == 3;
            } else {
                fast_ = 0;
                if (++paced_ == 8) observing_ = false;
            }
        }
        lastStart_ = start;
        lastPeriod_ = period;
        return confirmed_;
    }

private:
    enum : uint32_t { Live, Stopped, Resized, Observing, phaseMask = 3 };
    static uint32_t next(uint32_t value, uint32_t phase) { return ((value & ~phaseMask) + 4) | phase; }
    void publish(uint32_t phase) {
        auto value = lifecycle_.load(std::memory_order_relaxed);
        while (!lifecycle_.compare_exchange_weak(value, next(value, phase), std::memory_order_release)) {}
    }

    std::atomic<uint32_t> lifecycle_{Live};
    uint32_t seen_ = Live;
    bool observing_ = false, confirmed_ = false;
    int64_t lastStart_ = 0, lastPeriod_ = 0;
    unsigned fast_ = 0, paced_ = 0;
};
