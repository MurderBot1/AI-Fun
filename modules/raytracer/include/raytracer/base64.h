#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rt {

std::string base64Encode(const std::vector<uint8_t>& data);
// Strict decoder (standard alphabet, '=' padding only at the end, no whitespace).
bool base64Decode(const std::string& text, std::vector<uint8_t>& out);

} // namespace rt
