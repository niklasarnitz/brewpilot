#include "state/ScaleControl.h"
#include "Log.h"
#include "ble/ScaleClient.h"
#include "domain/Shots.h"
#include "storage/Diagnostics.h"

#include <Arduino.h>
#include <algorithm>
#include <cstdlib>
#include <inttypes.h>
#include <tuple>
#include <utility>

namespace
{
using diagnostics::Code;
using diagnostics::ScaleAbort;
using diagnostics::journal;
using Read = PreferenceHelper::Read;
using Assignments = std::pair<std::optional<scale::Identity>, std::optional<scale::Identity>>;

Read readAssignments(PreferenceHelper &preferences, Assignments &stored)
{
    scale::Identity primary{};
    const auto read = preferences.readScaleIdentity(primary, stored.second);
    if (read == Read::Loaded)
        stored.first = primary;
    return read;
}
} // namespace

ScaleControl::ScaleControl(Programming &reservation, CorrectionSink corrections)
    : reservation(reservation), corrections(std::move(corrections)), channels{{{*this, scale::ClientSlot::Primary},
#if GROUP_TWO_ACTIVE
                                           {*this, scale::ClientSlot::Secondary},
#endif
                                          }} {}

ScaleControl::Channel::Channel(ScaleControl &control, scale::ClientSlot slot) : control(control), slot(slot) {}

void ScaleControl::loadSelection(PreferenceHelper &preferences)
{
    Assignments stored;
    selectionRecord.loaded(readAssignments(preferences, stored));
    // A missing record also replaces the selection: an unconfirmed removal may have reached flash.
    if (selectionRecord.ready() && stored != Assignments{selection, secondarySelection})
    {
        std::tie(selection, secondarySelection) = stored;
        selectionSince = millis();
    }
}

void ScaleControl::recover(PreferenceHelper &preferences)
{
    if (selectionRecord.readDue())
        loadSelection(preferences);
}

bool ScaleControl::editBlocked(bool busy) const { return busy || anyActive() || reservation.busy() || !settled(); }

CommandResult ScaleControl::search(bool busy)
{
    if (editBlocked(busy))
        return CommandResult::Busy;
    searchedAt = millis();
    scale::searchClient(true);
    return CommandResult::Ok;
}

void ScaleControl::endSearch()
{
    searchedAt.reset();
    scale::searchClient(false);
}

CommandResult ScaleControl::saveSelection(std::optional<scale::Identity> primary, std::optional<scale::Identity> secondary,
                                          PreferenceHelper &preferences)
{
    bool attempted = false;
    if (!(primary ? preferences.writeScaleIdentity(*primary, secondary, &attempted)
                  : preferences.removeScaleIdentity(&attempted)))
    {
        Assignments stored;
        if (attempted && (readAssignments(preferences, stored) == Read::Unavailable ||
                          stored != Assignments{selection, secondarySelection}))
            selectionRecord.uncertain();
        journal.record(Code::SettingsWrite, uint8_t(diagnostics::Setting::Scale));
        return CommandResult::StorageError;
    }
    endSearch();
    selection = primary;
    secondarySelection = secondary;
    selectionSince = millis();
    return CommandResult::Ok;
}

CommandResult ScaleControl::setScaleAssignments(const scale::Identity &primary, std::optional<scale::Identity> secondary,
                                          bool busy, PreferenceHelper &preferences)
{
    if (!scale::validIdentity(primary))
        return CommandResult::Invalid;
    if (secondary)
    {
        if constexpr (groupCount == 1)
            return CommandResult::Invalid;
        else if (!scale::validIdentity(*secondary) || scale::samePeer(primary, *secondary))
            return CommandResult::Invalid;
    }
    if (selectionRecord.ready() && selection == primary)
    {
        if constexpr (groupCount == 1)
            return CommandResult::Ok;
        else if (secondarySelection == secondary)
            return CommandResult::Ok;
    }
    if (editBlocked(busy))
        return CommandResult::Busy;
    if (selectionRecord.state() == RecordState::Unavailable)
        return CommandResult::StorageError; // A group-specific edit cannot replace an assignment we could not read.
    return saveSelection(primary, secondary, preferences);
}

CommandResult ScaleControl::clearScaleAssignments(bool busy, PreferenceHelper &preferences)
{
    // An unavailable record has no selection yet, but may still be there.
    if (!selection && selectionRecord.ready())
        return CommandResult::Ok;
    if (editBlocked(busy))
        return CommandResult::Busy;
    if (selectionRecord.state() == RecordState::Unavailable)
        return CommandResult::StorageError; // The assignment would return with the next successful read.
    return saveSelection(std::nullopt, std::nullopt, preferences);
}

const std::optional<scale::Identity> &ScaleControl::scaleIdentity() const { return selection; }
const std::optional<scale::Identity> &ScaleControl::secondaryIdentity() const { return secondarySelection; }

unsigned ScaleControl::channelIndex(int group) const
{
    if constexpr (groupCount == 2)
        return secondarySelection && group == 2 ? 1 : 0;
    else
        return 0;
}

const ScaleControl::Channel &ScaleControl::forGroup(int group) const { return channels[channelIndex(group)]; }
ScaleControl::Channel &ScaleControl::forGroup(int group) { return channels[channelIndex(group)]; }

void ScaleControl::poll(bool enabled)
{
    if (searchedAt && uint32_t(millis() - *searchedAt) >= scale::searchLeaseMs)
        endSearch();
    if ((session == scale::Program::Open || session == scale::Program::Armed) &&
        uint32_t(millis() - sessionAt) >= scale::sessionTimeoutMs)
        finishSession(false);
    const bool connect = enabled && selection && !selectionSince && !searchedAt;
    auto &primary = channels.front();
    primary.update(scale::pollClient(primary.slot, connect, primary.tareRequest()));
    if constexpr (groupCount == 2)
    {
        auto &secondary = channels.back();
        secondary.update(scale::pollClient(secondary.slot, connect && secondarySelection.has_value(), secondary.tareRequest()));
    }
    // Keep polling disabled until the radio task has shut down the old peer and cleared its samples.
    if (selectionSince.has_value())
    {
        if (scale::selectClientScales(selection, secondarySelection))
        {
            selectionSince.reset();
            journal.condition(Code::ScaleHandoffTimeout, 0, false);
        }
        else if (uint32_t(millis() - *selectionSince) >= 10000)
            journal.condition(Code::ScaleHandoffTimeout, 0, true);
    }
}

uint16_t ScaleControl::armedWeight() const
{
    return session == scale::Program::Armed ? teachingTarget : 0;
}

void ScaleControl::invalidateCorrection(const std::array<bool, 4> &changed)
{
    for (auto &channel : channels)
        if (channel.learning && changed[unsigned(channel.learning->preset)])
            channel.learning.reset();
}

void ScaleControl::cancelCorrection()
{
    for (auto &channel : channels)
        channel.learning.reset();
}

scale::Program ScaleControl::teachingState() const { return session; }

void ScaleControl::disarmTeaching()
{
    if (session == scale::Program::Open || session == scale::Program::Armed)
        program(scale::Program::Idle, 0);
}

CommandResult ScaleControl::program(scale::Program state, uint16_t weight)
{
    using scale::Program;
    if (state == Program::Idle)
    {
        // A running shot aborts in progress(); a reached target is always saved.
        if (session == Program::Saving)
            return CommandResult::Busy;
        reservation.release(ProgrammingTarget::SCALE);
        session = session == Program::Running ? Program::Failed : Program::Idle;
        return CommandResult::Ok;
    }
    // A session shot comes first until its result is saved.
    if (anyActive() || session == Program::Saving)
        return CommandResult::Busy;
    if (!reservesProgramming())
    {
        if (state == Program::Armed)
            return reservation.busy() ? CommandResult::Busy : CommandResult::Invalid;
        if (!reservation.claim(ProgrammingTarget::SCALE))
            return CommandResult::Busy;
    }
    session = state;
    teachingTarget = weight;
    sessionAt = millis();
    return CommandResult::Ok;
}

bool ScaleControl::enabled() const
{
    return session == scale::Program::Open || session == scale::Program::Armed ||
           std::any_of(channels.begin(), channels.end(), [](const auto &channel) { return channel.sessionShot; });
}

uint32_t ScaleControl::Channel::tareRequest() const { return taring ? tareId : 0; }

bool ScaleControl::startsArmedSession(GroupHeadButtonEvent dose) const
{
    return session == scale::Program::Armed && dose != GroupHeadButtonEvent::CONTINUOUS;
}

bool ScaleControl::required(GroupHeadButtonEvent dose, int group) const
{
    // The session's group starts no water until its result is written: begin() refuses every key during Saving.
    return savingForGroup(group) || startsArmedSession(dose);
}

bool ScaleControl::savingForGroup(int group) const
{
    return session == scale::Program::Saving && group == sessionResult.group;
}

ScaleControl::Learned ScaleControl::Channel::learnedDose() const
{
    // The flow of the second half describes this coffee once the puck is wet. Use it to move the
    // stop by what the settled weight misses the target, in either direction.
    const auto poured = int64_t(settlement.amount - halfway.amount);
    const int64_t gained = stopWeight - halfway.weight;
    Learned learned{owner, 0, shotTarget, 0};
    if (!poured)
        return learned; // No measured flow. Keep the previous dose.
    const int64_t missing = shotTarget - sample.tenths;
    learned.amount = uint64_t(std::max<int64_t>(
        0, (int64_t(settlement.amount) * gained + missing * poured + gained / 2) / gained));
    learned.flow = uint32_t((gained * microgramsPerTenth + poured / 2) / poured);
    return learned;
}

ScaleControl::Learned ScaleControl::learned() const { return sessionResult; }

void ScaleControl::finishSession(bool saved)
{
    reservation.release(ProgrammingTarget::SCALE);
    session = saved ? scale::Program::Saved : scale::Program::Failed;
    sessionResult = {};
}

bool ScaleControl::Channel::programming() const { return sessionShot; }

uint8_t ScaleControl::Channel::activeGroup() const { return uint8_t(owner); }
bool ScaleControl::anyActive() const
{
    return std::any_of(channels.begin(), channels.end(), [](const auto &channel) { return channel.activeGroup(); });
}

scale::Phase ScaleControl::Channel::phase() const
{
    if (!owner) return learning ? scale::Phase::Settling : scale::Phase::Idle;
    if (taring) return scale::Phase::Taring;
    return sessionShot && control.session == scale::Program::Saving ? scale::Phase::Settling : scale::Phase::Running;
}


bool ScaleControl::reservesProgramming() const
{
    return session >= scale::Program::Open && session <= scale::Program::Saving;
}

bool ScaleControl::Channel::settled() const { return !learning && !saving(); }

bool ScaleControl::Channel::saving() const
{
    if (control.session != scale::Program::Saving) return false;
    if constexpr (groupCount == 2)
        return sessionShot || (control.sessionResult.group && this == &control.forGroup(control.sessionResult.group));
    else
        return true;
}

bool ScaleControl::settled() const
{
    return std::all_of(channels.begin(), channels.end(), [](const auto &channel) { return channel.settled(); });
}

int16_t ScaleControl::Channel::lastShotWeight() const
{
    return int16_t(std::clamp(shotWeight, int(shots::unknownWeight), int(INT16_MAX)));
}

uint16_t ScaleControl::Channel::lastShotTarget() const { return shotTarget; }

int16_t ScaleControl::Channel::lastShotCorrection() const { return int16_t(shotCorrection); }

void ScaleControl::Channel::update(scale::Sample reading)
{
    const uint32_t now = millis();
    sample = reading;
    if (!learning)
        return;
    const auto state = plateau(now);
    if (state == Plateau::Stable)
    {
        shotWeight = sample.tenths;
        control.corrections({learning->group, learning->preset, sample.tenths, uint16_t(cutoff)});
    }
    if (state != Plateau::Waiting)
        learning.reset();
}

int ScaleControl::Channel::maxOvershootTenths() const
{
    // A program shot closes early, but its limit counts from the target.
    return programming() ? shotCorrection + scale::programOvershootTenths : 50;
}

ScaleControl::Channel::Plateau ScaleControl::Channel::plateau(uint32_t now)
{
    // Observe after the valve closes without keeping the group busy. Reject
    // a removed cup, a changed connection or an implausible late addition.
    if (link(now) != scale::Link::Ready || sample.interrupted || sample.tareId != tareId ||
        sample.low < cutoff - 2 || sample.high > cutoff + maxOvershootTenths())
        return Plateau::Invalid;
    if (std::abs(sample.tenths - settlement.stableWeight) > scale::settleTenths || sample.high - sample.low > scale::settleTenths)
    {
        settlement.stableWeight = sample.tenths;
        settlement.stableAt = sample.at;
    }
    // Only fresh notifications can establish a plateau, never repeated polls.
    if (int32_t(sample.at - settlement.closedAt) >= int32_t(scale::settleAfterMs) &&
        int32_t(sample.at - settlement.stableAt) >= int32_t(programming() ? scale::programSettleHoldMs : scale::settleHoldMs))
        return Plateau::Stable;
    if (uint32_t(now - settlement.closedAt) < 5000)
        return Plateau::Waiting;
    // Only programming a dose can use a moving final weight, never automatic correction.
    return programming() ? Plateau::Stable : Plateau::Invalid;
}

scale::Link ScaleControl::Channel::link(uint32_t now) const
{
    if (sample.link == scale::Link::Ready && uint32_t(now - sample.at) >= scale::staleAfterMs)
        return scale::Link::Stale;
    return sample.link;
}

int16_t ScaleControl::Channel::liveWeight(uint32_t now) const
{
    if (control.selectionSince.has_value() || link(now) != scale::Link::Ready ||
        sample.tenths <= shots::unknownWeight || sample.tenths > INT16_MAX)
        return shots::unknownWeight;
    return int16_t(sample.tenths);
}

scale::Observation ScaleControl::observe(int group, uint32_t now, bool enabled) const
{
    const auto &channel = forGroup(group);
    const auto link = enabled && !selectionSince ? channel.link(now) : scale::Link::Off;
    if constexpr (groupCount == 2)
    {
        // A shared peer still belongs to one group's observation while learning its drip,
        // even though either group can start a new shot.
        const int observedGroup = channel.learning ? int(channel.learning->group) + 1 : channel.activeGroup();
        if (observedGroup && observedGroup != group)
            return {link, scale::Phase::Idle, INT32_MIN};
    }
    return {link, channel.phase(), link == scale::Link::Ready ? channel.sample.tenths : INT32_MIN};
}

scale::Activity ScaleControl::activity(bool enabled) const
{
    scale::Activity result{session, {}};
    const uint32_t now = millis();
    for (int group = 1; group <= int(groupCount); ++group)
        result.groups[group - 1] = observe(group, now, enabled);
    return result;
}

bool ScaleControl::begin(int group, GroupHeadButtonEvent button, uint32_t now, const std::optional<WeightDose> &dose)
{
    if (group < 1 || group > 2)
        return false;
    return forGroup(group).begin(group, button, now, dose);
}

bool ScaleControl::Channel::begin(int group, GroupHeadButtonEvent button, uint32_t now, const std::optional<WeightDose> &dose)
{
    // Until an uncertain assignment is read back, the connected scale may not be the saved one.
    if (!control.selectionRecord.ready())
        return false;
    // A negative weight is tared away before any water flows.
    if (owner || saving() || link(now) != scale::Link::Ready || sample.interrupted)
        return false;
    const bool startsSession = control.startsArmedSession(button);
    if (!dose && !startsSession)
        return false;
    owner = group;
    interrupted = false;
    sessionShot = startsSession;
    // Edits wait until the scale is free, so the dose cannot change during the shot.
    shotTarget = startsSession ? control.armedWeight() : dose->target;
    // The drip carries a program shot on towards its target, so close 5 % early and at most 2 g.
    shotCorrection = startsSession ? std::min(shotTarget / 20, 20) : dose->correction;
    cutoff = shotTarget - shotCorrection;
    if (sessionShot)
        control.session = scale::Program::Running;
    halfway = {};
    learning.reset();
    ++tareId;
    taring = true;
    nearZero = false;
    started = now;
    return true;
}

bool ScaleControl::Channel::owns(int group) const { return owner == group; }
bool ScaleControl::owns(int group) const { return forGroup(group).owns(group); }

void ScaleControl::release(int group) { forGroup(group).release(group); }

void ScaleControl::Channel::release(int group)
{
    if (owns(group))
    {
        if (taring) scale::cancelTare(slot);
        // A weight that settles after the valve closed replaces this one.
        if (settled())
            shotWeight = link(millis()) == scale::Link::Ready ? sample.tenths : shots::unknownWeight;
        if (sessionShot && control.session != scale::Program::Failed && !control.sessionResult.group)
            control.finishSession(false);
        journal.condition(Code::ScaleReadingLost, uint8_t(group), false);
        sessionShot = false;
        owner = 0;
        taring = false;
    }
}

void ScaleControl::Channel::confirmClosure(uint32_t now, uint64_t amount)
{
    settlement = {sample.tenths, now, now, amount};
}

ScaleControl::Progress ScaleControl::Channel::abortShot(ScaleAbort cause) const
{
    journal.record(Code::ScaleAborted, uint8_t(owner), int32_t(cause));
    return Progress::Abort;
}

ScaleControl::Progress ScaleControl::Channel::settleSession(uint32_t now)
{
    const auto state = plateau(now);
    if (state == Plateau::Waiting)
        return Progress::Settling;
    if (state == Plateau::Invalid)
        return abortShot(ScaleAbort::InvalidSettlement);
    shotWeight = sample.tenths;
    control.sessionResult = learnedDose();
    return Progress::Reached;
}

ScaleControl::Progress ScaleControl::Channel::progress(Preset preset, uint64_t amount, uint32_t now)
{
    if (!owner || !isPreset(preset))
        return Progress::Abort;
    if (sessionShot && control.session == scale::Program::Saving)
        return settleSession(now);
    if (sessionShot && control.session == scale::Program::Failed)
        return Progress::Abort; // The user canceled the session from the app.
    const bool ready = link(now) == scale::Link::Ready;
    if (!taring && !sessionShot)
    {
        journal.condition(Code::ScaleReadingLost, uint8_t(owner), !ready);
        interrupted |= !ready || sample.interrupted || sample.tareId != tareId;
        if (!ready)
            return Progress::Running;
        if (sample.low < scale::minimumTenths)
        {
            journal.record(Code::ScaleCupRemoved, uint8_t(owner), sample.low);
            return Progress::Abort;
        }
        return progressPour(preset, amount, now);
    }
    // Before its tare a negative weight is an offset to clear; after it, a lifted cup.
    const bool tared = !taring || sample.tareId == tareId;
    if (!ready || sample.interrupted)
        return abortShot(ScaleAbort::LinkLost);
    if (tared && sample.low < scale::minimumTenths)
        return abortShot(ScaleAbort::CupRemoved);
    if (taring)
        return progressTare(now);
    if (sample.tareId != tareId)
        return abortShot(ScaleAbort::TareChanged);
    if (uint32_t(now - started) >= 90000)
        return abortShot(ScaleAbort::PourTimeout);
    return progressPour(preset, amount, now);
}

std::optional<ScaleAbort> ScaleControl::Channel::zeroFailure() const
{
    if (sample.tareId != tareId)
        return ScaleAbort::TareChanged;
    if (sample.low < scale::minimumTenths)
        return ScaleAbort::CupRemoved;
    if (sample.low < -scale::zeroTenths || sample.high > scale::zeroTenths)
        return ScaleAbort::WaterInterlock;
    return std::nullopt;
}

bool ScaleControl::Channel::confirmZero()
{
    // The keypad scan may have outlasted the zero that authorized this opening.
    sample = scale::pollClient(slot, true);
    if (link(millis()) != scale::Link::Ready || sample.interrupted)
        abortShot(ScaleAbort::LinkLost);
    else if (const auto cause = zeroFailure())
        abortShot(*cause);
    else
        return true;
    return false;
}

ScaleControl::Progress ScaleControl::Channel::progressTare(uint32_t now)
{
    if (uint32_t(now - started) >= 3000)
        return abortShot(ScaleAbort::TareTimeout);
    if (const bool zero = !zeroFailure(); !zero || !nearZero)
    {
        nearZero = zero;
        zeroAt = sample.at;
        return Progress::Taring;
    }
    if (uint32_t(sample.at - zeroAt) < 100)
        return Progress::Taring;
    taring = false;
    started = now;
    return Progress::Running;
}

ScaleControl::Progress ScaleControl::Channel::progressPour(Preset preset, uint64_t amount, uint32_t now)
{
    if (sample.high < cutoff)
    {
        // A pour only gets heavier, so a lower reading shows that a knock lifted the stored one.
        if (sample.tenths * 2 < shotTarget)
            halfway = {};
        else if (!halfway.weight || sample.tenths < halfway.weight)
            halfway = {sample.tenths, amount};
        return Progress::Running;
    }
    // Reject both the flow-meter dose and the correction on an implausible peak.
    if (!interrupted && (sample.high > cutoff + 50 || sample.tenths < cutoff - 2))
        return abortShot(ScaleAbort::ImplausiblePeak);
    shotWeight = sample.tenths;
    if (sessionShot)
    {
        stopWeight = sample.high; // A batch whose peak crossed the cutoff ends at that peak.
        control.session = scale::Program::Saving;
        return Progress::Settling;
    }
    if (!interrupted)
    {
        confirmClosure(now, amount);
        learning.emplace(CorrectionSlot{unsigned(owner - 1), preset});
    }
    return Progress::Reached;
}
