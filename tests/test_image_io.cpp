#include "raytracer/image_io.h"

#include <doctest/doctest.h>

#include <cstdio>
#include <fstream>
#include <iterator>

using namespace rt;

namespace {
uint32_t be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

uint32_t refCrc(const uint8_t* d, size_t n) { // bitwise reference CRC-32
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= d[i];
        for (int k = 0; k < 8; ++k)
            c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
    }
    return ~c;
}

// Minimal decoder for what encodePng produces: validates structure and returns RGB bytes.
bool decodeStoredPng(const std::vector<uint8_t>& png, int& w, int& h, std::vector<uint8_t>& rgb) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (png.size() < 8 || !std::equal(sig, sig + 8, png.begin()))
        return false;
    size_t pos = 8;
    std::vector<uint8_t> idat;
    bool sawEnd = false;
    while (pos + 12 <= png.size()) {
        const uint32_t len = be32(&png[pos]);
        if (pos + 12 + len > png.size())
            return false;
        const uint8_t* type = &png[pos + 4];
        if (be32(&png[pos + 8 + len]) != refCrc(type, 4 + len))
            return false; // chunk CRC mismatch
        if (std::equal(type, type + 4, "IHDR")) {
            w = int(be32(&png[pos + 8]));
            h = int(be32(&png[pos + 12]));
            if (png[pos + 16] != 8 || png[pos + 17] != 2)
                return false;
        } else if (std::equal(type, type + 4, "IDAT")) {
            idat.insert(idat.end(), &png[pos + 8], &png[pos + 8 + len]);
        } else if (std::equal(type, type + 4, "IEND")) {
            sawEnd = true;
        }
        pos += 12 + len;
    }
    if (!sawEnd || idat.size() < 6 || idat[0] != 0x78)
        return false;
    // Inflate stored blocks.
    std::vector<uint8_t> raw;
    size_t p = 2;
    for (;;) {
        if (p + 5 > idat.size())
            return false;
        const bool last = idat[p] & 1;
        if ((idat[p] >> 1) != 0)
            return false; // not stored
        const size_t n = idat[p + 1] | (idat[p + 2] << 8);
        if ((uint16_t(~n) & 0xFFFF) != (idat[p + 3] | (idat[p + 4] << 8)) ||
            p + 5 + n > idat.size())
            return false;
        raw.insert(raw.end(), idat.begin() + p + 5, idat.begin() + p + 5 + n);
        p += 5 + n;
        if (last)
            break;
    }
    // Adler-32 trailer.
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) {
        a = (a + v) % 65521u;
        b = (b + a) % 65521u;
    }
    if (p + 4 != idat.size() || be32(&idat[p]) != ((b << 16) | a))
        return false;
    rgb.clear();
    const size_t stride = size_t(w) * 3 + 1;
    if (raw.size() != stride * h)
        return false;
    for (int y = 0; y < h; ++y) {
        if (raw[y * stride] != 0)
            return false;
        rgb.insert(rgb.end(), raw.begin() + y * stride + 1, raw.begin() + (y + 1) * stride);
    }
    return true;
}
} // namespace

TEST_CASE("PNG encoder produces a valid, losslessly decodable file") {
    const int w = 37, h = 11;
    std::vector<uint8_t> rgba(w * h * 4);
    for (size_t i = 0; i < rgba.size(); ++i)
        rgba[i] = uint8_t((i * 7 + i / 5) & 0xFF);
    const auto png = encodePng(rgba, w, h);
    int dw = 0, dh = 0;
    std::vector<uint8_t> rgb;
    REQUIRE(decodeStoredPng(png, dw, dh, rgb));
    CHECK(dw == w);
    CHECK(dh == h);
    for (int i = 0; i < w * h; ++i)
        for (int c = 0; c < 3; ++c)
            REQUIRE(rgb[i * 3 + c] == rgba[i * 4 + c]);
}

TEST_CASE("PNG encoder splits images larger than one deflate block") {
    const int w = 300, h = 120; // 108k raw bytes -> two stored blocks
    std::vector<uint8_t> rgba(size_t(w) * h * 4, 200);
    for (size_t i = 0; i < rgba.size(); i += 4)
        rgba[i + 1] = uint8_t(i >> 8);
    const auto png = encodePng(rgba, w, h);
    int dw, dh;
    std::vector<uint8_t> rgb;
    REQUIRE(decodeStoredPng(png, dw, dh, rgb));
    CHECK(rgb.size() == size_t(w) * h * 3);
    CHECK(rgb[1] == rgba[1]);
    CHECK(rgb[rgb.size() - 2] == rgba[rgba.size() - 3]);
}

TEST_CASE("PNG/PPM writers reject bad input and pick format by extension") {
    CHECK(encodePng({}, 0, 0).empty());
    CHECK(encodePng(std::vector<uint8_t>(10), 2, 2).empty()); // wrong buffer size
    std::vector<uint8_t> rgba(4 * 4 * 4, 128);
    CHECK_FALSE(writeImage("/definitely/not/a/dir/x.png", rgba, 4, 4));

    const std::string base =
        "aifun_test_image_io"; // written to the working directory, then removed
    REQUIRE(writeImage(base + ".PNG", rgba, 4, 4)); // extension match is case-insensitive
    REQUIRE(writeImage(base + ".ppm", rgba, 4, 4));
    std::ifstream a(base + ".PNG", std::ios::binary), b(base + ".ppm", std::ios::binary);
    std::string ha(8, 0), hb(2, 0);
    a.read(&ha[0], 8);
    b.read(&hb[0], 2);
    CHECK(ha.substr(1, 3) == "PNG");
    CHECK(hb == "P6");
    std::remove((base + ".PNG").c_str());
    std::remove((base + ".ppm").c_str());
}
