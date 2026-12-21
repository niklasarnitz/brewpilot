#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

class DoseControl;
class PreferenceHelper;
class ShotHistory;
class StateHandler;
class VolumetricsHelper;

namespace protocol
{
constexpr uint8_t version = 2;
constexpr size_t headerSize = 10;
constexpr size_t requestLimit = 172;
constexpr size_t replyLimit = 244;

enum class Operation : uint8_t
{
    Hello, Settings, Health, Counters, Diagnostics, History, Live,
    SetMode, SetTargets, SetName, SetCleaning, SetScale, ResetCounters, ClearDiagnostics, RepairDoses, SetTea,
    ScaleAssignments, RepairCleaning,
    ScaleActivity, Teach, Calibrate,
};
enum class Result : uint8_t { Ok, Busy, Storage, Invalid, Stale, Duplicate, Pending };

struct Request
{
    std::array<uint8_t, requestLimit> bytes{};
    size_t size = 0;
};

struct Reply
{
    std::array<uint8_t, replyLimit> bytes{};
    size_t size = 0;
};

// Owned by the machine task, one per authorized ingress session. Only the adapter may set token.
struct Session
{
    uint32_t token = 0;
    uint32_t last = 0;
};

struct Machine
{
    VolumetricsHelper &settings;
    StateHandler &state;
    ShotHistory &history;
    PreferenceHelper &store;
    bool busy;
    bool scaleStartBlocked = busy;
};

uint32_t token(const Request &request);
Reply hello(uint32_t session);
Reply replyTo(const Request &request, Result result);
uint32_t doseRevision(const DoseControl &dose);
Result setMode(Machine machine, uint8_t mode, uint32_t expectedRevision);
// The adapter authenticates before enqueueing. Execute only on the machine task.
Reply execute(const Machine &machine, Session &session, const Request &request);
// Authenticated LAN reads with token zero never access or replace the editing session.
Reply observe(const Machine &machine, const Request &request);
} // namespace protocol
