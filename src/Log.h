#pragma once

#include <Arduino.h>

void appLog(const char *subsystem, const char *format, ...) __attribute__((format(printf, 2, 3)));

struct LogLine
{
    char bytes[192];
    size_t length;
    unsigned session;
};

void queueBleLog(LogLine &line);
void startSerialLog();
