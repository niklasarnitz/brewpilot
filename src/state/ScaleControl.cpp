#include "state/ScaleControl.h"
#include "ble/ScaleClient.h"
#include "ble/Shots.h"
#include "storage/Diagnostics.h"
#include "storage/DoseControl.h"

#include <Arduino.h>
#include <algorithm>
#include <cstdlib>

namespace
{
using diagnostics::Code;
using diagnostics::ScaleAbort;
using diagnostics::journal;
using Read = PreferenceHelper::Read;
constexpr uint8_t selectionContext = uint8_t(diagnostics::Setting::Scale);

// 1 g counts as 1 ml; zero when the count does not fit the 16-bit status field.
uint32_t perLitre(uint32_t pulses, int32_t tenths)
{
    const uint64_t value = (uint64_t(pulses) * 10000 + tenths / 2) / tenths;
    return value <= UINT16_MAX ? uint32_t(value) : 0;
}
} // namespace

ScaleControl::ScaleControl(Programming &reservation) : reservation(reservation) {}

void ScaleControl::loadSelection(PreferenceHelper &preferences)
{
    scale::Identity identity{};
    selectionRead = preferences.readScaleIdentity(identity);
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

uint8_t ScaleControl::setScaleIdentity(const scale::Identity &identity, bool busy, PreferenceHelper &preferences)
{
    if (!scale::validIdentity(identity))
        return 3;
    if (selection && *selection == identity)
        return 0;
    if (busy || owner || reservation.busy() || learning)
        return 1;
    if (!preferences.writeScaleIdentity(identity))
    {
        journal.record(Code::SettingsWrite, selectionContext);
        return 2;
    }
    selection = identity;
    selectionSince = millis();
    selectionRead = Read::Loaded;
    journal.condition(Code::SettingsUnreadable, selectionContext, false);
    return 0;
}

const std::optional<scale::Identity> &ScaleControl::scaleIdentity() const { return selection; }

void ScaleControl::poll(bool enabled)
{
    const bool connect = enabled && selection && !selectionSince.has_value();
    update(scale::pollClient(connect, tareRequest(), requiresLiveScale() && !taring));
    // Keep polling disabled until the radio task has shut down the old peer and cleared its samples.
    if (selectionSince.has_value())
    {
        if (scale::selectClientScale(selection))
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
    return !calibration && session == scale::Program::Armed ? sessionTarget : 0;
}

void ScaleControl::invalidateCorrection(const std::array<bool, 4> &changed)
{
    if (learning && changed[learning->dose])
        cancelCorrection();
}

void ScaleControl::cancelCorrection() { learning.reset(); }

uint8_t ScaleControl::program(scale::Program command, uint16_t weight)
{
    return change(false, command, weight);
}

uint8_t ScaleControl::calibrate(uint8_t command, int group)
{
    return change(true, command ? scale::Program::Armed : scale::Program::Idle, group);
}

uint8_t ScaleControl::change(bool calibrating, scale::Program state, uint16_t weightOrGroup)
{
    using scale::Program;
    if (state == Program::Idle)
    {
        // A running shot aborts in progress(); a reached target is always saved.
        if (calibration != calibrating)
            return 0;
        if (session == Program::Saving)
            return 1;
        reservation.release(ProgrammingTarget::SCALE);
        session = session == Program::Running ? Program::Failed : Program::Idle;
        return 0;
    }
    // The other kind's open session, and any session shot until its result is saved, come first.
    if (owner || (session >= Program::Open && session <= Program::Saving &&
                  (calibration != calibrating || session >= Program::Running)))
        return 1;
    if (!reservesProgramming())
    {
        // Only calibration can arm without first opening a session.
        if (!calibrating && state == Program::Armed)
            return reservation.busy() ? 1 : 3;
        if (!reservation.claim(ProgrammingTarget::SCALE))
            return 1;
    }
    calibration = calibrating;
    session = state;
    sessionTarget = weightOrGroup;
    sessionAt = millis();
    calibrationReady = calibration && link(sessionAt) == scale::Link::Ready;
    return 0;
}

bool ScaleControl::enabled() const
{
    return session == scale::Program::Open || session == scale::Program::Armed || sessionShot;
}

uint32_t ScaleControl::tareRequest() const { return taring ? tareId : 0; }

bool ScaleControl::required(GroupHeadButtonEvent dose, int group) const
{
    // The session's group starts no water until its result is written: begin() refuses every key during Saving.
    const bool continuous = dose == GroupHeadButtonEvent::CONTINUOUS;
    return savingForGroup(group) ||
           (session == scale::Program::Armed && (calibration ? group == sessionTarget && continuous : !continuous));
}

bool ScaleControl::savingForGroup(int group) const
{
    return session == scale::Program::Saving && group == sessionResult.group;
}

uint32_t ScaleControl::estimatePulses() const
{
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
    return doses::Calibration(calibration && session != scale::Program::Idle ? uint8_t(session) - 1 : 0);
}

int ScaleControl::calibrationTarget() const
{
    return calibration && session != scale::Program::Idle ? sessionTarget : 0;
}

bool ScaleControl::calibrating() const { return sessionShot && calibration; }

bool ScaleControl::programming() const { return sessionShot && !calibration; }

uint8_t ScaleControl::activeGroup() const { return uint8_t(owner); }

scale::Phase ScaleControl::phase() const
{
    if (!owner) return scale::Phase::Idle;
    if (taring) return scale::Phase::Taring;
    return session == scale::Program::Saving ? scale::Phase::Settling : scale::Phase::Running;
}

bool ScaleControl::reservesProgramming() const
{
    return session >= scale::Program::Open && session <= scale::Program::Saving;
}

// A calibration weighs no shot.
bool ScaleControl::settled() const { return !learning && (calibration || session != scale::Program::Saving); }

int16_t ScaleControl::lastShotWeight() const
{
    return int16_t(std::clamp(shotWeight, int(shots::unknownWeight), int(INT16_MAX)));
}

uint16_t ScaleControl::lastShotTarget() const { return shotTarget; }

int16_t ScaleControl::lastShotCorrection() const { return int16_t(shotCorrection); }

void ScaleControl::update(scale::Sample reading)
{
    const uint32_t now = millis();
    const auto previousGeneration = sample.receivedGeneration;
    sample = reading;
    if ((session == scale::Program::Open || session == scale::Program::Armed) &&
        uint32_t(now - sessionAt) >= scale::sessionTimeoutMs)
        finishSession(false);
    else if (calibration && session == scale::Program::Armed)
    {
        // Allow initial discovery, but never carry an arm across a disconnect between polls.
        const bool ready = link(now) == scale::Link::Ready;
        if (sample.interrupted || (calibrationReady && (!ready || previousGeneration != sample.receivedGeneration)))
        {
            journal.record(Code::ScaleSessionFailed, uint8_t(sessionTarget), 2); // Disconnected while armed.
            finishSession(false);
        }
        calibrationReady = ready;
    }
    if (!learning)
        return;
    const auto state = plateau(now);
    if (state == Plateau::Stable)
    {
        shotWeight = sample.tenths;
        learning->settings.recordCorrection(learning->group, learning->dose, sample.tenths, cutoff);
    }
    if (state != Plateau::Waiting)
        cancelCorrection();
}

ScaleControl::Plateau ScaleControl::plateau(uint32_t now)
{
    // Observe after the valve closes without keeping the group busy. Reject
    // a removed cup, a changed connection or an implausible late addition.
    if (link(now) != scale::Link::Ready || sample.interrupted || sample.receivedGeneration != shotGeneration ||
        sample.tareId != tareId ||
        sample.low < cutoff - 2 || sample.high > cutoff + (calibrating() ? 300 : 50))
        return Plateau::Invalid;
    if (std::abs(sample.tenths - stableWeight) > scale::settleTenths || sample.high - sample.low > scale::settleTenths)
    {
        stableWeight = sample.tenths;
        stableAt = sample.at;
    }
    // Only fresh notifications can establish a plateau, never repeated polls.
    if (int32_t(sample.at - closedAt) >= 1500 && int32_t(sample.at - stableAt) >= 500)
        return Plateau::Stable;
    if (uint32_t(now - closedAt) < 5000)
        return Plateau::Waiting;
    // Only programming a dose can use a moving final weight, never meter calibration or automatic correction.
    return programming() ? Plateau::Stable : Plateau::Invalid;
}

scale::Link ScaleControl::link(uint32_t now) const
{
    if (sample.link == scale::Link::Ready && (!sample.current() || uint32_t(now - sample.at) >= scale::staleAfterMs))
        return scale::Link::Stale;
    return sample.link;
}

ScaleControl::Reading ScaleControl::reading(bool enabled) const
{
    const auto state = enabled ? link(millis()) : scale::Link::Off;
    return {state, calibration ? scale::Program::Idle : session, sample.tenths};
}

bool ScaleControl::begin(int group, GroupHeadButtonEvent dose, uint32_t now, bool byWeight)
{
    if (group < 1 || group > 2)
        return false;
    // A negative weight is tared away before any water flows.
    if (owner || session == scale::Program::Saving || (!byWeight && !enabled()) ||
        link(now) != scale::Link::Ready || sample.interrupted)
        return false;
    const bool continuous = dose == GroupHeadButtonEvent::CONTINUOUS;
    const bool startsSession = session == scale::Program::Armed &&
                               (calibration ? group == sessionTarget && continuous : !continuous);
    if (continuous && !startsSession)
        return false;
    owner = group;
    shotGeneration = sample.receivedGeneration;
    interrupted = false;
    points = 0;
    shotTarget = 0;
    shotCorrection = 0;
    sessionShot = startsSession;
    if (sessionShot)
        session = scale::Program::Running;
    cancelCorrection();
    ++tareId;
    taring = true;
    nearZero = false;
    started = now;
    return true;
}

bool ScaleControl::owns(int group) const { return owner == group; }

bool ScaleControl::requiresLiveScale() const { return sessionShot; }

uint32_t ScaleControl::sampleTime() const { return sample.at; }

bool ScaleControl::permitsWater() const
{
    // The candidate frame already passed tare/session checks in progress(). A loss or
    // staleness can still race the GPIO commit.
    return link(millis()) == scale::Link::Ready;
}

void ScaleControl::release(int group)
{
    if (owns(group))
    {
        if (taring) scale::cancelTare();
        // A weight that settles after the valve closed replaces this one.
        if (settled())
            shotWeight = link(millis()) == scale::Link::Ready ? sample.tenths : shots::unknownWeight;
        if (sessionShot && session != scale::Program::Failed && !sessionResult.group)
            finishSession(false);
        journal.condition(Code::ScaleReadingLost, uint8_t(group), false);
        sessionShot = false;
        owner = 0;
        taring = false;
    }
}

void ScaleControl::confirmClosure(uint32_t now, uint32_t pulses)
{
    closedPulses = pulses;
    closedAt = now;
    stableAt = now;
    stableWeight = sample.tenths;
}

ScaleControl::Progress ScaleControl::abortShot(ScaleAbort cause) const
{
    journal.record(Code::ScaleAborted, uint8_t(owner), int32_t(cause));
    return Progress::Abort;
}

ScaleControl::Progress ScaleControl::settleSession(GroupHeadButtonEvent dose, uint32_t now)
{
    const auto state = plateau(now);
    if (state == Plateau::Waiting)
        return Progress::Settling;
    if (state == Plateau::Invalid)
        return abortShot(ScaleAbort::InvalidSettlement);
    shotWeight = sample.tenths;
    const auto learned = calibration ? perLitre(closedPulses, sample.tenths) : estimatePulses();
    if (calibration && learned < 2)
        return abortShot(ScaleAbort::NoLearnableFlow);
    sessionResult = {dose, owner, learned};
    return Progress::Reached;
}

ScaleControl::Progress ScaleControl::progress(GroupHeadButtonEvent dose, uint32_t pulses, uint32_t now, DoseControl &settings)
{
    if (!owner || unsigned(dose) > unsigned(GroupHeadButtonEvent::CONTINUOUS) ||
        (dose == GroupHeadButtonEvent::CONTINUOUS && !calibrating()))
        return Progress::Abort;
    if (session == scale::Program::Saving)
        return settleSession(dose, now);
    const auto elapsed = uint32_t(now - started);
    if (sessionShot && session == scale::Program::Failed)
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
        return progressPour(dose, pulses, now, settings);
    }
    // Before its tare a negative weight is an offset to clear; after it, a lifted cup.
    const bool tared = !taring || sample.tareId == tareId;
    if (!ready || gap)
        return abortShot(ScaleAbort::LinkLost);
    if (tared && sample.low < scale::minimumTenths)
        return abortShot(ScaleAbort::CupRemoved);
    if (taring)
    {
        if (elapsed >= 3000)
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
            const auto index = unsigned(dose);
            const auto &config = settings.settings();
            shotTarget = sessionShot ? sessionTarget : uint16_t(config.targets[index]);
            shotCorrection = sessionShot ? 0 : config.corrections[owner - 1][index].offsetTenths(shotTarget);
            cutoff = shotTarget - shotCorrection;
        }
        return Progress::Running;
    }
    if (sample.tareId != tareId)
        return abortShot(ScaleAbort::TareChanged);
    if (elapsed >= 90000)
        return abortShot(ScaleAbort::PourTimeout);
    return progressPour(dose, pulses, now, settings);
}

ScaleControl::Progress ScaleControl::progressPour(GroupHeadButtonEvent dose, uint32_t pulses, uint32_t now, DoseControl &settings)
{
    if (calibrating())
    {
        if (sample.high < doses::calibrationTenths)
            return Progress::Running;
        if (pulses < 2) // A single edge cannot establish a flow interval.
            return abortShot(ScaleAbort::InsufficientPulses);
        cutoff = doses::calibrationTenths;
        session = scale::Program::Saving;
        return Progress::Settling;
    }
    // A batch whose peak crossed the target ends at that peak: the pulses of this pass are the closest match.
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
        session = scale::Program::Saving;
        return Progress::Settling;
    }
    if (!interrupted)
    {
        confirmClosure(now, pulses);
        learning.emplace(CorrectionSlot{settings, unsigned(owner - 1), unsigned(dose)});
    }
    return Progress::Reached;
}
