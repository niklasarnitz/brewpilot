#include "StateMachineFixture.h"
#include "Scenarios.h"

namespace
{
uint16_t le16(const doses::Status &status, unsigned offset) { return status[offset] | (status[offset + 1] << 8); }
} // namespace

void doseSettings()
{
    StateMachineFixture m;
    auto &v = m.volumes;
    auto status = [&] { return v.doseStatus(); };
    require(status() == doses::Status{1}, "a new machine reports no doses and no calibration");
    v.configureDoses({1, 0, 10, 0}, false);
    require(status()[1] == 0, "ID 0 is reserved and ignored");

    // Left single 10, left double 300, right single 9999, right double 0x1234.
    const doses::Request set{1, 7, 10, 0, 44, 1, 15, 39, 0x34, 0x12};
    v.configureDoses(set, true);
    require(status()[1] == 7 && status()[2] == 1 && !testStorage.count("FM_P_L_S"), "a busy machine keeps its doses");
    testFailWrite = true;
    v.configureDoses(set, false);
    testFailWrite = false;
    require(status()[2] == 2, "a failed write reports a storage error");
    v.configureDoses(set, false);
    require(status()[1] == 7 && status()[2] == 0 && le16(status(), 5) == 10 && le16(status(), 7) == 300 &&
                le16(status(), 9) == 9999 && le16(status(), 11) == 0x1234,
            "doses are reported little endian in button order");
    require(testStorage.at("FM_P_L_S") == 10 && testStorage.at("FM_P_L_D") == 300 && testStorage.at("FM_P_R_S") == 9999 &&
                testStorage.at("FM_P_R_D") == 0x1234,
            "each dose lands in the key the keypad programming uses");
    for (auto [low, high] : {std::pair<uint8_t, uint8_t>{0, 0}, {0x10, 0x27}})
    {
        auto invalid = set;
        invalid[1] = 8;
        invalid[6] = low;
        invalid[7] = high;
        v.configureDoses(invalid, false);
        require(status()[2] == 3 && le16(status(), 9) == 9999, "reject 0 and 10000 pulses without touching the others");
    }
    testFailWrite = true;
    v.configureDoses({1, 9, 10, 0, 44, 1, 15, 39, 0x34, 0x12}, false);
    testFailWrite = false;
    require(status()[2] == 0, "unchanged doses need no write");
    for (const doses::Request bad : {doses::Request{3, 10}, doses::Request{2, 11, 2, 1}, doses::Request{2, 12, 1, 0},
                                     doses::Request{2, 13, 1, 3}})
    {
        v.configureDoses(bad, false);
        require(status()[1] == bad[1] && status()[2] == 3 && status()[3] == 0, "reject unknown versions, commands and groups");
    }
    v.configureDoses({2, 14, 1, 2}, false);
    require(status()[2] == (GROUP_TWO_ACTIVE ? 0 : 3) && status()[4] == (GROUP_TWO_ACTIVE ? 2 : 0),
            "only an installed group can be calibrated");
    v.configureDoses({2, 15, 0, 0}, true);
    require(status()[2] == 0 && status()[3] == 0, "cancel works even while busy");
    v.configureDoses({2, 16, 1, 1}, true);
    require(status()[2] == 1 && status()[3] == 0, "arming waits for an idle machine");

    PreferenceHelper rebootPreferences;
    VolumetricsHelper reboot{rebootPreferences};
    testStorage["FM_PPL_1"] = 70000;
    testStorage["FM_PPL_2"] = 1990;
    reboot.setup();
    require(le16(reboot.doseStatus(), 9) == 9999 && le16(reboot.doseStatus(), 13) == 0 && le16(reboot.doseStatus(), 15) == 1990,
            "doses and calibrations survive a reboot; an impossible calibration loads as none");
}
