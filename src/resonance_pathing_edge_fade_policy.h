#ifndef RESONANCE_PATHING_EDGE_FADE_POLICY_H
#define RESONANCE_PATHING_EDGE_FADE_POLICY_H

#include <algorithm>
#include <cmath>

namespace resonance {

/// Where the baked paths of a probe batch end (Fyvem-Change: pathing-edge-fade). fade 0 = no fade.
struct PathingEdgeFade {
    /// Longest baked path (m), measured from probe to probe as Steam Audio measures it.
    float path_range = 0.0f;
    /// Length of the fade before the edge (m).
    float fade = 0.0f;
    /// Horizontal extent of the probes; a source outside has no path.
    float min_x = 0.0f;
    float min_z = 0.0f;
    float max_x = 0.0f;
    float max_z = 0.0f;
};

/// 1 up to fade metres before the edge, 0 at the edge and beyond.
inline float pathing_edge_gain(float distance_to_edge, float fade) {
    return fade > 0.0f ? std::clamp(distance_to_edge / fade, 0.0f, 1.0f) : 1.0f;
}

inline float pathing_edge_gain_for_source(const PathingEdgeFade& edge, float x, float z) {
    return pathing_edge_gain(std::min({x - edge.min_x, edge.max_x - x, z - edge.min_z, edge.max_z - z}), edge.fade);
}

/// Time constant of the path coefficients. A step settles to 86 % in 0.5 s, like a 0.5 s moving average.
constexpr float kPathingCoeffSmoothingSeconds = 0.25f;

inline float pathing_coeff_smoothing_step(float block_seconds) {
    return 1.0f - std::exp(-block_seconds / kPathingCoeffSmoothingSeconds);
}

} // namespace resonance

#endif // RESONANCE_PATHING_EDGE_FADE_POLICY_H
