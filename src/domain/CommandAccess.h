#pragma once

#include <cstdint>

enum class CommandAccess : uint8_t
{
    Free,
    WeightSession, // The app can change its own teaching session.
    Programming,   // Another reservation, or one released this pass.
    Operation,     // Water, a firmware update, or the pass that ends either.
};

bool editsBlocked(CommandAccess access);
bool teachingBlocked(CommandAccess access);
bool remoteDisarmBlocked(CommandAccess access);
