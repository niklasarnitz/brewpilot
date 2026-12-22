#include "utils/Hex.h"

namespace hex
{
namespace
{
constexpr std::string_view digits = "0123456789abcdef";
}

void encode(const uint8_t *bytes, size_t size, char *out)
{
    for (size_t i = 0; i < size; ++i)
    {
        out[2 * i] = digits[bytes[i] >> 4];
        out[2 * i + 1] = digits[bytes[i] & 15];
    }
}

bool decode(std::string_view text, uint8_t *out, size_t size)
{
    if (text.size() != 2 * size || text.find_first_not_of(digits) != std::string_view::npos)
        return false;
    for (size_t i = 0; i < size; ++i)
        out[i] = uint8_t(digits.find(text[2 * i]) << 4 | digits.find(text[2 * i + 1]));
    return true;
}
} // namespace hex
