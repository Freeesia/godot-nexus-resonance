#include "../lib/catch2/single_include/catch2/catch.hpp"
#include "../resonance_transmission_ease_policy.h"

using namespace resonance;

namespace {

constexpr double kFrame = 1.0 / 60.0;
const std::array<float, 3> kClear{ 1.0f, 1.0f, 1.0f };
const std::array<float, 3> kThick{ 0.015f, 0.002f, 0.001f };
const std::array<float, 3> kThin{ 0.2f, 0.025f, 0.01f };

const TransmissionPlace kPlace{ { 100.0f, 1.0f, 0.0f }, { 0.0f, 1.6f, 0.0f }, 1 };

float run(TransmissionEase& ease, const std::array<float, 3>& target, float occlusion, double seconds) {
    float low = 0.0f;
    for (double t = 0.0; t < seconds; t += kFrame)
        low = ease.step(target, occlusion, kPlace, kFrame)[0];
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
    REQUIRE(ease.step(kThick, 0.4f, kPlace, kFrame)[0] == Approx(0.015f));
    REQUIRE(ease.step(kClear, 0.4f, kPlace, kFrame)[0] == 1.0f);
    REQUIRE(ease.step(kThick, 0.0f, kPlace, kFrame)[0] == Approx(0.015f));
}

TEST_CASE("the first result after a play or a teleport is not eased", "[transmission-ease]") {
    TransmissionPlace place = kPlace;
    SECTION("play") { place.play = 2; }
    SECTION("source") { place.source[0] += 6.0f; }
    SECTION("listener") { place.listener[2] -= 6.0f; }
    TransmissionEase ease;
    run(ease, kThick, 0.0f, 1.0);
    REQUIRE(ease.step(kThin, 0.0f, place, kFrame)[0] == Approx(0.2f));
    REQUIRE(ease.step(kThick, 0.0f, place, kFrame)[0] > 0.15f);
}
