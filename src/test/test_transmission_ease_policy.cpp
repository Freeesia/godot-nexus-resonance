#include "../lib/catch2/single_include/catch2/catch.hpp"
#include "../resonance_transmission_ease_policy.h"

using namespace resonance;

namespace {

constexpr double kFrame = 1.0 / 60.0;
const std::array<float, 3> kClear{ 1.0f, 1.0f, 1.0f };
const std::array<float, 3> kThick{ 0.015f, 0.002f, 0.001f };
const std::array<float, 3> kThin{ 0.2f, 0.025f, 0.01f };

float run(TransmissionEase& ease, const std::array<float, 3>& target, float occlusion, double seconds) {
    float low = 0.0f;
    for (double t = 0.0; t < seconds; t += kFrame)
        low = ease.step(target, occlusion, kFrame)[0];
    return low;
}

} // namespace

TEST_CASE("a thin wall passed in a moment does not jump out", "[transmission-ease]") {
    TransmissionEase ease;
    REQUIRE(run(ease, kThick, 0.0f, 1.0) == Approx(0.015f));
    REQUIRE(run(ease, kThin, 0.0f, 0.7) < 0.015f * 2.5f);
    REQUIRE(run(ease, kThin, 0.0f, 10.0) == Approx(0.2f).epsilon(0.05));
}

TEST_CASE("a source that goes behind a wall or comes out is not eased", "[transmission-ease]") {
    TransmissionEase ease;
    run(ease, kClear, 1.0f, 1.0);
    REQUIRE(ease.step(kThick, 0.4f, kFrame)[0] == Approx(0.015f));
    REQUIRE(ease.step(kClear, 0.4f, kFrame)[0] == 1.0f);
    REQUIRE(ease.step(kThick, 0.0f, kFrame)[0] == Approx(0.015f));
}

TEST_CASE("a sound that starts again takes the transmission of its new place", "[transmission-ease]") {
    TransmissionEase ease;
    run(ease, kThick, 0.0f, 1.0);
    ease.restart();
    ease.step(kThick, 0.0f, kFrame);
    REQUIRE(ease.step(kThin, 0.0f, kFrame)[0] == Approx(0.2f));
}
