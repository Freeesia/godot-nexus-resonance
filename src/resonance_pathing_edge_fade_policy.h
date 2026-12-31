#ifndef RESONANCE_PATHING_EDGE_FADE_POLICY_H
#define RESONANCE_PATHING_EDGE_FADE_POLICY_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

#include "resonance_pathing_fetch_policy.h"

namespace resonance {

/// Where the baked paths of a probe batch end (Fyvem-Change: pathing-edge-fade). A fade of 0 = no fade.
struct PathingEdgeFade {
    /// Longest baked path (m), measured from probe to probe as Steam Audio measures it.
    float path_range = 0.0f;
    /// Length of the fade before path_range (m).
    float path_fade = 0.0f;
    /// Horizontal extent of the probes; a source or listener outside has no path.
    float min_x = 0.0f;
    float min_z = 0.0f;
    float max_x = 0.0f;
    float max_z = 0.0f;
    /// Length of the fade before the edge of that extent (m).
    float area_fade = 0.0f;
};

/// 1 up to fade metres before the edge, 0 at the edge and beyond.
inline float pathing_edge_gain(float distance_to_edge, float fade) {
    return fade > 0.0f ? std::clamp(distance_to_edge / fade, 0.0f, 1.0f) : 1.0f;
}

/// Gain for a source or a listener at x, z.
inline float pathing_edge_gain_at(const PathingEdgeFade& edge, float x, float z) {
    return pathing_edge_gain(std::min({x - edge.min_x, edge.max_x - x, z - edge.min_z, edge.max_z - z}), edge.area_fade);
}

/// Time constant of the path coefficients. A step settles to 86 % in 0.5 s, like a 0.5 s moving average.
constexpr float kPathingCoeffSmoothingSeconds = 0.25f;
/// Time a path takes to come in on a sound that had none: 30 m at 54 km/h, the pace of the fade at the edges.
constexpr float kPathingOnsetSeconds = 2.0f;
/// Sum of squares below which coefficients on their way to 0 become 0, so they never reach denormals.
constexpr float kPathingSilentEnergy = 1e-12f;

inline float pathing_coeff_smoothing_step(float block_seconds) {
    return 1.0f - std::exp(-block_seconds / kPathingCoeffSmoothingSeconds);
}

/// A path missing for up to this long keeps its share: one 0.1 s pathing pass can miss a probe.
constexpr float kPathingGapSeconds = 0.15f;

/// Share of its path a sound plays, 0 to 1. A sound that starts with a path has all of it; one that starts without a path
/// has none, as nothing of it was heard yet.
/// Steam Audio finds no path where the probes do not reach (height, holes, walls around them). No distance tells that
/// beforehand, so a path that begins on a playing sound comes in over kPathingOnsetSeconds.
struct PathingPresence {
    float share = 1.0f;
    float missing_seconds = 0.0f;
    bool heard = false;

    void step(bool has_path, float block_seconds) {
        if (has_path) {
            heard = true;
            missing_seconds = 0.0f;
            share = std::min(1.0f, share + block_seconds / kPathingOnsetSeconds);
            return;
        }
        missing_seconds += block_seconds;
        if (!heard)
            share = 0.0f;
        else if (missing_seconds > kPathingGapSeconds)
            share *= 1.0f - pathing_coeff_smoothing_step(block_seconds);
    }
};

struct PathingCoeffs {
    std::array<float, kPathingFetchedShCoeffs> sh{};
    std::array<float, 3> eq{};

    float energy() const {
        float sum = 0.0f;
        for (const float c : sh)
            sum += c * c;
        return sum;
    }
};

/// Moves the played coefficients towards the fetched ones times presence (PathingPresence::share). Paths are measured from probe to probe, so a
/// moving source changes in steps.
inline void pathing_ease_coeffs(PathingCoeffs& played, const PathingCoeffs& fetched, float presence, float block_seconds) {
    const float step = pathing_coeff_smoothing_step(block_seconds);
    const bool has_path = fetched.energy() > 0.0f;
    // Without a path the EQ has no meaning: a path that ends keeps its own, one that begins takes the new one.
    const float eq_step = !has_path ? 0.0f : (played.energy() == 0.0f ? 1.0f : step);
    for (size_t i = 0; i < played.sh.size(); i++)
        played.sh[i] += (fetched.sh[i] * presence - played.sh[i]) * step;
    for (size_t b = 0; b < played.eq.size(); b++)
        played.eq[b] += (fetched.eq[b] - played.eq[b]) * eq_step;
    if (!has_path && played.energy() < kPathingSilentEnergy)
        played.sh.fill(0.0f);
}

} // namespace resonance

#endif // RESONANCE_PATHING_EDGE_FADE_POLICY_H
