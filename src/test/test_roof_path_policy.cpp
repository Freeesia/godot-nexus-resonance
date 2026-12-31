#include "../lib/catch2/single_include/catch2/catch.hpp"
#include "../resonance_roof_path_policy.h"

using namespace resonance;

TEST_CASE("the roof path is a lower limit of the transmission", "[roof-path]") {
    REQUIRE(roof_path_transmission(0.02f, 0.1f, 0.5f, 0.5f) == Approx(0.1f));
    REQUIRE(roof_path_transmission(0.3f, 0.1f, 0.5f, 0.5f) == Approx(0.3f));
}

TEST_CASE("a roof path longer than the straight distance is attenuated at its own length", "[roof-path]") {
    // The direct effect applies the straight distance's 0.5, which leaves 0.1 * 0.2 at the listener.
    REQUIRE(0.5f * roof_path_transmission(0.0f, 0.1f, 0.2f, 0.5f) == Approx(0.1f * 0.2f));
    REQUIRE(roof_path_transmission(0.02f, 0.1f, 0.0f, 0.0f) == Approx(0.02f));
}

TEST_CASE("a playing source moves to a new roof path without a step", "[roof-path]") {
    RoofPath path{ { 0.0f, 0.0f, 0.0f }, 50.0f };
    const RoofPath target{ { 0.4f, 0.2f, 0.1f }, 100.0f };
    float largest = 0.0f;
    for (int frame = 0; frame < 300; ++frame) {
        const float before = path.gains[0];
        path.ease_to(target, 1.0 / 60.0);
        largest = std::max(largest, path.gains[0] - before);
    }
    REQUIRE(largest < 0.4f * 0.04f);
    REQUIRE(path.gains[0] == Approx(0.4f).margin(1.0e-3));
    REQUIRE(path.length == Approx(100.0f).margin(0.1));
}
