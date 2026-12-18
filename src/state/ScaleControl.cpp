#include "state/ScaleControl.h"
#include "ble/ScaleClient.h"
#include "ble/Shots.h"

#include <Arduino.h>
#include <algorithm>

namespace
{
uint16_t target(const scale::Request &request, unsigned index)
{
    return request[3 + index * 2] | (request[4 + index * 2] << 8);
}

bool valid(const scale::Request &request)
{
    if (request[0] != 1 || scale::Mode(request[2]) > scale::Mode::Brew)
        return false;
    for (unsigned i = 0; i < 4; ++i)
        if (target(request, i) < 10 || target(request, i) > 1000)
            return false;
    return true;
}
} // namespace

void ScaleControl::load(PreferenceHelper &preferences)
{
    scale::Request stored{};
    if (preferences.readScale(stored) && valid(stored))
    {
        mode = scale::Mode(stored[2]);
        for (unsigned i = 0; i < 4; ++i)
            targets[i] = target(stored, i);
    }
}

void ScaleControl::configure(const scale::Request &request, bool busy, PreferenceHelper &preferences)
{
    if (!request[1]) return;
    requestId = request[1];
    if (request[0] == 2)
        result = command(request);
    else if (!valid(request))
        result = 3;
    else if (busy || owner)
        result = 1;
    else if (!preferences.writeScale(request))
        result = 2;
    else
    {
        learning = nullptr;
        mode = scale::Mode(request[2]);
        for (unsigned i = 0; i < 4; ++i)
        {
            if (targets[i] != target(request, i))
                correction[0][i] = correction[1][i] = 0;
            targets[i] = target(request, i);
        }
        result = 0;
    }
}

// [2, id, operation, target low, target high, unused...]: 0 cancels, 1 connects the scale, 2 arms the target.
uint8_t ScaleControl::command(const scale::Request &request)
{
    using scale::Program;
    if (request[2] == 0)
    {
        // A running shot aborts in progress(); a reached target still gets saved.
        if (program == Program::Running)
            program = Program::Failed;
        else if (program != Program::Saving)
            program = Program::Idle;
        return 0;
    }
    const uint16_t weight = target(request, 0);
    const bool arm = request[2] == 2;
    if (request[2] > 2 || (arm && (weight < 10 || weight > 1000 || (program != Program::Open && program != Program::Armed))))
        return 3;
    if (owner || calibration == doses::Calibration::Armed)
        return 1;
    program = arm ? Program::Armed : Program::Open;
    programTarget = weight;
    programAt = millis();
    return 0;
}

bool ScaleControl::enabled() const
{
    return mode == scale::Mode::Brew || program == scale::Program::Open || program == scale::Program::Armed || programShot ||
           calibration == doses::Calibration::Armed || calibrationShot;
}

uint32_t ScaleControl::tareRequest() const { return taring ? tareId : 0; }

bool ScaleControl::required(GroupHeadButtonEvent dose, int group) const
{
    if (calibration == doses::Calibration::Armed && group == calibrationGroup && dose == GroupHeadButtonEvent::CONTINUOUS)
        return true;
    return mode == scale::Mode::Brew || (program == scale::Program::Armed && dose != GroupHeadButtonEvent::CONTINUOUS);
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

uint32_t ScaleControl::learnedPulses() const { return correctedPulses; }

void ScaleControl::finishProgram(bool saved)
{
    if (program == scale::Program::Saving && !owner)
        program = saved ? scale::Program::Saved : scale::Program::Failed;
}

uint8_t ScaleControl::calibrate(uint8_t command, int group)
{
    using doses::Calibration;
    using scale::Program;
    if (command == 0)
    {
        // Like the program session, a closed valve still gets its result saved.
        if (calibration == Calibration::Running)
            calibration = Calibration::Failed;
        else if (calibration != Calibration::Settling)
            calibration = Calibration::Idle;
        return 0;
    }
    if (owner || (program >= Program::Open && program <= Program::Saving))
        return 1;
    calibration = Calibration::Armed;
    calibrationGroup = group;
    calibrationAt = millis();
    return 0;
}

doses::Calibration ScaleControl::calibrationState() const { return calibration; }

int ScaleControl::calibrationTarget() const
{
    return calibration == doses::Calibration::Idle ? 0 : calibrationGroup;
}

uint16_t ScaleControl::calibratedPulsesPerLitre() const { return calibrated; }

void ScaleControl::finishCalibration(bool saved)
{
    calibration = saved ? doses::Calibration::Saved : doses::Calibration::Failed;
    calibrated = 0;
}

bool ScaleControl::calibrating() const { return calibrationShot; }

bool ScaleControl::settled() const { return !learning && program != scale::Program::Saving; }

int16_t ScaleControl::lastShotWeight() const
{
    return int16_t(std::clamp(shotWeight, int(shots::unknownWeight), int(INT16_MAX)));
}

uint16_t ScaleControl::lastShotTarget() const { return shotTarget; }

int16_t ScaleControl::lastShotCorrection() const { return int16_t(shotCorrection); }

void ScaleControl::update(scale::Sample reading)
{
    if ((program == scale::Program::Open || program == scale::Program::Armed) &&
        uint32_t(millis() - programAt) >= scale::programTimeoutMs)
        program = scale::Program::Failed;
    if (calibration == doses::Calibration::Armed && uint32_t(millis() - calibrationAt) >= doses::armedTimeoutMs)
        calibration = doses::Calibration::Failed;
    sample = reading;
    if (!learning)
        return;
    const auto state = plateau();
    if (state == Plateau::Stable)
    {
        shotWeight = sample.tenths;
        *learning = (*learning + std::max(0, int(sample.tenths) - cutoff) + 1) / 2;
    }
    if (state != Plateau::Waiting)
        learning = nullptr;
}

ScaleControl::Plateau ScaleControl::plateau()
{
    // Observe after the valve closes without keeping the group busy. Reject
    // a removed cup, a changed connection or an implausible late addition.
    if (const auto elapsed = uint32_t(millis() - closedAt);
        link() != scale::Link::Ready || sample.tareId != tareId || elapsed >= 5000 ||
        sample.low < cutoff - 2 || sample.high > cutoff + (calibrationShot ? 300 : 50))
        return Plateau::Invalid;
    if (sample.tenths != stableWeight || sample.low != sample.high)
    {
        stableWeight = sample.tenths;
        stableAt = sample.at;
    }
    // Only fresh notifications can establish a plateau, never repeated polls.
    if (int32_t(sample.at - closedAt) >= 1500 && int32_t(sample.at - stableAt) >= 500)
        return Plateau::Stable;
    return Plateau::Waiting;
}

scale::Link ScaleControl::link() const
{
    if (!enabled())
        return scale::Link::Off;
    if (sample.link == scale::Link::Ready && (!sample.current() || uint32_t(millis() - sample.at) >= scale::staleAfterMs))
        return scale::Link::Stale;
    return sample.link;
}

scale::Status ScaleControl::status() const
{
    const auto state = link();
    scale::Status bytes{1, requestId, result, uint8_t(mode), uint8_t(state), uint8_t(program)};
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

bool ScaleControl::begin(int group, GroupHeadButtonEvent dose)
{
    // A write without response cannot prove tare when the scale already reads zero.
    if (owner || program == scale::Program::Saving || link() != scale::Link::Ready || sample.low <= 1)
        return false;
    owner = group;
    points = 0;
    correctedPulses = 0;
    calibrationShot = calibration == doses::Calibration::Armed && group == calibrationGroup &&
                      dose == GroupHeadButtonEvent::CONTINUOUS;
    if (calibrationShot)
        calibration = doses::Calibration::Running;
    shotTarget = 0;
    shotCorrection = 0;
    programShot = program == scale::Program::Armed;
    if (programShot)
        program = scale::Program::Running;
    learning = nullptr;
    ++tareId;
    taring = true;
    nearZero = false;
    started = millis();
    return true;
}

bool ScaleControl::owns(int group) const { return owner == group; }

bool ScaleControl::permitsWater(int group) const
{
    return !owns(group) || (!taring && program != scale::Program::Saving && sample.tareId == tareId && link() == scale::Link::Ready);
}

void ScaleControl::release(int group)
{
    if (owns(group))
    {
        if (taring) scale::cancelTare();
        // A weight that settles after the valve closed replaces this one.
        if (settled())
            shotWeight = link() == scale::Link::Ready ? sample.tenths : shots::unknownWeight;
        if (calibrationShot && !calibrated)
            calibration = doses::Calibration::Failed;
        calibrationShot = false;
        owner = 0;
        taring = false;
        if (programShot && !correctedPulses)
            program = scale::Program::Failed;
        programShot = false;
    }
}

ScaleControl::Progress ScaleControl::progress(GroupHeadButtonEvent dose, uint32_t pulses)
{
    if (program == scale::Program::Saving)
    {
        const auto state = plateau();
        if (state == Plateau::Waiting)
            return Progress::Settling;
        if (state == Plateau::Stable)
        {
            shotWeight = sample.tenths;
            correctedPulses = estimatePulses();
        }
        return correctedPulses ? Progress::Reached : Progress::Abort;
    }
    if (calibration == doses::Calibration::Settling)
    {
        const auto state = plateau();
        if (state == Plateau::Waiting)
            return Progress::Settling;
        if (state == Plateau::Stable)
        {
            // 1 g counts as 1 ml.
            const uint64_t perLitre = (uint64_t(pulses) * 10000 + sample.tenths / 2) / sample.tenths;
            calibrated = perLitre <= UINT16_MAX ? uint16_t(perLitre) : 0;
        }
        return calibrated ? Progress::Reached : Progress::Abort;
    }
    const auto elapsed = uint32_t(millis() - started);
    if (link() != scale::Link::Ready || sample.low < -20 || (programShot && program == scale::Program::Failed) ||
        (calibrationShot && calibration == doses::Calibration::Failed))
        return Progress::Abort;
    if (taring)
    {
        if (elapsed >= 3000)
            return Progress::Abort;
        if (const bool zero = sample.tareId == tareId && sample.low >= -1 && sample.high <= 1;
            !zero || !nearZero)
        {
            nearZero = zero;
            zeroAt = sample.at;
            return Progress::Taring;
        }
        if (uint32_t(sample.at - zeroAt) < 100)
            return Progress::Taring;
        taring = false;
        started = millis();
        return Progress::Running;
    }
    if (sample.tareId != tareId || elapsed >= 90000)
        return Progress::Abort;
    if (calibrationShot)
    {
        if (sample.high < doses::calibrationTenths)
            return Progress::Running;
        cutoff = doses::calibrationTenths;
        closedAt = stableAt = millis();
        stableWeight = sample.tenths;
        calibration = doses::Calibration::Settling;
        return Progress::Settling;
    }
    if (dose == GroupHeadButtonEvent::CONTINUOUS)
        return Progress::Running;
    const auto index = unsigned(dose);
    int &offset = correction[owner - 1][index];
    shotTarget = programShot ? programTarget : targets[index];
    cutoff = programShot ? programTarget : targets[index] - std::min(offset, targets[index] / 4);
    if (programShot && sample.tenths > 1 && (!points || sample.tenths > history[points - 1].weight))
    {
        if (points == history.size())
        {
            std::move(history.begin() + 1, history.end(), history.begin());
            --points;
        }
        history[points++] = {sample.tenths, pulses};
    }
    if (sample.high < cutoff)
        return Progress::Running;
    // Reject both the flow-meter dose and the correction on an implausible peak.
    if (sample.high > cutoff + 50 || sample.tenths < cutoff - 2)
        return Progress::Abort;
    closedAt = stableAt = millis();
    stableWeight = sample.tenths;
    shotWeight = sample.tenths;
    shotCorrection = shotTarget - cutoff;
    if (programShot)
    {
        program = scale::Program::Saving;
        return Progress::Settling;
    }
    learning = &offset;
    return Progress::Reached;
}
