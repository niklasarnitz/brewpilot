#pragma once

#include <string>
#include <string_view>

namespace json
{
// Appends value as a quoted, escaped JSON string.
std::string &quote(std::string &json, std::string_view value);
} // namespace json
