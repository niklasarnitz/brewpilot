#include "Log.h"

#include <algorithm>
#include <cstdarg>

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
    Serial.write(reinterpret_cast<const uint8_t *>(line.bytes), line.length);
}
