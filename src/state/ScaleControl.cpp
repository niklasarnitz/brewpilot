#include "state/ScaleControl.h"
#include "Log.h"
#include "ble/ScaleClient.h"
#include "ble/Shots.h"
#include "storage/Diagnostics.h"

#include <Arduino.h>
#include <algorithm>
#include <cstdlib>

namespace
{
using diagnostics::Code;
using diagnostics::ScaleAbort;
using diagnostics::journal;
using Read = PreferenceHelper::Read;
using DoseWrite = PreferenceHelper::DoseWrite;
constexpr uint8_t selectionContext = uint8_t(diagnostics::Setting::Scale);
// The legacy status decoder requires four nonzero weights even without weight dosing.
constexpr DoseValues inactiveWeightReadback{180, 360, 240, 480};

uint16_t target(const scale::Request &request, unsigned index)
{
    return request[3 + index * 2] | (request[4 + index * 2] << 8);
}

bool validWeight(uint32_t weight)
{
    return weight >= scale::minTarget && weight <= scale::maxTarget;
}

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
        settingsLoadAttempt = millis();
    journal.condition(Code::SettingsUnreadable, selectionContext,
                      selectionRead == Read::Unavailable || selectionRead == Read::Unreadable);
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

void ScaleControl::poll(bool paused)
{
    const bool connect = selection && !selectionSince.has_value() && !paused && enabled();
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

uint32_t ScaleControl::doseIntent() const
{
    static_assert(scale::maxTarget < (1u << 10));
    const uint32_t armed = !calibration && session == scale::Program::Armed ? sessionTarget : 0;
    return (settingsRevision << 13) | (uint32_t(doses.mode) << 11) | (uint32_t(!dosingAllowed()) << 10) | armed;
}

void ScaleControl::storageUnavailable()
{
    settingsRead = Read::Unavailable;
    settingsLoadAttempt = millis();
    journal.record(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::Doses));
}

void ScaleControl::load(PreferenceHelper &preferences)
{
    learning.reset(); // An uncertain edit must not settle against a snapshot we have not reconciled.
    DoseSettings next;
    settingsRead = preferences.readDoseSettings(next);
    if (dosingAllowed())
        applySettings(next);
    else
    {
        journal.record(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::Doses));
        appLog("BREW", "Dose settings unreadable; automatic dosing disabled");
    }
}

void ScaleControl::recoverSettings(PreferenceHelper &preferences)
{
    constexpr uint32_t retryMs = 5000;
    const uint32_t now = millis();
    if ((settingsRead != Read::Unavailable && selectionRead != Read::Unavailable) || now - settingsLoadAttempt < retryMs)
        return;
    settingsLoadAttempt = now;
    if (selectionRead == Read::Unavailable)
        loadSelection(preferences);
    if (settingsRead == Read::Unavailable && preferences.open())
    {
        load(preferences);
        preferences.close();
    }
}

void ScaleControl::configure(const scale::Request &request, bool busy, PreferenceHelper &preferences, bool blockSession)
{
    if (!request[1]) return;
    requestId = request[1];
    if (request[0] != 2)
        result = save(request, busy, preferences);
    else
        result = command(request, blockSession);
}

uint8_t ScaleControl::save(const scale::Request &request, bool busy, PreferenceHelper &preferences)
{
    if (request[0] != 1 || request[2] > uint8_t(scale::Mode::Brew))
        return 3;
    auto next = doses;
    for (unsigned i = 0; i < next.targets.size(); ++i)
    {
        next.targets[i] = target(request, i);
        if (!validWeight(next.targets[i]))
            return 3;
    }
    if (busy || owner)
        return 1;
    if (!dosingAllowed())
        return 2;
    if (scale::Mode(request[2]) != doses.mode)
        return 3; // The legacy settings packet cannot confirm a destructive mode change.
    if (doses.mode == scale::Mode::Off)
        return next.targets == inactiveWeightReadback ? 0 : 3;
    return commit(next, preferences);
}

void ScaleControl::applySettings(const DoseSettings &next)
{
    // VolumetricsHelper tracks successful pulse edits. Recovery also changes the fault bit in doseIntent().
    if (next.mode != doses.mode || (next.mode != scale::Mode::Off && next.targets != doses.targets))
        ++settingsRevision;
    if (learning && (next.mode != doses.mode || next.targets[learning->dose] != doses.targets[learning->dose]))
        learning.reset();
    doses = next;
    correctionDirty = false;
}

void ScaleControl::persistCorrection(PreferenceHelper &preferences)
{
    if (!correctionDirty || !dosingAllowed())
        return;
    const uint32_t now = millis();
    constexpr uint32_t correctionWriteIntervalMs = 60000;
    if (correctionWriteAt.has_value() && now - *correctionWriteAt < correctionWriteIntervalMs)
        return;
    correctionWriteAt = now;
    // Only learning is at stake if this write fails or its acknowledgment gets lost.
    // Keep the live window and retry at the same idle write rate.
    correctionDirty = !preferences.writeDoseCorrection(doses);
}

uint8_t ScaleControl::commit(DoseSettings next, PreferenceHelper &preferences)
{
    const bool repair = settingsRead == Read::Unreadable;
    if (!repair && next == doses)
        return 0;
    next.corrections = {};
    if (!repair && next.mode == doses.mode)
        for (unsigned i = 0; i < next.targets.size(); ++i)
            if (next.targets[i] == doses.targets[i])
                for (unsigned group = 0; group < next.corrections.size(); ++group)
                    next.corrections[group][i] = doses.corrections[group][i];
    const auto write = preferences.writeDoseSettings(next, repair ? nullptr : &doses, repair);
    if (write == DoseWrite::Uncertain)
    {
        // Keep the last readback but block presets and partial edits pending an idle reload.
        settingsRead = Read::Unavailable;
        settingsLoadAttempt = millis();
        learning.reset();
    }
    if (write != DoseWrite::Saved)
        return 2;
    applySettings(next);
    settingsRead = Read::Loaded;
    correctionWriteAt = millis();
    return 0;
}

uint8_t ScaleControl::setMode(scale::Mode value, bool confirmed, bool busy, PreferenceHelper &preferences)
{
    if (value > scale::Mode::Timed)
        return 3;
    if (!dosingAllowed())
        return 2;
    if (value == doses.mode)
        return 0;
    if (!confirmed)
        return 3;
    if (busy || owner || reservation.busy())
        return 1;
    auto next = doses;
    next.mode = value;
    next.targets = {};
    return commit(next, preferences);
}

uint8_t ScaleControl::repairSettings(const DoseSettings &next, bool confirmed, bool busy, PreferenceHelper &preferences)
{
    if (!confirmed || next.mode > scale::Mode::Timed)
        return 3;
    if (next.mode == scale::Mode::Brew && std::any_of(next.targets.begin(), next.targets.end(), [](uint32_t weight) {
        return weight != 0 && !validWeight(weight);
    }))
        return 3;
    for (const auto &name : next.names)
        if (std::any_of(std::find(name.begin(), name.end(), '\0'), name.end(), [](char c) { return c != '\0'; }))
            return 3;
    if (busy || owner || reservation.busy())
        return 1;
    if (settingsRead != Read::Unreadable)
        return 2;
    return commit(next, preferences);
}

uint8_t ScaleControl::setTarget(unsigned index, uint16_t tenths, bool busy, PreferenceHelper &preferences)
{
    if (index >= doses.targets.size() || !validWeight(tenths))
        return 3;
    if (busy || owner)
        return 1;
    if (!dosingAllowed())
        return 2;
    if (doses.mode != scale::Mode::Brew)
        return 3;
    auto next = doses;
    next.targets[index] = tenths;
    return commit(next, preferences);
}

uint8_t ScaleControl::setKeypadTargets(const DoseValues &values, bool timed, PreferenceHelper &preferences)
{
    if (!dosingAllowed())
        return 2;
    if (doses.mode != (timed ? scale::Mode::Timed : scale::Mode::Off))
        return 3;
    auto next = doses;
    next.targets = values;
    return commit(next, preferences);
}

uint8_t ScaleControl::setDoseName(unsigned index, std::string_view name, bool busy, PreferenceHelper &preferences)
{
    if (index >= doses.names.size() || name.size() > doses.names.front().size() || name.find('\0') != std::string_view::npos)
        return 3;
    if (busy || owner || reservation.busy())
        return 1;
    if (!dosingAllowed())
        return 2;
    auto next = doses;
    auto &slot = next.names[index];
    slot = {};
    std::copy(name.begin(), name.end(), slot.begin());
    return commit(next, preferences);
}

const DoseSettings &ScaleControl::doseSettings() const { return doses; }

bool ScaleControl::unset(GroupHeadButtonEvent dose) const
{
    return doses.targets[unsigned(dose)] == 0 && (calibration || session != scale::Program::Armed);
}

// [2, id, operation, target low, target high, unused...]: 0 cancels, 1 connects the scale, 2 arms the target.
uint8_t ScaleControl::command(const scale::Request &request, bool blockSession)
{
    using scale::Program;
    constexpr Program commands[]{Program::Idle, Program::Open, Program::Armed};
    const uint16_t weight = target(request, 0);
    const bool arm = request[2] == 2;
    if (request[2] >= std::size(commands) || (arm && !validWeight(weight)))
        return 3;
    if (request[2] && blockSession)
        return 1;
    if (arm && !dosingAllowed())
        return 2;
    if (arm && doses.mode == scale::Mode::Brew)
        return 3;
    return change(false, commands[request[2]], weight);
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
    return doses.mode == scale::Mode::Brew || session == scale::Program::Open || session == scale::Program::Armed || sessionShot;
}

uint32_t ScaleControl::tareRequest() const { return taring ? tareId : 0; }

bool ScaleControl::required(GroupHeadButtonEvent dose, int group) const
{
    // The session's group starts no water until its result is written: begin() refuses every key during Saving.
    const bool continuous = dose == GroupHeadButtonEvent::CONTINUOUS;
    return (!continuous && doses.mode == scale::Mode::Brew && dosingAllowed()) || savingForGroup(group) ||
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

bool ScaleControl::dosingAllowed() const { return settingsRead == Read::Loaded; }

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
        doses.corrections[learning->group][learning->dose].record(sample.tenths, cutoff);
        correctionDirty = true;
    }
    if (state != Plateau::Waiting)
        learning.reset();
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
    if (!enabled())
        return scale::Link::Off;
    if (sample.link == scale::Link::Ready && (!sample.current() || uint32_t(now - sample.at) >= scale::staleAfterMs))
        return scale::Link::Stale;
    return sample.link;
}

scale::Status ScaleControl::status() const
{
    const auto state = link(millis());
    const uint8_t reportedResult = !requestId && !dosingAllowed() ? 2 : result;
    // Legacy BLE and HA only understand whether weight dosing is on.
    const bool byWeight = doses.mode == scale::Mode::Brew;
    scale::Status bytes{1, requestId, reportedResult, uint8_t(byWeight), uint8_t(state), uint8_t(calibration ? scale::Program::Idle : session)};
    const auto &targets = byWeight ? doses.targets : inactiveWeightReadback;
    for (unsigned i = 0; i < 4; ++i)
    {
        bytes[6 + 2 * i] = uint8_t(targets[i]);
        bytes[7 + 2 * i] = uint8_t(targets[i] >> 8);
    }
    if (state == scale::Link::Ready)
    {
        const uint32_t weight = sample.tenths;
        for (unsigned i = 0; i < 4; ++i)
            bytes[14 + i] = uint8_t(weight >> (8 * i));
    }
    return bytes;
}

bool ScaleControl::begin(int group, GroupHeadButtonEvent dose, uint32_t now)
{
    if (group < 1 || group > 2)
        return false;
    // A negative weight is tared away before any water flows.
    if (owner || session == scale::Program::Saving || link(now) != scale::Link::Ready || sample.interrupted)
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
    learning.reset();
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
        if (sessionShot && !sessionResult.value)
            finishSession(false);
        journal.condition(Code::ScaleReadingLost, uint8_t(group), false);
        sessionShot = false;
        owner = 0;
        taring = false;
    }
}

void ScaleControl::confirmClosure(uint32_t now, uint32_t pulses, uint64_t durationMs)
{
    closedPulses = pulses;
    closedDurationMs = durationMs;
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
    if (programming() && doses.mode == scale::Mode::Timed)
    {
        if (!closedDurationMs || closedDurationMs > UINT32_MAX)
            return abortShot(ScaleAbort::InvalidDuration);
        sessionResult = {dose, owner, uint32_t(closedDurationMs)};
    }
    else
    {
        const auto pulses = calibration ? perLitre(closedPulses, sample.tenths) : estimatePulses();
        if (pulses < 2)
            return abortShot(ScaleAbort::NoLearnableFlow);
        sessionResult = {dose, owner, pulses};
    }
    return Progress::Reached;
}

ScaleControl::Progress ScaleControl::progress(GroupHeadButtonEvent dose, uint32_t pulses, uint32_t now)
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
        return progressPour(dose, pulses, now);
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
            shotTarget = sessionShot ? sessionTarget : uint16_t(doses.targets[index]);
            shotCorrection = sessionShot ? 0 : doses.corrections[owner - 1][index].offsetTenths(shotTarget);
            cutoff = shotTarget - shotCorrection;
        }
        return Progress::Running;
    }
    if (sample.tareId != tareId)
        return abortShot(ScaleAbort::TareChanged);
    if (elapsed >= 90000)
        return abortShot(ScaleAbort::PourTimeout);
    return progressPour(dose, pulses, now);
}

ScaleControl::Progress ScaleControl::progressPour(GroupHeadButtonEvent dose, uint32_t pulses, uint32_t now)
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
        sessionShot && doses.mode == scale::Mode::Off && weight > 1 && (!points || weight > history[points - 1].weight))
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
        learning = CorrectionSlot{unsigned(owner - 1), unsigned(dose)};
    }
    return Progress::Reached;
}
