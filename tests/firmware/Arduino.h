#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <cstdio>
#include <string>
#include <vector>

inline constexpr int INPUT = 0;
inline constexpr int OUTPUT = 1;
inline constexpr int INPUT_PULLUP = 2;
inline constexpr int LOW = 0;
inline constexpr int HIGH = 1;
inline constexpr int GPIO_INTR_NEGEDGE = 2, ESP_INTR_FLAG_IRAM = 1 << 10;
using gpio_num_t = int;
using gpio_isr_t = void (*)(void *);
#define IRAM_ATTR

using portMUX_TYPE = std::mutex;
#define portMUX_INITIALIZER_UNLOCKED {}
inline thread_local void (*testBeforeCritical)() = nullptr;
inline thread_local void (*testAfterCritical)() = nullptr;
inline std::atomic<bool> testContended{false};
inline void portENTER_CRITICAL(portMUX_TYPE *mux)
{
    if (testBeforeCritical) testBeforeCritical();
    if (!mux->try_lock())
    {
        testContended = true;
        mux->lock();
    }
}
inline void portEXIT_CRITICAL(portMUX_TYPE *mux)
{
    mux->unlock();
    if (testAfterCritical) testAfterCritical();
}

inline uint32_t testMillis = 1;
inline uint16_t testProbe = 0;
inline int testPins[64]{};
inline int testPinModes[64]{};
// Like Arduino-ESP32 3.x, digitalWrite() is ignored until pinMode() claims the pin.
inline bool testPinIsGpio[64]{};
struct TestInterrupt { gpio_isr_t callback = nullptr; void *context = nullptr; int mode = 0; unsigned registrations = 0; };
inline TestInterrupt testInterrupts[64]{};
// Pins in the order pinMode() first claimed them.
inline std::vector<int> testClaimOrder;
// Optional physical keyboard model: reads depend on the actual scan outputs.
inline int (*testDigitalReadHook)(int) = nullptr;
inline void (*testBeforeWriteHook)() = nullptr;
inline void (*testGpioChangeHook)() = nullptr;
inline uint32_t millis() { return testMillis; }
inline void pinMode(int pin, int mode)
{
    testPinModes[pin] = mode;
    if (!testPinIsGpio[pin])
        testClaimOrder.push_back(pin);
    testPinIsGpio[pin] = true;
    if (testGpioChangeHook)
        testGpioChangeHook();
}
inline void digitalWrite(int pin, int value)
{
    if (!testPinIsGpio[pin])
        return;
    if (testBeforeWriteHook)
        testBeforeWriteHook();
    testPins[pin] = value;
    if (testGpioChangeHook)
        testGpioChangeHook();
}
inline int digitalRead(int pin) { return testDigitalReadHook ? testDigitalReadHook(pin) : testPins[pin]; }
using esp_err_t = int;
inline constexpr esp_err_t ESP_OK = 0;
enum class AdcFailure { None, Unit, Config, Read };
inline AdcFailure testAdcFailure = AdcFailure::None;
inline constexpr int ADC_UNIT_1 = 0, ADC_CHANNEL_6 = 6, ADC_ATTEN_DB_12 = 3, ADC_BITWIDTH_12 = 12;
using adc_oneshot_unit_handle_t = void *;
struct adc_oneshot_unit_init_cfg_t { int unit_id; };
struct adc_oneshot_chan_cfg_t { int atten, bitwidth; };
inline esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *config, adc_oneshot_unit_handle_t *unit)
{
    if (testAdcFailure == AdcFailure::Unit || config->unit_id != ADC_UNIT_1)
        return -1;
    *unit = &testProbe;
    return ESP_OK;
}
inline esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t unit, int channel, const adc_oneshot_chan_cfg_t *config)
{
    return testAdcFailure != AdcFailure::Config && unit == &testProbe && channel == ADC_CHANNEL_6 &&
                   config->atten == ADC_ATTEN_DB_12 && config->bitwidth == ADC_BITWIDTH_12 ? ESP_OK : -2;
}
inline esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t unit, int channel, int *raw)
{
    if (testAdcFailure == AdcFailure::Read || unit != &testProbe || channel != ADC_CHANNEL_6 ||
        testPinModes[17] != OUTPUT || testPins[17] != HIGH)
        return -3;
    *raw = testProbe;
    return ESP_OK;
}
inline void delay(uint32_t ms) { testMillis += ms; }
inline bool testLoopWdtEnabled = false;
inline bool testFailLoopWdt = false;
inline void enableLoopWDT() { testLoopWdtEnabled = !testFailLoopWdt; }
inline esp_err_t esp_task_wdt_status(void *task) { return !task && testLoopWdtEnabled ? ESP_OK : -1; }
enum class InterruptFailure { None, Service, Edge, Handler };
inline InterruptFailure interruptFailure = InterruptFailure::None;
inline int gpio_install_isr_service(int flags)
{
    return flags == ESP_INTR_FLAG_IRAM && interruptFailure != InterruptFailure::Service ? ESP_OK : -1;
}
inline int gpio_set_intr_type(int pin, int mode)
{
    testInterrupts[pin].mode = mode;
    return interruptFailure == InterruptFailure::Edge ? -1 : ESP_OK;
}
inline int gpio_isr_handler_add(int pin, gpio_isr_t callback, void *context)
{
    if (interruptFailure == InterruptFailure::Handler) return -1;
    testInterrupts[pin].callback = callback;
    testInterrupts[pin].context = context;
    ++testInterrupts[pin].registrations;
    return ESP_OK;
}

inline const char *testTaskName = "loopTask";
inline const char *pcTaskGetName(void *) { return testTaskName; }

struct TestSerial
{
    unsigned writes = 0;
    std::string lastLine;
    void begin(unsigned long) {}
    void write(const uint8_t *data, size_t size)
    {
        ++writes;
        lastLine.assign(reinterpret_cast<const char *>(data), size);
    }
};
inline TestSerial Serial;
