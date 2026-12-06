#pragma once
#include <array>
#include <vector>
#include <cstdint>
#include <algorithm>

struct ImageInspection {
    std::array<std::array<unsigned, 256>, 3> rgb{};
    size_t visible = 0, shadows = 0, highlights = 0;
    std::vector<uint32_t> clipping;
};
inline ImageInspection InspectPixels(const std::vector<uint16_t>& rgba)
{
    ImageInspection result;
    result.clipping.resize(rgba.size() / 4);
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        const unsigned alpha = rgba[i + 3];
        if (!alpha) continue;
        unsigned hi = 0;
        for (unsigned c = 0; c < 3; ++c) {
            const unsigned value = std::min(65535u, unsigned(rgba[i + c]) * 65535u / alpha);
            ++result.rgb[c][value >> 8]; hi = std::max(hi, value);
        }
        ++result.visible;
        if (hi >= 65534) { ++result.highlights; result.clipping[i / 4] = 0x96960000; }
        if (hi <= 1) { ++result.shadows; result.clipping[i / 4] = 0x96000096; }
    }
    return result;
}
