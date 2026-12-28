#pragma once

#include <cstdint>

// The outcome of a settings edit or machine command. Sent over the app protocol; keep the numeric values.
enum class CommandResult : uint8_t { Ok, Busy, StorageError, Invalid, Stale };
