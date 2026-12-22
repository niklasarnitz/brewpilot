#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace hex
{
// Writes 2 * size lowercase digits and no terminator.
void encode(const uint8_t *bytes, size_t size, char *out);
// False unless text is exactly 2 * size lowercase digits; out is then unspecified.
bool decode(std::string_view text, uint8_t *out, size_t size);
} // namespace hex
