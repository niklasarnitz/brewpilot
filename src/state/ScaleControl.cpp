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
uint16_t target(const scale::Request &request, unsigned index)
{
    return request[3 + index * 2] | (request[4 + index * 2] << 8);
}

bool valid(const scale::Request &request)
{
    if (request[0] != 1 || scale::Mode(request[2]) > scale::Mode::Brew)
        return false;
    for (unsigned i = 0; i < 4; ++i)
        if (target(request, i) < scale::minTarget || target(request, i) > scale::maxTarget)
            return false;
    return true;
}

// 1 g counts as 1 ml; zero when the count does not fit the 16-bit status field.
uint32_t perLitre(uint32_t pulses, int32_t tenths)
{
    const uint64_t value = (uint64_t(pulses) * 10000 + tenths / 2) / tenths;
    return value <= UINT16_MAX ? uint32_t(value) : 0;
}
} // namespace

ScaleControl::ScaleControl(Programming &reservation) : reservation(reservation) {}

uint32_t ScaleControl::doseIntent() const
{
    static_assert(scale::maxTarget < (1u << 10));
    const uint32_t armed = !calibration && session == scale::Program::Armed ? sessionTarget : 0;
    return (settingsRevision << 12) | (uint32_t(mode) << 11) | (uint32_t(settingsFault) << 10) | armed;
}

void ScaleControl::storageError()
{
    settingsFault = true;
    result = 2;
    journal.record(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::Scale));
    appLog("SCALE", "Settings unreadable; select a mode to enable automatic dosing");
}

void ScaleControl::load(PreferenceHelper &preferences)
{
    scale::Request stored{};
    const auto status = preferences.readScale(stored);
    if (status != PreferenceHelper::Read::Loaded)
    {
        if (status == PreferenceHelper::Read::Unreadable)
            storageError();
        return;
    }
    // Mode 2 was program by weight, now a session from the app: the record keeps its targets as volumetric.
    if (stored[2] == 2)
        stored[2] = uint8_t(scale::Mode::Off);
    if (valid(stored))
    {
        settingsFault = false;
        result = 0;
        mode = scale::Mode(stored[2]);
        for (unsigned i = 0; i < 4; ++i)
            targets[i] = target(stored, i);
    }
    else
        storageError();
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

uint8_t ScaleControl::save(const scale::Request &settings, bool busy, PreferenceHelper &preferences)
{
    if (!valid(settings))
        return 3;
    if (busy || owner)
        return 1;
    if (!preferences.writeScale(settings))
        return 2;
    ++settingsRevision;
    settingsFault = false;
    learning = nullptr;
    mode = scale::Mode(settings[2]);
    for (unsigned i = 0; i < 4; ++i)
    {
        if (targets[i] != target(settings, i))
            correction[0][i] = correction[1][i] = 0;
        targets[i] = target(settings, i);
    }
    return 0;
}

scale::Request ScaleControl::settings() const
{
    scale::Request record{1, 0, uint8_t(mode)};
    for (unsigned i = 0; i < 4; ++i)
    {
        record[3 + 2 * i] = uint8_t(targets[i]);
        record[4 + 2 * i] = uint8_t(targets[i] >> 8);
    }
    return record;
}

uint8_t ScaleControl::setMode(scale::Mode value, bool busy, PreferenceHelper &preferences)
{
    auto record = settings();
    record[2] = uint8_t(value);
    return save(record, busy, preferences);
}

uint8_t ScaleControl::setTarget(unsigned index, uint16_t tenths, bool busy, PreferenceHelper &preferences)
{
    if (index >= 4)
        return 3;
    if (settingsFault)
        return 2;
    auto record = settings();
    record[3 + 2 * index] = uint8_t(tenths);
    record[4 + 2 * index] = uint8_t(tenths >> 8);
    return save(record, busy, preferences);
}

// [2, id, operation, target low, target high, unused...]: 0 cancels, 1 connects the scale, 2 arms the target.
uint8_t ScaleControl::command(const scale::Request &request, bool blockSession)
{
    using scale::Program;
    const uint16_t weight = target(request, 0);
    const bool arm = request[2] == 2;
    if (request[2] > 2 || (arm && (weight < scale::minTarget || weight > scale::maxTarget)))
        return 3;
    if (request[2] && blockSession)
        return 1;
    if (arm && settingsFault)
        return 2;
    return change(false, request[2] == 0 ? Program::Idle : arm ? Program::Armed : Program::Open, weight);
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
    return mode == scale::Mode::Brew || session == scale::Program::Open || session == scale::Program::Armed || sessionShot;
}

uint32_t ScaleControl::tareRequest() const { return taring ? tareId : 0; }

bool ScaleControl::required(GroupHeadButtonEvent dose, int group) const
{
    // The session's group starts no water until its result is written: begin() refuses every key during Saving.
    const bool continuous = dose == GroupHeadButtonEvent::CONTINUOUS;
    return mode == scale::Mode::Brew || savingForGroup(group) ||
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
        const auto &a = history[i - 1], &b = history[i];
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

bool ScaleControl::dosingAllowed() const { return !settingsFault; }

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
        *learning = (*learning + std::max(0, int(sample.tenths) - cutoff) + 1) / 2;
    }
    if (state != Plateau::Waiting)
        learning = nullptr;
}

ScaleControl::Plateau ScaleControl::plateau(uint32_t now)
{
    // Observe after the valve closes without keeping the group busy. Reject
    // a removed cup, a changed connection or an implausible late addition.
    if (link(now) != scale::Link::Ready || sample.tareId != tareId ||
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
    if (sample.link == scale::Link::Ready && (!sample.current() || (owner && sample.receivedGeneration != shotGeneration) ||
                                             uint32_t(now - sample.at) >= scale::staleAfterMs))
        return scale::Link::Stale;
    return sample.link;
}

scale::Status ScaleControl::status() const
{
    const auto state = link(millis());
    scale::Status bytes{1, requestId, result, uint8_t(mode), uint8_t(state), uint8_t(calibration ? scale::Program::Idle : session)};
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
    if (owner || session == scale::Program::Saving || link(now) != scale::Link::Ready)
        return false;
    owner = group;
    shotGeneration = sample.receivedGeneration;
    points = 0;
    shotTarget = 0;
    shotCorrection = 0;
    // A continuous shot never takes an armed program; a calibration takes only its group's continuous shot.
    sessionShot = session == scale::Program::Armed &&
                  (calibration ? group == sessionTarget && dose == GroupHeadButtonEvent::CONTINUOUS
                               : dose != GroupHeadButtonEvent::CONTINUOUS);
    if (sessionShot)
        session = scale::Program::Running;
    learning = nullptr;
    ++tareId;
    taring = true;
    nearZero = false;
    started = now;
    return true;
}

bool ScaleControl::owns(int group) const { return owner == group; }

uint32_t ScaleControl::sampleTime() const { return sample.at; }

bool ScaleControl::permitsWater(int group) const
{
    return !owns(group) || (!taring && session != scale::Program::Saving && sample.tareId == tareId && link(millis()) == scale::Link::Ready);
}

void ScaleControl::release(int group)
{
    if (owns(group))
    {
        if (taring) scale::cancelTare();
        // A weight that settles after the valve closed replaces this one.
        if (settled())
            shotWeight = link(millis()) == scale::Link::Ready ? sample.tenths : shots::unknownWeight;
        if (sessionShot && !sessionResult.pulses)
            finishSession(false);
        sessionShot = false;
        owner = 0;
        taring = false;
    }
}

void ScaleControl::confirmClosure(uint32_t now, uint32_t pulses)
{
    closedPulses = pulses;
    closedAt = stableAt = now;
    stableWeight = sample.tenths;
}

ScaleControl::Progress ScaleControl::progress(GroupHeadButtonEvent dose, uint32_t pulses, uint32_t now)
{
    if (!owner || unsigned(dose) > unsigned(GroupHeadButtonEvent::CONTINUOUS))
        return Progress::Abort;
    const auto failed = [this](ScaleAbort cause) {
        journal.record(Code::ScaleAborted, uint8_t(owner), int32_t(cause));
        return Progress::Abort;
    };
    if (session == scale::Program::Saving)
    {
        const auto state = plateau(now);
        if (state == Plateau::Waiting)
            return Progress::Settling;
        if (state == Plateau::Invalid)
            return failed(ScaleAbort::InvalidSettlement);
        shotWeight = sample.tenths;
        const auto learned = calibration ? perLitre(closedPulses, sample.tenths) : estimatePulses();
        if (learned < 2)
            return failed(ScaleAbort::NoLearnableFlow);
        sessionResult = {dose, owner, learned};
        return Progress::Reached;
    }
    const auto elapsed = uint32_t(now - started);
    if (sessionShot && session == scale::Program::Failed)
        return Progress::Abort; // The user canceled the session from the app.
    // Before its tare a negative weight is an offset to clear; after it, a lifted cup.
    const bool tared = !taring || sample.tareId == tareId;
    if (link(now) != scale::Link::Ready)
        return failed(ScaleAbort::LinkLost);
    if (tared && sample.low < scale::minimumTenths)
        return failed(ScaleAbort::CupRemoved);
    if (taring)
    {
        if (elapsed >= 3000)
            return failed(ScaleAbort::TareTimeout);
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
        return Progress::Running;
    }
    if (sample.tareId != tareId)
        return failed(ScaleAbort::TareChanged);
    if (elapsed >= 90000)
        return failed(ScaleAbort::PourTimeout);
    if (calibrating())
    {
        if (sample.high < doses::calibrationTenths)
            return Progress::Running;
        if (pulses < 2) // A single edge cannot establish a flow interval.
            return failed(ScaleAbort::InsufficientPulses);
        cutoff = doses::calibrationTenths;
        session = scale::Program::Saving;
        return Progress::Settling;
    }
    if (dose == GroupHeadButtonEvent::CONTINUOUS)
        return Progress::Running;
    const auto index = unsigned(dose);
    int &offset = correction[owner - 1][index];
    shotTarget = sessionShot ? sessionTarget : targets[index];
    cutoff = sessionShot ? sessionTarget : targets[index] - std::min(offset, targets[index] / 4);
    // A batch whose peak crossed the target ends at that peak: the pulses of this pass are the closest match.
    const int weight = sessionShot && sample.high >= cutoff ? sample.high : sample.tenths;
    if (sessionShot && weight > 1 && (!points || weight > history[points - 1].weight))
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
    if (sample.high > cutoff + 50 || sample.tenths < cutoff - 2)
        return failed(ScaleAbort::ImplausiblePeak);
    shotWeight = sample.tenths;
    shotCorrection = shotTarget - cutoff;
    if (sessionShot)
    {
        session = scale::Program::Saving;
        return Progress::Settling;
    }
    confirmClosure(now, pulses);
    learning = &offset;
    return Progress::Reached;
}
