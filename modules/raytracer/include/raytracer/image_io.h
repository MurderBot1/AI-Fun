#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rt {

// Encodes tightly packed 8-bit RGBA (width*height*4 bytes) as an RGB PNG (alpha is dropped).
// Dependency-free: uses uncompressed ("stored") deflate blocks, so files are large but every
// decoder reads them. Returns an empty vector on bad arguments.
std::vector<uint8_t> encodePng(const std::vector<uint8_t>& rgba, int width, int height);

// Writes binary PPM (P6) / PNG files. The format is chosen by writeImage() from the extension
// (".png" -> PNG, anything else -> PPM). Return false if the file cannot be written.
bool writePpm(const std::string& path, const std::vector<uint8_t>& rgba, int width, int height);
bool writePng(const std::string& path, const std::vector<uint8_t>& rgba, int width, int height);
bool writeImage(const std::string& path, const std::vector<uint8_t>& rgba, int width, int height);

} // namespace rt
