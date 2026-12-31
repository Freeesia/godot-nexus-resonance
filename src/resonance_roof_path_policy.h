#ifndef RESONANCE_ROOF_PATH_POLICY_H
#define RESONANCE_ROOF_PATH_POLICY_H

// Fyvem-Change: roof-path

#include <algorithm>
#include <array>
#include <cmath>

namespace resonance {

/// Time constant (seconds) of a playing source's roof path when the game sends a new one.
constexpr double kRoofPathEaseSec = 0.5;

/// The way over the roofs between a source and the listener: the gain per band after the diffraction, and the length the
/// distance attenuation is read at. length 0 = never set.
struct RoofPath {
    std::array<float, 3> gains{};
    float length = 0.0f;

    void ease_to(const RoofPath& p_target, double p_delta) {
        const float step = static_cast<float>(1.0 - std::exp(-p_delta / kRoofPathEaseSec));
        for (size_t i = 0; i < gains.size(); ++i)
            gains[i] += step * (p_target.gains[i] - gains[i]);
        length += step * (p_target.length - length);
    }
};

/// The direct effect multiplies the transmission by the attenuation of the straight distance, so the ratio to the one at
/// the path's length goes into the lower limit.
inline float roof_path_transmission(float p_transmission, float p_gain, float p_attenuation_at_length, float p_attenuation) {
    if (p_attenuation <= 0.0f)
        return p_transmission;
    return std::max(p_transmission, std::min(p_gain * p_attenuation_at_length / p_attenuation, 1.0f));
}

} // namespace resonance

#endif // RESONANCE_ROOF_PATH_POLICY_H
