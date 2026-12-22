#include "input/FlowMeterPins.h"

#include <Arduino.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <driver/gpio.h>
#include <esp_intr_alloc.h>
#endif

#include "config/BoardPins.h"
#include "config/SelectedMachine.h"
#include "state/StateHandler.h"

static void IRAM_ATTR countPulse(void *context)
{
    static_cast<FlowMeter *>(context)->pulse();
}

static bool attach(uint8_t pin, FlowMeter &meter)
{
    pinMode(pin, INPUT); // R9 / R8 provide external 10k pull-ups.
    return gpio_set_intr_type(gpio_num_t(pin), GPIO_INTR_NEGEDGE) == ESP_OK &&
           gpio_isr_handler_add(gpio_num_t(pin), countPulse, &meter) == ESP_OK;
}

bool startFlowMeters(StateHandler &machine)
{
    if constexpr (!FLOWMETERS_ACTIVE)
        return true;
    // Arduino's GPIO dispatcher lives in flash on this SDK. Use the IDF IRAM service
    // directly so bonding or another flash operation cannot mask flow pulses.
    if (gpio_install_isr_service(ESP_INTR_FLAG_IRAM) != ESP_OK || !attach(pins::GROUP_ONE_FLOW_METER, machine.flowMeter(1)))
        return false;
    if constexpr (GROUP_TWO_ACTIVE)
        return attach(pins::GROUP_TWO_FLOW_METER, machine.flowMeter(2));
    else
        return true;
}
