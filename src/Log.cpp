#include "Log.h"

#include <algorithm>
#include <cstdarg>

namespace
{
void writeLine(const LogLine &line)
{
    Serial.write(reinterpret_cast<const uint8_t *>(line.bytes), line.length);
}

#if defined(ARDUINO_ARCH_ESP32)
QueueHandle_t serialLines = nullptr;
bool booting = true;

void drainSerial(void *)
{
    LogLine line;
    for (;;)
        if (xQueueReceive(serialLines, &line, portMAX_DELAY) == pdTRUE)
            writeLine(line);
}
#endif
} // namespace

void startSerialLog()
{
#if defined(ARDUINO_ARCH_ESP32)
    // Boot diagnostics can block while all relays are off. Once running, drop logs rather than delay STOP.
    booting = false;
    serialLines = xQueueCreate(8, sizeof(LogLine));
    if (serialLines && xTaskCreate(drainSerial, "serialLog", 2048, nullptr, 1, nullptr) != pdPASS)
    {
        vQueueDelete(serialLines);
        serialLines = nullptr;
    }
#endif
}

void appLog(const char *subsystem, const char *format, ...)
{
    // Each producer owns a complete line, even when multiple tasks log at once.
    LogLine line{};
    const int prefix = snprintf(line.bytes, sizeof(line.bytes), "[%.16s] [%.24s] ", subsystem, pcTaskGetName(nullptr));
    va_list args;
    va_start(args, format);
    const int count = vsnprintf(line.bytes + prefix, sizeof(line.bytes) - prefix, format, args);
    va_end(args);
    line.length = std::min(sizeof(line.bytes) - 1, size_t(prefix + std::max(0, count)));
    line.bytes[line.length++] = '\n';
    queueBleLog(line);
#if defined(ARDUINO_ARCH_ESP32)
    if (!booting)
    {
        if (serialLines)
            xQueueSend(serialLines, &line, 0);
        return;
    }
#endif
    writeLine(line);
}
