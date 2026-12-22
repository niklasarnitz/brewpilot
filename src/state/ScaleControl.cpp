#include "state/ScaleControl.h"
#include "Log.h"
#include "ble/ScaleClient.h"
#include "ble/Shots.h"
#include "storage/Diagnostics.h"
#include "storage/DoseControl.h"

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
constexpr uint8_t selectionContext = uint8_t(diagnostics::Setting::Scale);
constexpr std::array perLitreKeys{PreferenceKey::PulsesPerLitreGroupOne, PreferenceKey::PulsesPerLitreGroupTwo};

// 1 g counts as 1 ml; zero when the count does not fit the 16-bit status field.
uint32_t perLitre(uint32_t pulses, int32_t tenths)
{
    const uint64_t value = (uint64_t(pulses) * 10000 + tenths / 2) / tenths;
    return value <= UINT16_MAX ? uint32_t(value) : 0;
}
} // namespace

ScaleControl::ScaleControl(Programming &reservation)
    : reservation(reservation), channels{{{*this, scale::ClientSlot::Primary},
#if GROUP_TWO_ACTIVE && GROUP_ONE_ACTIVE
                                           {*this, scale::ClientSlot::Secondary},
#endif
                                          }} {}

ScaleControl::Channel::Channel(ScaleControl &control, scale::ClientSlot slot) : control(control), slot(slot) {}

void ScaleControl::loadSelection(PreferenceHelper &preferences)
{
    scale::Identity identity{};
    selectionRead = preferences.readScaleIdentity(identity, secondarySelection);
    if (selectionRead == Read::Loaded)
    {
        selection = identity;
        selectionSince = millis();
    }
    if (selectionRead == Read::Unavailable)
        selectionLoadAttempt = millis();
    journal.condition(Code::SettingsUnreadable, selectionContext,
                      selectionRead == Read::Unavailable || selectionRead == Read::Unreadable);
}

void ScaleControl::recoverSelection(PreferenceHelper &preferences)
{
    constexpr uint32_t retryMs = 5000;
    if (selectionRead == Read::Unavailable && uint32_t(millis() - selectionLoadAttempt) >= retryMs)
        loadSelection(preferences);
}

void ScaleControl::beginCalibrationRead() { pendingCalibrationRead.fill(true); }

bool ScaleControl::calibrationReadPending() const { return pendingCalibrationRead[0] || pendingCalibrationRead[1]; }

const std::array<uint16_t, 2> &ScaleControl::calibrationValues() const { return pulsesPerLitre; }

void ScaleControl::readCalibration(PreferenceHelper &preferences)
{
    for (unsigned i = 0; i < perLitreKeys.size(); ++i)
    {
        if (!pendingCalibrationRead[i])
            continue;
        uint32_t value = 0;
        const auto status = preferences.readULong(perLitreKeys[i], value);
        pendingCalibrationRead[i] = status == Read::Unavailable;
        if (status == Read::Loaded || status == Read::Missing)
            pulsesPerLitre[i] = value <= UINT16_MAX ? uint16_t(value) : 0;
        if (status == Read::Unreadable || status == Read::Unavailable || value > UINT16_MAX)
            journal.record(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::CalibrationOne) + i);
    }
}

void ScaleControl::saveCalibration(PreferenceHelper &preferences, const Learned &learned)
{
    const unsigned index = learned.group - 1;
    const bool saved = preferences.setULong(perLitreKeys[index], learned.pulses);
    if (saved)
    {
        pulsesPerLitre[index] = uint16_t(learned.pulses);
        pendingCalibrationRead[index] = false;
    }
    appLog("BREW", "Group %d: %" PRIu32 " pulses per litre %s", learned.group, learned.pulses, saved ? "saved" : "NOT saved");
    finishSession(saved);
}

bool ScaleControl::editBlocked(bool busy) const { return busy || anyActive() || reservation.busy() || !settled(); }

uint8_t ScaleControl::search(bool busy)
{
    if (editBlocked(busy))
        return 1;
    searchedAt = millis();
    scale::searchClient(true);
    return 0;
}

void ScaleControl::endSearch()
{
    searchedAt.reset();
    scale::searchClient(false);
}

uint8_t ScaleControl::setScaleAssignments(const scale::Identity &primary, std::optional<scale::Identity> secondary,
                                          bool busy, PreferenceHelper &preferences)
{
    if (!scale::validIdentity(primary))
        return 3;
    if (secondary)
    {
        if constexpr (groupCount == 1)
            return 3;
        else if (!scale::validIdentity(*secondary) || scale::samePeer(primary, *secondary))
            return 3;
    }
    if (selection == primary)
    {
        if constexpr (groupCount == 1)
            return 0;
        else if (secondarySelection == secondary)
            return 0;
    }
    if (editBlocked(busy))
        return 1;
    if (selectionRead == Read::Unavailable)
        return 2; // A group-specific edit cannot replace an assignment we could not read.
    if (!preferences.writeScaleIdentity(primary, secondary))
    {
        journal.record(Code::SettingsWrite, selectionContext);
        return 2;
    }
    endSearch();
    selection = primary;
    secondarySelection = secondary;
    selectionSince = millis();
    selectionRead = Read::Loaded;
    journal.condition(Code::SettingsUnreadable, selectionContext, false);
    return 0;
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
    primary.update(scale::pollClient(connect, primary.tareRequest(), primary.requiresLiveScale() && !primary.taring));
    if constexpr (groupCount == 2)
    {
        auto &secondary = channels.back();
        secondary.update(scale::pollClient(scale::ClientSlot::Secondary, connect && secondarySelection.has_value(),
                                          secondary.tareRequest(), secondary.requiresLiveScale() && !secondary.taring));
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

uint8_t ScaleControl::program(scale::Program command, uint16_t weight)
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
        calibrate(0, group);
}

uint8_t ScaleControl::calibrate(uint8_t command, int group)
{
    return change(command ? scale::Program::Armed : scale::Program::Idle, 0, group);
}

uint8_t ScaleControl::change(scale::Program state, uint16_t targetWeight, int targetGroup)
{
    using scale::Program;
    if (state == Program::Idle)
    {
        // A running shot aborts in progress(); a reached target is always saved.
        if (targetGroup != calibrationGroup)
            return 0;
        if (session == Program::Saving)
            return 1;
        reservation.release(ProgrammingTarget::SCALE);
        session = session == Program::Running ? Program::Failed : Program::Idle;
        return 0;
    }
    const bool calibrating = targetGroup != 0;
    // The other kind's open session, and any session shot until its result is saved, come first.
    if (anyActive() ||
        (reservesProgramming() && (bool(calibrationGroup) != calibrating || session >= Program::Running)))
        return 1;
    if (!reservesProgramming())
    {
        // Only calibration can arm without first opening a session.
        if (!calibrating && state == Program::Armed)
            return reservation.busy() ? 1 : 3;
        if (!reservation.claim(ProgrammingTarget::SCALE))
            return 1;
    }
    session = state;
    teachingTarget = targetWeight;
    calibrationGroup = targetGroup;
    sessionAt = millis();
    calibrationReady = calibrationGroup && forGroup(calibrationGroup).link(sessionAt) == scale::Link::Ready;
    return 0;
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

void ScaleControl::update(scale::Sample reading)
{
    channels.front().update(reading);
}

void ScaleControl::Channel::update(scale::Sample reading)
{
    const uint32_t now = millis();
    const auto previousGeneration = sample.receivedGeneration;
    sample = reading;
    control.updateSession(*this, now, previousGeneration);
    if (!learning)
        return;
    const auto state = plateau(now);
    if (state == Plateau::Stable)
    {
        shotWeight = sample.tenths;
        learning->settings.recordCorrection(learning->group, learning->preset, sample.tenths, cutoff);
    }
    if (state != Plateau::Waiting)
        learning.reset();
}

void ScaleControl::updateSession(const Channel &channel, uint32_t now, uint32_t previousGeneration)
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
        if (sample.interrupted || (calibrationReady && (!ready || previousGeneration != sample.receivedGeneration)))
        {
            journal.record(Code::ScaleSessionFailed, calibrationGroup, 2); // Disconnected while armed.
            finishSession(false);
        }
        calibrationReady = ready;
    }
}

ScaleControl::Channel::Plateau ScaleControl::Channel::plateau(uint32_t now)
{
    // Observe after the valve closes without keeping the group busy. Reject
    // a removed cup, a changed connection or an implausible late addition.
    if (link(now) != scale::Link::Ready || sample.interrupted || sample.receivedGeneration != shotGeneration ||
        sample.tareId != tareId ||
        sample.low < cutoff - 2 || sample.high > cutoff + (calibrating() ? 300 : 50))
        return Plateau::Invalid;
    if (std::abs(sample.tenths - settlement.stableWeight) > scale::settleTenths || sample.high - sample.low > scale::settleTenths)
    {
        settlement.stableWeight = sample.tenths;
        settlement.stableAt = sample.at;
    }
    // Only fresh notifications can establish a plateau, never repeated polls.
    if (int32_t(sample.at - settlement.closedAt) >= 1500 && int32_t(sample.at - settlement.stableAt) >= 500)
        return Plateau::Stable;
    if (uint32_t(now - settlement.closedAt) < 5000)
        return Plateau::Waiting;
    // Only programming a dose can use a moving final weight, never meter calibration or automatic correction.
    return programming() ? Plateau::Stable : Plateau::Invalid;
}

scale::Link ScaleControl::Channel::link(uint32_t now) const
{
    if (sample.link == scale::Link::Ready && (!sample.current() || uint32_t(now - sample.at) >= scale::staleAfterMs))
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

bool ScaleControl::begin(int group, GroupHeadButtonEvent dose, uint32_t now, bool byWeight)
{
    if (group < 1 || group > 2)
        return false;
    return forGroup(group).begin(group, dose, now, byWeight);
}

bool ScaleControl::Channel::begin(int group, GroupHeadButtonEvent dose, uint32_t now, bool byWeight)
{
    // A negative weight is tared away before any water flows.
    if (owner || saving() || link(now) != scale::Link::Ready || sample.interrupted)
        return false;
    const bool startsSession = control.startsArmedSession(dose, group);
    if ((!byWeight || dose == GroupHeadButtonEvent::CONTINUOUS) && !startsSession)
        return false;
    owner = group;
    shotGeneration = sample.receivedGeneration;
    interrupted = false;
    shotTarget = 0;
    shotCorrection = 0;
    sessionShot = startsSession;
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

bool ScaleControl::Channel::requiresLiveScale() const { return sessionShot; }

uint32_t ScaleControl::Channel::sampleTime() const { return sample.at; }
scale::ClientSlot ScaleControl::Channel::clientSlot() const { return slot; }

bool ScaleControl::Channel::permitsWater() const
{
    // The candidate frame already passed tare/session checks in progress(). A loss or
    // staleness can still race the GPIO commit.
    return link(millis()) == scale::Link::Ready;
}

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

ScaleControl::Progress ScaleControl::Channel::progress(Preset preset, uint32_t pulses, uint32_t now, DoseControl &settings)
{
    if (!owner || unsigned(preset) > unsigned(Preset::None) || (preset == Preset::None && !calibrating()))
        return Progress::Abort;
    if (sessionShot && control.session == scale::Program::Saving)
        return settleSession(preset, now);
    if (sessionShot && control.session == scale::Program::Failed)
        return Progress::Abort; // The user canceled the session from the app.
    const bool ready = link(now) == scale::Link::Ready;
    const bool gap = sample.interrupted || sample.receivedGeneration != shotGeneration;
    if (!taring && !sessionShot)
    {
        journal.condition(Code::ScaleReadingLost, uint8_t(owner), !ready);
        interrupted |= !ready || gap || sample.tareId != tareId;
        if (!ready)
            return Progress::Running;
        if (sample.low < scale::minimumTenths)
        {
            journal.record(Code::ScaleCupRemoved, uint8_t(owner), sample.low);
            return Progress::Abort;
        }
        return progressPour(preset, pulses, now, settings);
    }
    // Before its tare a negative weight is an offset to clear; after it, a lifted cup.
    const bool tared = !taring || sample.tareId == tareId;
    if (!ready || gap)
        return abortShot(ScaleAbort::LinkLost);
    if (tared && sample.low < scale::minimumTenths)
        return abortShot(ScaleAbort::CupRemoved);
    if (taring)
        return progressTare(preset, now, settings);
    if (sample.tareId != tareId)
        return abortShot(ScaleAbort::TareChanged);
    if (uint32_t(now - started) >= 90000)
        return abortShot(ScaleAbort::PourTimeout);
    return progressPour(preset, pulses, now, settings);
}

ScaleControl::Progress ScaleControl::Channel::progressTare(Preset preset, uint32_t now, const DoseControl &settings)
{
    if (uint32_t(now - started) >= 3000)
        return abortShot(ScaleAbort::TareTimeout);
    if (const bool zero = sample.tareId == tareId && sample.low >= -scale::zeroTenths && sample.high <= scale::zeroTenths;
        !zero || !nearZero)
    {
        nearZero = zero;
        zeroAt = sample.at;
        return Progress::Taring;
    }
    if (uint32_t(sample.at - zeroAt) < 100)
        return Progress::Taring;
    taring = false;
    started = now;
    if (!calibrating())
    {
        const auto index = unsigned(preset);
        const auto &config = settings.settings();
        shotTarget = sessionShot ? control.teachingTarget : uint16_t(config.targets[index]);
        shotCorrection = sessionShot ? 0 : config.corrections[owner - 1][index].offsetTenths(shotTarget);
        cutoff = shotTarget - shotCorrection;
    }
    return Progress::Running;
}

ScaleControl::Progress ScaleControl::Channel::progressPour(Preset preset, uint32_t pulses, uint32_t now, DoseControl &settings)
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
        learning.emplace(CorrectionSlot{settings, unsigned(owner - 1), preset});
    }
    return Progress::Reached;
}
