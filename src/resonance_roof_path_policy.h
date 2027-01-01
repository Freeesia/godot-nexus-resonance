#ifndef RESONANCE_ROOF_PATH_POLICY_H
#define RESONANCE_ROOF_PATH_POLICY_H

// Fyvem-Change: roof-path

#include <algorithm>
#include <array>
#include <cmath>

#include <phonon.h>

#include "resonance_pathing_inputs_policy.h"

namespace resonance {

/// Time constant (seconds) of a playing source's roof path when the game sends a new one.
constexpr double kRoofPathEaseSec = 0.5;

/// The way over the roofs between a source and the listener: the gain per band after the diffraction, and the length the
/// distance attenuation is read at. A negative length = never set.
struct RoofPath {
    std::array<float, 3> gains{};
    float length = -1.0f;

    void ease_to(const RoofPath& p_target, double p_delta) {
        const float step = static_cast<float>(1.0 - std::exp(-p_delta / kRoofPathEaseSec));
        for (size_t i = 0; i < gains.size(); ++i)
            gains[i] += step * (p_target.gains[i] - gains[i]);
        length += step * (p_target.length - length);
    }
};

/// Gain per band the path effect gives one source, for sound from one direction (the squares of the spherical harmonics
/// up to an order sum to count / 4 pi). Steam Audio divides the EQ by its largest band when normalizeEQ is set.
inline std::array<float, 3> pathing_band_gains(const IPLPathEffectParams& p_params) {
    const int count = pathing_sh_coeff_count(p_params.order);
    float energy = 0.0f;
    for (int i = 0; i < count; ++i)
        energy += p_params.shCoeffs[i] * p_params.shCoeffs[i];
    if (energy <= 0.0f)
        return {};
    const float* eq = p_params.eqCoeffs;
    const float largest = std::max({ eq[0], eq[1], eq[2] });
    const float gain = std::sqrt(4.0f * 3.14159265f * energy / static_cast<float>(count)) /
                       (p_params.normalizeEQ && largest > 0.0f ? largest : 1.0f);
    return { gain * eq[0], gain * eq[1], gain * eq[2] };
}

/// The direct effect multiplies the transmission by the attenuation of the straight distance, so the ratio to the one at
/// the path's length goes into the lower limit. The baked paths add their own sound (p_pathing), and the roof path only
/// what is missing up to its own level: the energy of both together is that of the louder one.
inline float roof_path_transmission(float p_transmission, float p_gain, float p_attenuation_at_length, float p_attenuation,
                                    float p_pathing) {
    if (p_attenuation <= 0.0f)
        return p_transmission;
    const float roof = std::min(p_gain * p_attenuation_at_length / p_attenuation, 1.0f);
    const float pathing = p_pathing / p_attenuation;
    return std::max(p_transmission, std::sqrt(std::max(roof * roof - pathing * pathing, 0.0f)));
}

} // namespace resonance

#endif // RESONANCE_ROOF_PATH_POLICY_H
