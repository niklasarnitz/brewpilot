#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

class PreferenceHelper;
class ShotHistory;
class StateHandler;
class MachineSettings;

namespace protocol
{
constexpr uint8_t version = 2;
constexpr size_t headerSize = 10;
constexpr size_t requestLimit = 172;
constexpr size_t replyLimit = 244;

enum class Operation : uint8_t
{
    Hello, Settings, Health, Counters, Diagnostics, History, Live,
    SetMode, SetTargets, SetName, SetCleaning, SetScale, ResetCounters, ClearDiagnostics,
    SetTea = 15, ScaleAssignments,
    ScaleActivity = 18, Teach, SetSecondaryScale = 21, SearchScales,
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

// What the machine is doing, as far as commands from the app and Home Assistant are concerned.
enum class CommandAccess : uint8_t
{
    Free,
    WeightSession, // Program by Weight holds the programming reservation.
    Programming,   // Something else holds it, or held it when this pass began.
    Operation,     // Water, a firmware update, or the pass that ends either.
};
bool editsBlocked(CommandAccess access);
// Open and Arm. The app may repeat them within its own session and may always cancel.
bool teachingBlocked(CommandAccess access);
// Home Assistant's cancel, which must never end a pour.
bool remoteDisarmBlocked(CommandAccess access);

struct Machine
{
    MachineSettings &settings;
    StateHandler &state;
    ShotHistory &history;
    PreferenceHelper &store;
    CommandAccess access;
};

uint32_t token(const Request &request);
Reply hello(uint32_t session);
Reply replyTo(const Request &request, Result result);
// The adapter authenticates before enqueueing. Execute only on the machine task.
Reply execute(const Machine &machine, Session &session, const Request &request);
} // namespace protocol
