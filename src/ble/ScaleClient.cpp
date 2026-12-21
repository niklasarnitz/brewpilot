#include "ScaleClient.h"
#include <Arduino.h>
#include "NimBLE.h"
#include "scales/remote_scales.h"
#include "scales/acaia.h"
#include "scales/bookoo.h"
#include "scales/felicitaScale.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

namespace scale
{
namespace
{
std::atomic wanted{false};
constexpr unsigned capacity = 16;
std::atomic<QueueHandle_t> samples{nullptr};
std::atomic overflow{false};
std::atomic guarded{true};
constexpr int32_t noReading = INT32_MIN;
std::atomic lastWeight{noReading};
std::atomic loadLosses{uint32_t{0}};
std::atomic lastReport{uint32_t{0}};
std::atomic requestedTare{uint32_t{0}};
std::atomic sentTare{uint32_t{0}};
// The worker consumes each request once, even if a new stream begins before the loop clears it.
uint32_t attemptedTare = 0;

bool lostLoad(int32_t previous, int32_t current)
{
    return previous > 1 && current <= 1;
}

void publish(Sample sample)
{
    // The final zero can authorize water before the next poll switches to Running.
    if (sample.link != Link::Ready)
        invalidateScale();
    else if (const bool afterTare = sample.tareId && sample.tareId == requestedTare;
             (afterTare || guarded) && sample.tenths < minimumTenths)
    {
        invalidateScale();
        // The negative reading itself is still evidence. A later loss must invalidate it too.
        ++sample.receivedGeneration;
    }
    if (!xQueueSend(samples.load(), &sample, 0))
    {
        invalidateScale();
        overflow = true;
    }
}

class Discovery : public NimBLEScanCallbacks
{
public:
    std::mutex mutex;
    std::optional<Identity> selection;
    std::optional<DiscoveredDevice> peer;
    bool scanning = false;
    bool busy = false;

    void onResult(const NimBLEAdvertisedDevice *device) override
    {
        const std::lock_guard lock(mutex);
        if (!scanning || peer || !device->isConnectable()) return;
        const auto address = device->getAddress();
        if (address.getType() == selection->addressType &&
            std::equal(selection->address.begin(), selection->address.end(), address.getVal()))
            peer.emplace(device);
    }
};

Discovery discovery;

void reportWeight(float grams)
{
    const uint32_t tareId = sentTare.load();
    if (!wanted) return;
    if (!std::isfinite(grams))
    {
        lastWeight = noReading;
        ++loadLosses;
        publish({Link::Stale, 0, 0});
        return;
    }
    const int32_t tenths = std::lround(grams * 10);
    const uint32_t now = millis();
    // A negative weight without a load before it is only an offset for the tare to clear.
    if (lostLoad(lastWeight.exchange(tenths), tenths)) ++loadLosses;
    lastReport = now;
    publish({Link::Ready, tenths, now, tareId});
}

enum class TareResult { Proceed, Retry, Disconnect };

TareResult handleTare(RemoteScales &driver, uint32_t request, uint32_t age)
{
    const auto before = loadLosses.load();
    // A negative weight is tared like any other: the valve stays closed until fresh zero readings follow.
    if (!request || request == attemptedTare || lastWeight == noReading || age >= staleAfterMs)
        return TareResult::Proceed;
    if (requestedTare != request)
        return TareResult::Retry;
    // Losing a previously positive load during dispatch still cancels the tare.
    attemptedTare = request;
    if (!driver.tare() || loadLosses.load() != before)
        return TareResult::Disconnect;
    sentTare = request;
    return TareResult::Proceed;
}

void stream(RemoteScales &driver)
{
    sentTare = 0;
    lastWeight = noReading;
    publish({Link::Connecting, 0, 0});
    driver.setDisconnectCallback([] { publish({Link::Scanning, 0, 0}); });
    // Unchanged readings are also proof that the scale is still reporting.
    driver.setWeightUpdatedCallback(reportWeight, false);
    if (driver.connect())
    {
        lastReport = millis();
        while (wanted && driver.isConnected())
        {
            const auto last = lastReport.load();
            // Snapshot before reading the clock so handleTare can reject a request canceled during the freshness check.
            const auto request = requestedTare.load();
            const auto age = uint32_t(millis() - last);
            const auto result = age >= 5000 ? TareResult::Disconnect : handleTare(driver, request, age);
            if (result == TareResult::Disconnect)
                break;
            if (result == TareResult::Retry)
                continue;
            driver.update();
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
    driver.disconnect();
    publish({Link::Scanning, 0, 0});
}

using ClosingDrivers = std::vector<std::unique_ptr<RemoteScales>>;

void cleanupDrivers(ClosingDrivers &closing)
{
    for (auto it = closing.begin(); it != closing.end();)
    {
        (*it)->disconnect();
        if ((*it)->cleanupPending()) ++it;
        else it = closing.erase(it);
    }
}

void scanOnce(NimBLEScan &scan, Driver selectedDriver, ClosingDrivers &closing)
{
    if (scan.start(5000))
    {
        while (wanted && scan.isScanning())
        {
            {
                const std::lock_guard lock(discovery.mutex);
                if (discovery.peer) break;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        scan.stop();
    }
    std::optional<DiscoveredDevice> peer;
    {
        const std::lock_guard lock(discovery.mutex);
        discovery.scanning = false;
        peer.swap(discovery.peer);
    }
    if (!peer || !wanted) return;

    // Build directly into the base owner. Xtensa GCC misanalyzes the conversion from a derived unique_ptr here.
    std::unique_ptr<RemoteScales> driver;
    switch (selectedDriver)
    {
    case Driver::Acaia: driver.reset(new AcaiaScales(*peer)); break;
    case Driver::Bookoo: driver.reset(new BookooScales(*peer)); break;
    case Driver::Felicita: driver.reset(new FelicitaScale(*peer)); break;
    }
    if (!driver) return;
    stream(*driver);
    if (driver->cleanupPending())
        closing.push_back(std::move(driver));
}

void runClient(void *)
{
    // At most one retained driver per NimBLE client slot. A stuck peer must
    // neither block scanning nor leave notifications pointing at freed memory.
    ClosingDrivers closing;
    auto *scan = NimBLEDevice::getScan();
    scan->setScanCallbacks(&discovery);
    scan->setActiveScan(true);
    scan->setMaxResults(0);
    for (;;)
    {
        cleanupDrivers(closing);
        std::optional<Driver> selectedDriver;
        {
            const std::lock_guard lock(discovery.mutex);
            if (wanted && discovery.selection)
                selectedDriver = discovery.selection->driver;
            discovery.scanning = selectedDriver.has_value();
            discovery.busy = discovery.scanning || !closing.empty();
        }
        if (selectedDriver)
            scanOnce(*scan, *selectedDriver, closing);
        vTaskDelay(pdMS_TO_TICKS(!selectedDriver && closing.empty() ? 100 : 500));
    }
}
} // namespace

void startClient()
{
    samples = xQueueCreate(capacity, sizeof(Sample));
    if (samples.load())
        xTaskCreatePinnedToCore(runClient, "scale", 6144, nullptr, 1, nullptr, 0);
}

bool selectClientScale(std::optional<Identity> selection)
{
    const std::lock_guard lock(discovery.mutex);
    if (wanted || discovery.busy) return false;
    if (auto queue = samples.load()) xQueueReset(queue);
    overflow = false;
    discovery.selection = selection;
    return true;
}

void cancelTare()
{
    requestedTare = 0;
}

Sample pollClient(bool enabled, uint32_t tareId, bool guarding)
{
    guarded = guarding;
    requestedTare = enabled ? tareId : 0;
    wanted = enabled;
    static Sample latest{Link::Scanning, 0, 0};
    auto queue = samples.load();
    bool interrupted = false;
    Sample next{};
    // Bound the work per tick. A fresh final value cannot hide a gap, a
    // removed cup, or an excursion during the zero/settling interval.
    for (unsigned i = 0; queue && i < capacity && xQueueReceive(queue, &next, 0); ++i)
    {
        if (next.link == Link::Ready && uint32_t(millis() - next.at) >= staleAfterMs)
            next.link = Link::Stale;
        // A load lost before the tare would be zeroed away. A negative weight before it is not a cup.
        if (tareId && next.tareId != tareId && next.link == Link::Ready && lostLoad(latest.tenths, next.tenths))
            interrupted = true;
        const bool continuous = latest.link == Link::Ready && next.link == Link::Ready &&
                                latest.receivedGeneration == next.receivedGeneration &&
                                uint32_t(next.at - latest.at) < staleAfterMs;
        interrupted |= latest.link == Link::Ready && !continuous;
        // Pre-tare offsets and post-tare net weights use different zero points.
        if (i && continuous && latest.tareId == next.tareId)
        {
            next.low = std::min(latest.low, next.low);
            next.high = std::max(latest.high, next.high);
        }
        latest = next;
    }
    const bool lostSamples = overflow.exchange(false);
    if (lostSamples)
        latest = {Link::Stale, 0, 0};
    if (!enabled)
    {
        latest = {Link::Scanning, 0, 0};
        return {Link::Off, 0, 0};
    }
    Sample result = latest;
    result.interrupted = interrupted || lostSamples;
    latest.low = latest.high = latest.tenths;
    return result;
}
} // namespace scale
