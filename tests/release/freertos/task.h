#pragma once

#include <Arduino.h>

using FakeTask = void (*)(void *);
int xTaskCreatePinnedToCore(FakeTask task, const char *, int, void *data, int, void *, int);
inline void vTaskDelete(void *) {}
