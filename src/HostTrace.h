#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>

// Diagnostic builds only. The audio callback publishes bounded records to the
// existing UI worker, which performs the journal I/O.
class HostTrace {
public:
    static int64_t now() {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void lifecycle(const char* event, intptr_t value) const {
        std::fprintf(stderr, "NR2X host %p lifecycle=%s value=%lld ns=%lld\n",
            static_cast<const void*>(this), event, static_cast<long long>(value), static_cast<long long>(now()));
    }

    void callback(int64_t start, intptr_t level, int frames, double rate, bool playing,
                  double ppq, double sample, uint32_t before, uint32_t after, bool offline) {
        const auto drops = after - before;
        if (window_.callbacks && (!playing || offline != window_.offline || level != window_.level))
            finish();
        if (playing) {
            if (!window_.callbacks) {
                window_.start = start;
                window_.level = level;
                window_.offline = offline;
            }
            ++window_.callbacks;
            window_.frames += frames;
            window_.drops += drops;
            window_.end = start;
        }
        const auto elapsed = previous_ ? start - previous_ : 0;
        const auto period = static_cast<int64_t>(1e9 * frames / rate);
        const bool fast = previous_ && elapsed < period / 2;
        if (samples_ < 24 || playing != playing_ || offline != offline_ || fast != fast_ ||
            (elapsed > period * 4 && playing)) {
            // Retain bursts and idle gaps without logging every block of a long take.
            if (samples_ < 24 || start - lastSample_ > 100000000 || playing != playing_ || offline != offline_) {
                publish({start, elapsed, level, frames, ppq, sample, drops, playing, offline});
                ++samples_;
                lastSample_ = start;
            }
        }
        previous_ = start;
        playing_ = playing;
        offline_ = offline;
        fast_ = fast;
    }

    void stop() {
        finish();
        previous_ = lastSample_ = 0;
        samples_ = 0;
    }

    void drain() {
        unsigned read = read_.load(std::memory_order_relaxed);
        const unsigned write = write_.load(std::memory_order_acquire);
        while (read != write) {
            const auto& r = records_[read++ % records_.size()];
            if (r.callbacks) {
                std::fprintf(stderr, "NR2X host %p window level=%lld offline=%d begin_ns=%lld end_ns=%lld callbacks=%u frames=%u drops=%u\n",
                    static_cast<void*>(this), static_cast<long long>(r.level), r.offline,
                    static_cast<long long>(r.start), static_cast<long long>(r.elapsed), r.callbacks, r.totalFrames, r.drops);
            } else {
                std::fprintf(stderr, "NR2X host %p block ns=%lld delta_ns=%lld level=%lld frames=%d ppq=%.8f sample=%.0f playing=%d offline=%d drops=%u\n",
                    static_cast<void*>(this), static_cast<long long>(r.start), static_cast<long long>(r.elapsed),
                    static_cast<long long>(r.level), r.frames, r.ppq, r.sample, r.playing, r.offline, r.drops);
            }
        }
        read_.store(read, std::memory_order_release);
    }

private:
    struct Record {
        int64_t start, elapsed;
        intptr_t level;
        int frames;
        double ppq, sample;
        uint32_t drops;
        bool playing, offline;
        uint32_t callbacks = 0, totalFrames = 0;
    };

    void publish(const Record& record) {
        const unsigned write = write_.load(std::memory_order_relaxed);
        if (write - read_.load(std::memory_order_acquire) >= records_.size()) return;
        records_[write % records_.size()] = record;
        write_.store(write + 1, std::memory_order_release);
    }

    void finish() {
        if (window_.callbacks) {
            publish({window_.start, window_.end, window_.level, 0, 0, 0, window_.drops, true,
                window_.offline, window_.callbacks, window_.frames});
            window_ = {};
        }
    }

    struct Window {
        int64_t start, end;
        intptr_t level;
        uint32_t callbacks, frames, drops;
        bool offline;
    } window_{};
    std::array<Record, 128> records_{};
    std::atomic<unsigned> read_{0}, write_{0};
    int64_t previous_ = 0, lastSample_ = 0;
    unsigned samples_ = 0;
    bool playing_ = false, offline_ = false, fast_ = false;
};
