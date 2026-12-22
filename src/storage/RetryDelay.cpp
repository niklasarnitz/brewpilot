#include "storage/RetryDelay.h"

#include <esp_timer.h>

void RetryDelay::start(int64_t delay) { dueAt = esp_timer_get_time() + delay; }
void RetryDelay::clear() { dueAt = -1; }
bool RetryDelay::pending() const { return dueAt >= 0; }
bool RetryDelay::due() const { return pending() && esp_timer_get_time() >= dueAt; }
