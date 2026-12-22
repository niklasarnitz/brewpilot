#pragma once

#include <stdint.h>

// Host tests generate their own key pair (TestSigner.h) and put its public half here before the update
// service starts, so the real verifier is exercised without the firmware's private key.
namespace ota
{
inline uint8_t signingKey[65];
} // namespace ota
