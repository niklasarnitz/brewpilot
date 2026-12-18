#include "StateMachineFixture.h"
#include "Scenarios.h"

void flashWritesWaitForClosedValves()
{
    StateMachineFixture m;
    auto &v = m.volumes;
    // A learned dose and a learned tea duration, while a group valve is open.
    v.queueLearnedDose(Event::LEFT_DOUBLE_ESPRESSO, 33);
    v.queueLearnedTea(4200);
    for (int pass = 0; pass < 2; ++pass)
    {
        m.save(true);
        require(testStorage.empty(), "nothing is written to flash while a group valve is open");
    }
    require(v.getTeaWaterSetting() == 4200, "the tea duration applies while the writes wait");
    m.save();
    require(testStorage.at("FM_P_L_D") == 33 && testStorage.at("T_M") == 4200 &&
                v.getFlowMeterSetting(Event::LEFT_DOUBLE_ESPRESSO) == 33,
            "all of it is written as soon as no valve is open");
    const auto written = testStorage;
    m.save();
    require(testStorage == written, "each write happens once");
    v.queueLearnedDose(Event::LEFT_DOUBLE_ESPRESSO, 44);
    testFailWrite = true;
    m.save();
    testFailWrite = false;
    m.save();
    require(testStorage == written && v.getFlowMeterSetting(Event::LEFT_DOUBLE_ESPRESSO) == 33,
            "a failed dose write keeps the previous dose and is not retried");

    // The same through the machine: tea learning finishes while a group still pours.
    StateMachineFixture n;
    n.tick(Event::CONTINUOUS);
    n.tick(Event::NONE, Event::NONE, false, 2000, true);
    require(n.state.programmingTarget == ProgrammingTarget::TEA, "tea programming is selected during the drink");
    n.tick(Event::NONE, Event::NONE, true);
    n.tick(Event::NONE, Event::NONE, true, 4100);
    require(n.state.programmingTarget == ProgrammingTarget::NONE && n.state.groupValveOpen() &&
                !testStorage.count("T_M") && n.volumes.getTeaWaterSetting() == 4100,
            "the learned tea duration waits for the group valve");
    n.tick(Event::CONTINUOUS);
    require(!n.state.groupValveOpen() && testStorage.at("T_M") == 4100,
            "it is written in the loop pass that closes the last group valve");
}
