#include "../lib/catch2/single_include/catch2/catch.hpp"
#include "../resonance_pathing_blend_policy.h"

using namespace resonance;

TEST_CASE("without a next batch the pathing moves over to the current one", "[pathing][blend]") {
    const PathingBlend blend{ 5, -1, 0.0f };
    REQUIRE(blend.beside(5) == 5);
    REQUIRE(blend.beside(4) == 5);
    REQUIRE(blend.incoming_weight(4, 5, 0.0f) == 1.0f);
}

TEST_CASE("the weight stays the same when the game swaps the two batches", "[pathing][blend]") {
    // The voices hold batch 4 and play batch 5 beside it.
    const PathingBlend before{ 4, 5, 0.7f };
    const PathingBlend after{ 5, 4, 0.3f };
    REQUIRE(before.beside(4) == 5);
    REQUIRE(after.beside(4) == 5);
    REQUIRE(before.incoming_weight(4, 5, 0.7f) == Approx(0.7f));
    REQUIRE(after.incoming_weight(4, 5, 0.7f) == Approx(0.7f));
}

TEST_CASE("a batch the game no longer wants fades out", "[pathing][blend]") {
    REQUIRE(PathingBlend{ 4, -1, 0.0f }.incoming_weight(4, 5, 0.7f) == 0.0f);
    REQUIRE(PathingBlend{ 6, -1, 0.0f }.incoming_weight(4, 5, 0.3f) == 0.0f);
    REQUIRE(PathingBlend{ 6, -1, 0.0f }.incoming_weight(4, 5, 0.7f) == 1.0f);
    REQUIRE(PathingBlend{ -1, -1, 0.0f }.beside(4) == -1);
}

TEST_CASE("the weight moves no faster than the step", "[pathing][blend]") {
    REQUIRE(pathing_blend_step(0.0f, 0.5f, 0.1f) == Approx(0.1f));
    REQUIRE(pathing_blend_step(0.45f, 0.5f, 0.1f) == 0.5f);
    REQUIRE(pathing_blend_step(0.5f, 0.0f, 0.1f) == Approx(0.4f));
}
