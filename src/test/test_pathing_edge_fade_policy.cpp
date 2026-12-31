#include "../lib/catch2/single_include/catch2/catch.hpp"
#include "../resonance_pathing_edge_fade_policy.h"

using namespace resonance;

namespace {

constexpr float kBlock = 512.0f / 48000.0f;

/// One playing sound, as ResonanceStreamPlayback drives it: a coefficient per block.
struct Voice {
    PathingCoeffs played{};
    PathingPresence presence;

    explicit Voice(float first) {
        played.sh[0] = first;
        presence.step(first != 0.0f, kBlock);
    }

    void run(float fetched, float seconds, float eq = 1.0f) {
        PathingCoeffs live;
        live.sh[0] = fetched;
        live.eq = {eq, eq, eq};
        for (float t = 0.0f; t < seconds; t += kBlock) {
            pathing_ease_coeffs(played, live, presence.share, kBlock);
            presence.step(fetched != 0.0f, kBlock);
        }
    }
};

} // namespace

TEST_CASE("pathing fades to zero at the baked range", "[pathing][edge]") {
    REQUIRE(pathing_edge_gain(100.0f - 70.0f, 30.0f) == Approx(1.0f));
    REQUIRE(pathing_edge_gain(100.0f - 85.0f, 30.0f) == Approx(0.5f));
    REQUIRE(pathing_edge_gain(100.0f - 100.0f, 30.0f) == 0.0f);
    REQUIRE(pathing_edge_gain(100.0f - 130.0f, 30.0f) == 0.0f);
}

TEST_CASE("pathing fades to zero at the edge of the probes", "[pathing][edge]") {
    const PathingEdgeFade edge{200.0f, 100.0f, -160.0f, -160.0f, 416.0f, 416.0f, 30.0f};
    REQUIRE(pathing_edge_gain_at(edge, 100.0f, 100.0f) == Approx(1.0f));
    REQUIRE(pathing_edge_gain_at(edge, -145.0f, 100.0f) == Approx(0.5f));
    REQUIRE(pathing_edge_gain_at(edge, 100.0f, 401.0f) == Approx(0.5f));
    REQUIRE(pathing_edge_gain_at(edge, 500.0f, 100.0f) == 0.0f);
}

TEST_CASE("a batch without a fade keeps the pathing gain", "[pathing][edge]") {
    REQUIRE(pathing_edge_gain(-1.0f, 0.0f) == 1.0f);
    REQUIRE(pathing_edge_gain_at({}, 1000.0f, 1000.0f) == 1.0f);
}

TEST_CASE("a sound that starts with a path has all of it", "[pathing][edge]") {
    Voice voice(0.5f);
    voice.run(0.5f, 0.1f);
    REQUIRE(voice.played.sh[0] == Approx(0.5f));
}

TEST_CASE("a path that begins on a playing sound comes in over two seconds", "[pathing][edge]") {
    Voice voice(0.0f);
    voice.run(0.0f, 3.0f);
    voice.run(0.5f, 0.5f);
    REQUIRE(voice.played.sh[0] < 0.5f * 0.25f);
    voice.run(0.5f, 0.5f);
    REQUIRE(voice.played.sh[0] == Approx(0.5f * 0.38f).epsilon(0.05));
    voice.run(0.5f, 2.0f);
    REQUIRE(voice.played.sh[0] == Approx(0.5f).epsilon(0.02));
}

TEST_CASE("a path that is late for the start of a sound comes in over two seconds", "[pathing][edge]") {
    Voice voice(0.0f);
    voice.run(0.0f, 0.05f);
    voice.run(0.5f, 0.5f);
    REQUIRE(voice.played.sh[0] < 0.5f * 0.25f);
}

TEST_CASE("a path that misses one pathing pass again and again does not sink", "[pathing][edge]") {
    Voice voice(0.5f);
    float lowest = 0.5f;
    for (int i = 0; i < 20; ++i) {
        voice.run(0.0f, 0.1f);
        lowest = std::min(lowest, voice.played.sh[0]);
        voice.run(0.5f, 0.3f);
    }
    REQUIRE(lowest > 0.5f * 0.5f);
}

TEST_CASE("a path lost for a moment does not fall silent or jump back", "[pathing][edge]") {
    Voice voice(0.5f);
    voice.run(0.0f, 0.1f);
    const float lowest = voice.played.sh[0];
    REQUIRE(lowest > 0.5f * 0.6f);
    voice.run(0.5f, kBlock);
    REQUIRE(voice.played.sh[0] == Approx(lowest).epsilon(0.03));
}

TEST_CASE("a path that ends reaches exactly zero and keeps its tone", "[pathing][edge]") {
    Voice voice(0.5f);
    voice.run(0.5f, 3.0f, 0.4f);
    voice.run(0.0f, 1.0f, 1.0f);
    REQUIRE(voice.played.sh[0] > 0.0f);
    REQUIRE(voice.played.eq[0] == Approx(0.4f).epsilon(0.01));
    voice.run(0.0f, 4.0f, 1.0f);
    REQUIRE(voice.played.sh[0] == 0.0f);
    voice.run(0.5f, kBlock, 0.9f);
    REQUIRE(voice.played.eq[0] == Approx(0.9f));
}
