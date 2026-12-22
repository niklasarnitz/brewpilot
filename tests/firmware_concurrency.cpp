#include "state/FlowMeter.h"
#include <cstdio>
#include <thread>

int main()
{
    FlowMeter meter;
    constexpr unsigned iterations = 100000;
    std::thread producer([&] {
        for (unsigned i = 0; i < iterations; ++i)
            meter.pulse();
    });
    unsigned count = 0;
    bool monotonic = true;
    for (unsigned i = 0; i < iterations; ++i)
    {
        const auto reading = meter.sample();
        monotonic &= reading.count >= count;
        count = reading.count;
    }
    producer.join();
    if (monotonic && meter.sample().count == iterations)
        return 0;
    std::fputs("Lost or reordered flow pulses\n", stderr);
    return 1;
}
