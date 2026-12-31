#include "../lib/catch2/single_include/catch2/catch.hpp"
#include "../resonance_pathing_edge_fade_policy.h"

using namespace resonance;

TEST_CASE("pathing fades to zero at the baked range", "[pathing][edge]") {
    REQUIRE(pathing_edge_gain(100.0f - 70.0f, 30.0f) == Approx(1.0f));
    REQUIRE(pathing_edge_gain(100.0f - 85.0f, 30.0f) == Approx(0.5f));
    REQUIRE(pathing_edge_gain(100.0f - 100.0f, 30.0f) == 0.0f);
    REQUIRE(pathing_edge_gain(100.0f - 130.0f, 30.0f) == 0.0f);
}

TEST_CASE("pathing fades to zero at the edge of the probes", "[pathing][edge]") {
    const PathingEdgeFade edge{100.0f, 30.0f, -160.0f, -160.0f, 416.0f, 416.0f};
    REQUIRE(pathing_edge_gain_for_source(edge, 100.0f, 100.0f) == Approx(1.0f));
    REQUIRE(pathing_edge_gain_for_source(edge, -145.0f, 100.0f) == Approx(0.5f));
    REQUIRE(pathing_edge_gain_for_source(edge, 100.0f, 401.0f) == Approx(0.5f));
    REQUIRE(pathing_edge_gain_for_source(edge, 500.0f, 100.0f) == 0.0f);
}

TEST_CASE("a batch without a fade keeps the pathing gain", "[pathing][edge]") {
    REQUIRE(pathing_edge_gain(-1.0f, 0.0f) == 1.0f);
    REQUIRE(pathing_edge_gain_for_source({}, 1000.0f, 1000.0f) == 1.0f);
}
