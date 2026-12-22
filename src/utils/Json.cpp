#include "utils/Json.h"

#include "utils/Hex.h"

namespace json
{
std::string &quote(std::string &json, std::string_view value)
{
    json += '"';
    for (const char c : value)
    {
        const auto byte = uint8_t(c);
        if (byte < 32)
        {
            char code[2];
            hex::encode(&byte, 1, code);
            json.append("\\u00").append(code, sizeof(code));
            continue;
        }
        if (c == '"' || c == '\\')
            json += '\\';
        json += c;
    }
    return json += '"';
}
} // namespace json
