#include "state/ScaleControl.h"
#include "Log.h"
#include "ble/ScaleClient.h"
#include "domain/Shots.h"
#include "storage/Diagnostics.h"

#include <Arduino.h>
#include <algorithm>
#include <cstdlib>
#include <inttypes.h>
#include <utility>

namespace
{
using diagnostics::Code;
using diagnostics::ScaleAbort;
using diagnostics::journal;
using Read = PreferenceHelper::Read;
constexpr std::array perLitreKeys{PreferenceKey::PulsesPerLitreGroupOne, PreferenceKey::PulsesPerLitreGroupTwo};

// 1 g counts as 1 ml; zero when the count does not fit the 16-bit status field.
uint32_t perLitre(uint32_t pulses, int32_t tenths)
{
    const uint64_t value = (uint64_t(pulses) * 10000 + tenths / 2) / tenths;
    return value <= UINT16_MAX ? uint32_t(value) : 0;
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
    scale::Identity identity{};
    const auto read = preferences.readScaleIdentity(identity, secondarySelection);
    if (read == Read::Loaded)
    {
        selection = identity;
        selectionSince = millis();
    }
    selectionRecord.loaded(read);
}

void ScaleControl::loadCalibration(PreferenceHelper &preferences)
{
    for (unsigned i = 0; i < calibrationRecords.size(); ++i)
        readCalibration(preferences, i);
}

void ScaleControl::recover(PreferenceHelper &preferences)
{
    if (selectionRecord.readDue())
        loadSelection(preferences);
    for (unsigned i = 0; i < calibrationRecords.size(); ++i)
        if (calibrationRecords[i].readDue())
            readCalibration(preferences, i);
}

void ScaleControl::readCalibration(PreferenceHelper &preferences, unsigned index)
{
    uint32_t value = 0;
    auto read = preferences.readULong(perLitreKeys[index], value);
    if (value > UINT16_MAX)
        read = Read::Unreadable;
    calibrationRecords[index].loaded(read);
    if (calibrationRecords[index].ready())
        pulsesPerLitre[index] = uint16_t(value);
    else if (value > UINT16_MAX)
        pulsesPerLitre[index] = 0;
}

void ScaleControl::saveCalibration(PreferenceHelper &preferences, const Learned &learned)
{
    const unsigned index = learned.group - 1;
    const bool saved = preferences.setULong(perLitreKeys[index], learned.pulses);
    if (saved)
    {
        pulsesPerLitre[index] = uint16_t(learned.pulses);
        calibrationRecords[index].loaded(Read::Loaded);
    }
    appLog("BREW", "Group %d: %" PRIu32 " pulses per litre %s", learned.group, learned.pulses, saved ? "saved" : "NOT saved");
    finishSession(saved);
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
    if (selection == primary)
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
    if (!preferences.writeScaleIdentity(primary, secondary))
    {
        journal.record(Code::SettingsWrite, uint8_t(diagnostics::Setting::Scale));
        return CommandResult::StorageError;
    }
    endSearch();
    selection = primary;
    secondarySelection = secondary;
    selectionSince = millis();
    selectionRecord.loaded(Read::Loaded);
    return CommandResult::Ok;
}

CommandResult ScaleControl::clearScaleAssignments(bool busy, PreferenceHelper &preferences)
{
    // An unreadable record has no selection, but it is still there to remove.
    if (!selection && selectionRecord.ready())
        return CommandResult::Ok;
    if (editBlocked(busy))
        return CommandResult::Busy;
    if (selectionRecord.state() == RecordState::Unavailable)
        return CommandResult::StorageError; // The assignment would return with the next successful read.
    if (!preferences.removeScaleIdentity())
    {
        journal.record(Code::SettingsWrite, uint8_t(diagnostics::Setting::Scale));
        return CommandResult::StorageError;
    }
    endSearch();
    selection.reset();
    secondarySelection.reset();
    selectionSince = millis();
    selectionRecord.loaded(Read::Missing);
    return CommandResult::Ok;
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

CommandResult ScaleControl::program(scale::Program command, uint16_t weight)
{
    return change(command, weight, 0);
}

scale::Program ScaleControl::teachingState() const
{
    return calibrationGroup ? scale::Program::Idle : session;
}

void ScaleControl::disarmTeaching()
{
    if (teachingState() == scale::Program::Open || teachingState() == scale::Program::Armed)
        program(scale::Program::Idle, 0);
}

void ScaleControl::disarmCalibration(int group)
{
    if (calibrationState() == doses::Calibration::Armed && calibrationTarget() == group)
        calibrate(false, group);
}

CommandResult ScaleControl::calibrate(bool arm, int group)
{
    return change(arm ? scale::Program::Armed : scale::Program::Idle, 0, group);
}

CommandResult ScaleControl::change(scale::Program state, uint16_t targetWeight, int targetGroup)
{
    using scale::Program;
    if (state == Program::Idle)
    {
        // A running shot aborts in progress(); a reached target is always saved.
        if (targetGroup != calibrationGroup)
            return CommandResult::Ok;
        if (session == Program::Saving)
            return CommandResult::Busy;
        reservation.release(ProgrammingTarget::SCALE);
        session = session == Program::Running ? Program::Failed : Program::Idle;
        return CommandResult::Ok;
    }
    const bool calibrating = targetGroup != 0;
    // The other kind's open session, and any session shot until its result is saved, come first.
    if (anyActive() ||
        (reservesProgramming() && (bool(calibrationGroup) != calibrating || session >= Program::Running)))
        return CommandResult::Busy;
    if (!reservesProgramming())
    {
        // Only calibration can arm without first opening a session.
        if (!calibrating && state == Program::Armed)
            return reservation.busy() ? CommandResult::Busy : CommandResult::Invalid;
        if (!reservation.claim(ProgrammingTarget::SCALE))
            return CommandResult::Busy;
    }
    session = state;
    teachingTarget = targetWeight;
    calibrationGroup = targetGroup;
    sessionAt = millis();
    calibrationReady = calibrationGroup && forGroup(calibrationGroup).link(sessionAt) == scale::Link::Ready;
    return CommandResult::Ok;
}

bool ScaleControl::enabled() const
{
    return session == scale::Program::Open || session == scale::Program::Armed ||
           std::any_of(channels.begin(), channels.end(), [](const auto &channel) { return channel.sessionShot; });
}

uint32_t ScaleControl::Channel::tareRequest() const { return taring ? tareId : 0; }

bool ScaleControl::startsArmedSession(GroupHeadButtonEvent dose, int group) const
{
    const bool continuous = dose == GroupHeadButtonEvent::CONTINUOUS;
    return session == scale::Program::Armed && (calibrationGroup ? group == calibrationGroup && continuous : !continuous);
}

bool ScaleControl::required(GroupHeadButtonEvent dose, int group) const
{
    // The session's group starts no water until its result is written: begin() refuses every key during Saving.
    return savingForGroup(group) || startsArmedSession(dose, group);
}

bool ScaleControl::savingForGroup(int group) const
{
    return session == scale::Program::Saving && group == sessionResult.group;
}

uint32_t ScaleControl::Channel::estimatePulses() const
{
    const auto &history = control.history;
    const auto points = control.points;
    const Point stop = history[points - 1];
    const int excess = sample.tenths - cutoff;
    if (excess <= 0)
        return stop.pulses;
    // Shift the actual crossing back by the excess, including any BLE step past the target.
    const int wanted = stop.weight - excess;
    for (unsigned i = 1; i < points; ++i)
    {
        const auto &a = history[i - 1];
        const auto &b = history[i];
        if (wanted < a.weight || wanted > b.weight)
            continue;
        const int span = b.weight - a.weight;
        return a.pulses + (uint64_t(b.pulses - a.pulses) * (wanted - a.weight) + span / 2) / span;
    }
    return 0; // No measured flow around the requested weight. Keep the previous dose.
}

ScaleControl::Learned ScaleControl::learned() const { return sessionResult; }

void ScaleControl::finishSession(bool saved)
{
    reservation.release(ProgrammingTarget::SCALE);
    session = saved ? scale::Program::Saved : scale::Program::Failed;
    sessionResult = {};
}

doses::Calibration ScaleControl::calibrationState() const
{
    // Calibration has no Open state, so each of its states is one lower on the wire.
    static_assert(int(doses::Calibration::Armed) == int(scale::Program::Armed) - 1 &&
                  int(doses::Calibration::Failed) == int(scale::Program::Failed) - 1);
    return doses::Calibration(calibrationGroup && session != scale::Program::Idle ? uint8_t(session) - 1 : 0);
}

int ScaleControl::calibrationTarget() const
{
    return session != scale::Program::Idle ? calibrationGroup : 0;
}

int ScaleControl::armedCalibrationGroup() const
{
    return session == scale::Program::Armed ? calibrationGroup : 0;
}

bool ScaleControl::Channel::calibrating() const { return sessionShot && control.calibrationGroup; }

bool ScaleControl::Channel::programming() const { return sessionShot && !control.calibrationGroup; }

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

// A calibration weighs no shot.
bool ScaleControl::Channel::settled() const
{
    return !learning && (control.calibrationGroup || !saving());
}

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
    control.updateSession(*this, now);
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

void ScaleControl::updateSession(const Channel &channel, uint32_t now)
{
    if ((session == scale::Program::Open || session == scale::Program::Armed) &&
        uint32_t(now - sessionAt) >= scale::sessionTimeoutMs)
        finishSession(false);
    else if (calibrationGroup && session == scale::Program::Armed)
    {
        if constexpr (groupCount == 2)
            if (&channel != &forGroup(calibrationGroup)) return;
        // Allow initial discovery, but never carry an arm across a disconnect between polls.
        const auto &sample = channel.sample;
        const bool ready = channel.link(now) == scale::Link::Ready;
        if (sample.interrupted || (calibrationReady && !ready))
        {
            journal.record(Code::ScaleSessionFailed, calibrationGroup, 2); // Disconnected while armed.
            finishSession(false);
        }
        calibrationReady = ready;
    }
}

int ScaleControl::Channel::maxOvershootTenths() const
{
    if (calibrating())
        return 300;
    return programming() ? scale::programOvershootTenths : 50;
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
    // Only programming a dose can use a moving final weight, never meter calibration or automatic correction.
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
    scale::Activity result{teachingState(), uint8_t(calibrationState()), uint8_t(calibrationTarget()), pulsesPerLitre, {}};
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
    // A negative weight is tared away before any water flows.
    if (owner || saving() || link(now) != scale::Link::Ready || sample.interrupted)
        return false;
    const bool startsSession = control.startsArmedSession(button, group);
    if (!dose && !startsSession)
        return false;
    owner = group;
    interrupted = false;
    sessionShot = startsSession;
    // Edits wait until the scale is free, so the dose cannot change during the shot.
    shotTarget = startsSession ? control.armedWeight() : dose->target;
    shotCorrection = startsSession ? 0 : dose->correction;
    cutoff = shotTarget - shotCorrection;
    if (sessionShot)
    {
        control.session = scale::Program::Running;
        control.points = 0;
    }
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

void ScaleControl::Channel::confirmClosure(uint32_t now, uint32_t pulses)
{
    settlement = {sample.tenths, now, now, pulses};
}

ScaleControl::Progress ScaleControl::Channel::abortShot(ScaleAbort cause) const
{
    journal.record(Code::ScaleAborted, uint8_t(owner), int32_t(cause));
    return Progress::Abort;
}

ScaleControl::Progress ScaleControl::Channel::settleSession(Preset preset, uint32_t now)
{
    const auto state = plateau(now);
    if (state == Plateau::Waiting)
        return Progress::Settling;
    if (state == Plateau::Invalid)
        return abortShot(ScaleAbort::InvalidSettlement);
    shotWeight = sample.tenths;
    const auto learned = calibrating() ? perLitre(settlement.pulses, sample.tenths) : estimatePulses();
    if (calibrating() && learned < 2)
        return abortShot(ScaleAbort::NoLearnableFlow);
    control.sessionResult = {preset, owner, learned};
    return Progress::Reached;
}

ScaleControl::Progress ScaleControl::Channel::progress(Preset preset, uint32_t pulses, uint32_t now)
{
    if (!owner || unsigned(preset) > unsigned(Preset::None) || (preset == Preset::None && !calibrating()))
        return Progress::Abort;
    if (sessionShot && control.session == scale::Program::Saving)
        return settleSession(preset, now);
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
        return progressPour(preset, pulses, now);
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
    return progressPour(preset, pulses, now);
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

ScaleControl::Progress ScaleControl::Channel::progressPour(Preset preset, uint32_t pulses, uint32_t now)
{
    if (calibrating())
    {
        if (sample.high < doses::calibrationTenths)
            return Progress::Running;
        if (pulses < 2) // A single edge cannot establish a flow interval.
            return abortShot(ScaleAbort::InsufficientPulses);
        cutoff = doses::calibrationTenths;
        control.session = scale::Program::Saving;
        return Progress::Settling;
    }
    // A batch whose peak crossed the target ends at that peak: the pulses of this pass are the closest match.
    auto &points = control.points;
    auto &history = control.history;
    if (const int weight = sessionShot && sample.high >= cutoff ? sample.high : sample.tenths;
        sessionShot && weight > 1 && (!points || weight > history[points - 1].weight))
    {
        if (points == history.size())
        {
            std::move(history.begin() + 1, history.end(), history.begin());
            --points;
        }
        history[points++] = {weight, pulses};
    }
    if (sample.high < cutoff)
        return Progress::Running;
    // Reject both the flow-meter dose and the correction on an implausible peak.
    if (!interrupted && (sample.high > cutoff + 50 || sample.tenths < cutoff - 2))
        return abortShot(ScaleAbort::ImplausiblePeak);
    shotWeight = sample.tenths;
    if (sessionShot)
    {
        control.session = scale::Program::Saving;
        return Progress::Settling;
    }
    if (!interrupted)
    {
        confirmClosure(now, pulses);
        learning.emplace(CorrectionSlot{unsigned(owner - 1), preset});
    }
    return Progress::Reached;
}
