#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

inline constexpr int INPUT = 0;
inline constexpr int OUTPUT = 1;
inline constexpr int INPUT_PULLUP = 2;
inline constexpr int LOW = 0;
inline constexpr int HIGH = 1;
inline constexpr int FALLING = 3;
#define IRAM_ATTR

inline uint32_t testMillis = 1;
inline uint16_t testProbe = 0;
inline int testPins[64]{};
inline int testPinModes[64]{};
// Like Arduino-ESP32 3.x, digitalWrite() is ignored until pinMode() claims the pin.
inline bool testPinIsGpio[64]{};
struct TestInterrupt { void (*callback)() = nullptr; int mode = 0; unsigned registrations = 0; };
inline TestInterrupt testInterrupts[64]{};
// Pins in the order pinMode() first claimed them.
inline std::vector<int> testClaimOrder;
// Optional physical keyboard model: reads depend on the actual scan outputs.
inline int (*testDigitalReadHook)(int) = nullptr;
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
    testPins[pin] = value;
    if (testGpioChangeHook)
        testGpioChangeHook();
}
inline int digitalRead(int pin) { return testDigitalReadHook ? testDigitalReadHook(pin) : testPins[pin]; }
// Only the probe on GPIO34, excited via GPIO17, sees the simulated level.
inline uint16_t analogRead(int pin)
{
    return pin == 34 && testPinModes[17] == OUTPUT && testPins[17] == HIGH ? testProbe : 0;
}
inline void delay(uint32_t ms) { testMillis += ms; }
inline bool testLoopWdtEnabled = false;
inline void enableLoopWDT() { testLoopWdtEnabled = true; }
inline int digitalPinToInterrupt(int pin) { return pin; }
inline void attachInterrupt(int pin, void (*callback)(), int mode)
{
    testInterrupts[pin] = {callback, mode, testInterrupts[pin].registrations + 1};
}

inline const char *testTaskName = "loopTask";
inline const char *pcTaskGetName(void *) { return testTaskName; }

// While set, every log line is appended here, so a test can look for one that is not the last.
inline std::string *testLogSink = nullptr;

struct TestSerial
{
    unsigned writes = 0;
    std::string lastLine;
    void begin(unsigned long) {}
    void write(const uint8_t *data, size_t size)
    {
        ++writes;
        lastLine.assign(reinterpret_cast<const char *>(data), size);
        if (testLogSink)
            testLogSink->append(lastLine);
    }
};
inline TestSerial Serial;
