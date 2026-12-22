#pragma once

#include <cstdint>

// Whether a stored record can be used. Sent over the app protocol; keep the numeric values.
enum class RecordState : uint8_t { Ready, Unreadable, Unavailable };
