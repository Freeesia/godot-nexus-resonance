#include "../lib/catch2/single_include/catch2/catch.hpp"
#include "../resonance_band_eq.h"

#include <cmath>

using namespace resonance;

namespace {

constexpr float kRate = 48000.0f;
constexpr int kFrames = 512;

// Level of an 8 kHz tone after one block, over the second half so that the filters have settled.
float block_db(BandEq& eq, const BandDecibels& target) {
    float left[kFrames];
    float right[kFrames];
    for (int i = 0; i < kFrames; ++i)
        left[i] = right[i] = std::sin(2.0f * 3.14159265f * 8000.0f * static_cast<float>(i) / kRate);
    float* channels[2] = {left, right};
    eq.process(channels, 2, kFrames, target, kRate);
    float sum = 0.0f;
    for (int i = kFrames / 2; i < kFrames; ++i)
        sum += left[i] * left[i];
    return 10.0f * std::log10(sum / (kFrames / 2) * 2.0f);
}

} // namespace

TEST_CASE("The first block of a voice has its band gains, and later changes are eased", "[band_eq]") {
    BandDecibels far{};
    solve_band_filters({2, 2, 1, 0, -1, -6, -25, -40}, kRate, far);

    BandEq eq;
    REQUIRE(block_db(eq, far) == Approx(-25.0f).margin(0.5f));
    REQUIRE(block_db(eq, {}) < -15.0f);

    eq.restart();
    REQUIRE(block_db(eq, {}) == Approx(0.0f).margin(0.01f));
}
