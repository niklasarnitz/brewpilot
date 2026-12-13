#include "PanelModel.h"

static bool rowLow(int row)
{
    return row == ground || (testPinModes[row] == OUTPUT && testPins[row] == LOW);
}

int readPanelPin(int pin)
{
    if (pin == 12)
        require(testPinModes[pin] == INPUT_PULLUP, "GPIO12 needs its internal return pull-up");
    for (unsigned group = 0; group < panelGroups; ++group)
        for (unsigned key = 0; key < 5; ++key)
        {
            const auto contact = panelContacts[group][key];
            if (contact.input == pin && panelKeys[group][key] && rowLow(contact.row))
                return LOW;
        }
    if (pin == 23 && panelTea && rowLow(teaRow))
        return LOW;
    return HIGH;
}

void releasePanel()
{
    for (auto &group : panelKeys)
        for (bool &pressed : group)
            pressed = false;
    panelTea = false;
}
