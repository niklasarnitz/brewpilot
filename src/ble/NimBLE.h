#pragma once

// NimBLE's FreeRTOS stubs have unused parameters. Keep -Werror for our code.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include <NimBLEDevice.h>
#pragma GCC diagnostic pop
