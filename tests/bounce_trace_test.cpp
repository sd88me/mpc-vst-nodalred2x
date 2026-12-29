#include "HostTrace.h"
#include "MpcBounce.h"

#include <cassert>

int main() {
    constexpr int64_t period = 2902494;
    MpcBounce mode;
    mode.stop();
    mode.resize();
    mode.start();
    assert(mode.synchronize());
    for (int k = 0; k < 10; ++k)
        assert(!mode.accelerated(k * period, period));
    assert(!mode.observing());
    mode.stop();
    mode.resize();
    mode.start();
    assert(mode.synchronize());
    for (int k = 0; k < 3; ++k)
        assert(!mode.accelerated(k * 100000, period));
    assert(mode.accelerated(300000, period));
    assert(mode.accelerated(200000000, period));
    mode.stop();
    assert(mode.synchronize());
    assert(!mode.accelerated(200100000, period));

    HostTrace trace;
    trace.callback(1, 0, 128, 44100, false, 0, 0, 0, 10, false);
    trace.callback(1 + period, 0, 128, 44100, true, 0, 0, 10, 12, false);
    trace.callback(1 + 2 * period, 0, 128, 44100, true, 0, 128, 12, 13, false);
    trace.callback(1 + 3 * period, 0, 128, 44100, false, 0, 256, 13, 30, false);
    trace.callback(1 + 4 * period, 4, 128, 44100, true, 0, 0, 30, 34, true);
    trace.stop();
    trace.drain();
}
