#include "ScaleClient.h"
#include <Arduino.h>
#include "NimBLE.h"
#include "scales/remote_scales.h"
#include "scales/acaia.h"
#include "scales/bookoo.h"
#include "scales/felicitaScale.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <mutex>
#include <string>
#include <string_view>

namespace scale
{
namespace
{
constexpr unsigned capacity = 16;
constexpr int32_t noReading = INT32_MIN;

bool lostLoad(int32_t previous, int32_t current)
{
    return previous > 1 && current <= 1;
}

std::optional<Driver> driverFor(std::string name)
{
    for (char &c : name)
        c = char(std::toupper(static_cast<unsigned char>(c)));
    const std::string_view upper(name);
    for (const std::string_view prefix : {"ACAIA", "LUNAR", "PEARL", "PYXIS", "CINCO", "PROCH"})
        if (upper.starts_with(prefix)) return Driver::Acaia;
    if (upper.starts_with("BOOKOO_SC")) return Driver::Bookoo;
    if (upper.starts_with("FELICITA")) return Driver::Felicita;
    return std::nullopt;
}

class Discovery : public NimBLEScanCallbacks
{
public:
    struct Slot
    {
        std::atomic<bool> wanted{false};
        std::optional<Identity> selection;
        std::optional<DiscoveredDevice> peer;
        bool disconnected = true; // Waiting for the first connection or for recovery.
        bool ready = false; // No old handle to retire before connecting.

        bool waiting() const { return wanted && selection && disconnected; }
        bool matched() const { return waiting() && peer && ready; }
        bool searching() const { return waiting() && !peer; }

        void capture(const NimBLEAddress &address, const NimBLEAdvertisedDevice *device)
        {
            if (waiting() && !peer && address.getType() == selection->addressType &&
                std::equal(selection->address.begin(), selection->address.end(), address.getVal()))
                peer.emplace(device);
        }
    };

    // NimBLE exposes one scanner and one connection initiation procedure.
    // Release this lease before servicing a connected scale.
    std::mutex radio;
    std::mutex mutex;
    static Slot primarySlot;
    static Slot secondarySlot;
    bool scanning = false;
    bool searching = false;
    SearchResults results;

    bool needsScan() const
    {
        if (searching) return true;
        // Yield the radio to a matched worker once its old handle is gone.
        return !primarySlot.matched() && !secondarySlot.matched() &&
               (primarySlot.searching() || secondarySlot.searching());
    }

    void scanOnce(NimBLEScan &scan, bool search)
    {
        // Matching a saved scale only needs its address. A name can be in the scan response.
        scan.setActiveScan(search);
        if (scan.start(5000))
        {
            while (scan.isScanning())
            {
                {
                    const std::lock_guard lock(mutex);
                    if (!needsScan() || searching != search) break;
                }
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            scan.stop();
        }
        const std::lock_guard lock(mutex);
        scanning = false;
    }

    void remember(const NimBLEAddress &address, const std::string &name)
    {
        const auto driver = driverFor(name);
        if (!driver || results.count == results.scales.size()) return;
        Found found{{{}, address.getType(), *driver}, {}};
        std::copy_n(address.getVal(), found.identity.address.size(), found.identity.address.begin());
        const auto end = results.scales.begin() + results.count;
        if (std::any_of(results.scales.begin(), end,
                        [&found](const Found &known) { return samePeer(known.identity, found.identity); }))
            return;
        const auto printable = std::find_if(name.begin(), name.end(), [](char c) { return c < ' ' || c > '~'; });
        std::copy_n(name.begin(), std::min(size_t(printable - name.begin()), found.name.size()), found.name.begin());
        results.scales[results.count++] = found;
    }

    void onResult(const NimBLEAdvertisedDevice *device) override
    {
        const std::lock_guard lock(mutex);
        if (!scanning || !device->isConnectable()) return;
        const auto address = device->getAddress();
        primarySlot.capture(address, device);
        secondarySlot.capture(address, device);
        if (searching) remember(address, device->getName());
    }
};

Discovery::Slot Discovery::primarySlot;
Discovery::Slot Discovery::secondarySlot;
Discovery discovery;

enum class TareResult { Proceed, Retry, Disconnect };

class Client
{
public:
    explicit Client(ClientSlot slot)
        : slot(slot), entry(slot == ClientSlot::Primary ? Discovery::primarySlot : Discovery::secondarySlot),
          latest(reading(Link::Scanning)) {}
    void start();
    bool select(std::optional<Identity> identity, const Client &other);
    bool selectPair(std::optional<Identity> first, Client &other, std::optional<Identity> second);
    void cancelTare() { requestedTare = 0; }
    Sample poll(bool enabled, uint32_t tareId, bool guarding);

private:
    const ClientSlot slot;
    Discovery::Slot &entry;
    std::atomic<QueueHandle_t> samples{nullptr};
    std::atomic<bool> overflow{false};
    std::atomic<bool> guarded{true};
    std::atomic<int32_t> lastWeight{noReading};
    std::atomic<uint32_t> loadLosses{0};
    std::atomic<uint32_t> lastReport{0};
    std::atomic<uint32_t> requestedTare{0};
    std::atomic<uint32_t> sentTare{0};
    // Consume a tare once even when the stream restarts before the loop clears it.
    uint32_t attemptedTare = 0;
    Sample latest;

    // Protected by discovery.mutex. A handoff must wait for this slot's
    // worker, never the other slot's connection or cleanup.
    bool busy = false;
    bool available() const { return !entry.wanted && !busy; }
    void replace(std::optional<Identity> identity);

    Sample reading(Link link, int32_t tenths = 0, uint32_t at = 0, uint32_t tareId = 0) const;
    void publish(Sample sample);
    void reportWeight(float grams);
    TareResult handleTare(RemoteScales &driver, uint32_t request, uint32_t age);
    void service(RemoteScales &driver, bool connected);
    std::unique_ptr<RemoteScales> connectMatched(bool &connected);
    static void runTask(void *arg);
    void run();
};

Client primary{ClientSlot::Primary};
Client secondary{ClientSlot::Secondary};

Sample Client::reading(Link link, int32_t tenths, uint32_t at, uint32_t tareId) const
{
    return {link, tenths, at, tareId, tenths, tenths,
            slot == ClientSlot::Primary ? &Sample::primaryValidity : &Sample::secondaryValidity};
}

void Client::publish(Sample sample)
{
    // The final zero can authorize water before the next poll switches to Running.
    if (sample.link != Link::Ready)
        invalidateScale(slot);
    else if (const bool afterTare = sample.tareId && sample.tareId == requestedTare;
             (afterTare || guarded) && sample.tenths < minimumTenths)
    {
        invalidateScale(slot);
        // The negative reading itself is still evidence. A later loss must invalidate it too.
        ++sample.receivedGeneration;
    }
    if (!xQueueSend(samples.load(), &sample, 0))
    {
        invalidateScale(slot);
        overflow = true;
    }
}

void Client::reportWeight(float grams)
{
    const uint32_t tareId = sentTare.load();
    if (!entry.wanted) return;
    if (!std::isfinite(grams))
    {
        lastWeight = noReading;
        ++loadLosses;
        publish(reading(Link::Stale));
        return;
    }
    const int32_t tenths = std::lround(grams * 10);
    const uint32_t now = millis();
    // A negative weight without a load before it is only an offset for the tare to clear.
    if (lostLoad(lastWeight.exchange(tenths), tenths)) ++loadLosses;
    lastReport = now;
    publish(reading(Link::Ready, tenths, now, tareId));
}

TareResult Client::handleTare(RemoteScales &driver, uint32_t request, uint32_t age)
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

// Build directly into the base owner. Xtensa GCC misanalyzes the conversion from a derived unique_ptr here.
std::unique_ptr<RemoteScales> Client::connectMatched(bool &connected)
{
    std::optional<DiscoveredDevice> peer;
    Driver selectedDriver;
    {
        const std::lock_guard lock(discovery.mutex);
        peer.swap(entry.peer);
        // The worker is busy, so this slot cannot be reassigned between scanning and connecting.
        selectedDriver = entry.selection->driver;
    }
    if (!entry.wanted || !peer) return nullptr;

    std::unique_ptr<RemoteScales> driver;
    switch (selectedDriver)
    {
    case Driver::Acaia: driver.reset(new AcaiaScales(*peer)); break;
    case Driver::Bookoo: driver.reset(new BookooScales(*peer)); break;
    case Driver::Felicita: driver.reset(new FelicitaScale(*peer)); break;
    }
    if (!driver) return nullptr;
    {
        const std::lock_guard lock(discovery.mutex);
        entry.disconnected = false;
        entry.ready = false;
    }
    sentTare = 0;
    lastWeight = noReading;
    publish(reading(Link::Connecting));
    driver->setDisconnectCallback([this] {
        {
            const std::lock_guard lock(discovery.mutex);
            // Listen on a scan already in progress, even before this worker retires its handle.
            entry.disconnected = true;
        }
        publish(reading(Link::Scanning));
    });
    // Unchanged readings are also proof that the scale is still reporting.
    driver->setWeightUpdatedCallback([this](float grams) { reportWeight(grams); });
    connected = driver->connect();
    return driver;
}

void Client::service(RemoteScales &driver, bool connected)
{
    if (connected)
    {
        lastReport = millis();
        while (entry.wanted && driver.isConnected())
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
    {
        const std::lock_guard lock(discovery.mutex);
        entry.disconnected = true;
    }
    publish(reading(Link::Scanning));
}

void Client::run()
{
    std::unique_ptr<RemoteScales> closing;
    for (;;)
    {
        if (closing)
        {
            closing->disconnect();
            if (!closing->cleanupPending()) closing.reset();
        }
        bool attempt;
        bool search;
        bool connected = false;
        std::unique_ptr<RemoteScales> driver;
        {
            std::unique_lock radio(discovery.radio, std::try_to_lock);
            bool scan;
            {
                const std::lock_guard lock(discovery.mutex);
                entry.ready = !closing;
                attempt = radio.owns_lock() && entry.ready && entry.waiting();
                busy = attempt || closing != nullptr;
                // A search never uses this slot, so its selection can change meanwhile.
                search = radio.owns_lock() && discovery.searching;
                scan = search || (attempt && discovery.needsScan());
                if (scan) discovery.scanning = true;
            }
            if (scan) discovery.scanOnce(*NimBLEDevice::getScan(), search);
            if (attempt) driver = connectMatched(connected);
        }
        // Release the scanner lease before streaming or retiring a controller link.
        if (driver)
        {
            service(*driver, connected);
            if (driver->cleanupPending()) closing = std::move(driver);
        }
        // Back off after an attempt so the other worker can take the scanner.
        vTaskDelay(pdMS_TO_TICKS(!attempt && !search && !closing ? 100 : 500));
    }
}

void Client::runTask(void *arg)
{
    auto &client = *static_cast<Client *>(arg);
    // The task can start before creation returns on the other core.
    while (!client.samples.load())
        vTaskDelay(1);
    client.run();
}

void Client::start()
{
    const auto queue = xQueueCreate(capacity, sizeof(Sample));
    if (!queue)
        return;
    if (xTaskCreatePinnedToCore(runTask, "scale", 6144, this, 1, nullptr, 0) == pdPASS)
        samples = queue;
    else
        vQueueDelete(queue);
}

bool Client::select(std::optional<Identity> identity, const Client &other)
{
    const std::lock_guard lock(discovery.mutex);
    if (!available() || (identity && other.entry.selection && samePeer(*identity, *other.entry.selection))) return false;
    replace(identity);
    return true;
}

bool Client::selectPair(std::optional<Identity> first, Client &other, std::optional<Identity> second)
{
    const std::lock_guard lock(discovery.mutex);
    if (!available() || !other.available() || (first && second && samePeer(*first, *second))) return false;
    replace(first);
    other.replace(second);
    return true;
}

void Client::replace(std::optional<Identity> identity)
{
    if (auto queue = samples.load()) xQueueReset(queue);
    overflow = false;
    entry.selection = identity;
    entry.peer.reset();
}

Sample Client::poll(bool enabled, uint32_t tareId, bool guarding)
{
    const auto queue = samples.load();
    if (!queue)
        return reading(Link::Off);
    guarded = guarding;
    requestedTare = enabled ? tareId : 0;
    entry.wanted = enabled;
    if (!enabled)
    {
        const std::lock_guard lock(discovery.mutex);
        entry.peer.reset();
    }
    bool interrupted = false;
    Sample next{};
    // Bound the work per tick. A fresh final value cannot hide a gap, a
    // removed cup, or an excursion during the zero/settling interval.
    for (unsigned i = 0; i < capacity && xQueueReceive(queue, &next, 0); ++i)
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
        latest = reading(Link::Stale);
    if (!enabled)
    {
        latest = reading(Link::Scanning);
        return reading(Link::Off);
    }
    Sample result = latest;
    result.interrupted = interrupted || lostSamples;
    latest.low = latest.high = latest.tenths;
    return result;
}
} // namespace

void startClient(bool dual)
{
    auto *scan = NimBLEDevice::getScan();
    // A scale seen before it disconnected must be eligible again in the same scan.
    scan->setScanCallbacks(&discovery, true);
    scan->setInterval(100);
    scan->setWindow(40);
    scan->setMaxResults(0);
    primary.start();
    if (dual) secondary.start();
}

bool selectClientScale(ClientSlot slot, std::optional<Identity> selection)
{
    return slot == ClientSlot::Primary ? primary.select(selection, secondary) : secondary.select(selection, primary);
}

bool selectClientScale(std::optional<Identity> selection) { return selectClientScale(ClientSlot::Primary, selection); }

bool selectClientScales(std::optional<Identity> first, std::optional<Identity> second)
{
    return primary.selectPair(first, secondary, second);
}

void searchClient(bool enabled)
{
    const std::lock_guard lock(discovery.mutex);
    if (enabled && !discovery.searching) discovery.results = {};
    discovery.searching = enabled;
}

SearchResults searchResults()
{
    const std::lock_guard lock(discovery.mutex);
    return discovery.results;
}

void cancelTare(ClientSlot slot) { (slot == ClientSlot::Primary ? primary : secondary).cancelTare(); }

Sample pollClient(ClientSlot slot, bool enabled, uint32_t tareId, bool guarding)
{
    return (slot == ClientSlot::Primary ? primary : secondary).poll(enabled, tareId, guarding);
}

Sample pollClient(bool enabled, uint32_t tareId, bool guarding)
{
    return pollClient(ClientSlot::Primary, enabled, tareId, guarding);
}
} // namespace scale
