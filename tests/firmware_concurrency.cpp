#include "RelayInterlock.h"
#include "ble/Backflush.h"
#include "ble/ScaleClient.h"
#include <semaphore>
#include <thread>

void appLog(const char *, const char *, ...) {}
void scale::cancelTare() {}

namespace
{
void concurrentInputs()
{
    FlowMeter meter;
    backflush::Mailbox mailbox;
    constexpr unsigned iterations = 100000;
    std::thread producer([&] {
        for (unsigned i = 0; i < iterations; ++i)
        {
            meter.pulse();
            const auto id = uint8_t(1 + i % 10);
            const uint8_t request[]{1, id, id};
            mailbox.enqueue(request, sizeof(request));
        }
    });
    std::thread disconnect([&] {
        for (unsigned i = 0; i < iterations; ++i)
            mailbox.disconnect();
    });
    unsigned count = 0;
    for (unsigned i = 0; i < iterations; ++i)
    {
        const auto reading = meter.sample();
        require(reading.count >= count, "pulse snapshots must be monotonic");
        count = reading.count;
        const auto request = mailbox.take();
        require(!request.pending || (request.valid && request.id == request.count), "torn mailbox read");
    }
    producer.join();
    disconnect.join();
    require(meter.sample().count == iterations, "lost pulses");
}

void concurrentScaleLoss()
{
    static std::binary_semaphore disconnect{0};
    static int remaining;
    for (int group : activeGroups)
    for (int position = 1; position <= 3 + int(activeGroups.size()); ++position)
    {
        StateMachineFixture m;
        prepareCalibration(m, group);
        remaining = position;
        std::thread radio([&] {
            disconnect.acquire();
            m.actor.scaleLost();
        });
        testGpioChangeHook = [] {
            if (--remaining == 0)
            {
                const auto before = scale::Sample::generation.load();
                disconnect.release();
                // Wait for revocation, not for the callback to acquire the water lock.
                while (scale::Sample::generation.load() == before)
                    std::this_thread::yield();
            }
        };
        m.handler.applyOutputs(m.actor);
        radio.join();
        testGpioChangeHook = nullptr;
        require(!testPins[4] && !testPins[2] && !testPins[5] && !m.state.groupValveOpen(),
                "a disconnect during commit must not leave water running");
    }
}
}

int main()
{
    concurrentInputs();
    concurrentScaleLoss();
}
