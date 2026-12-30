#ifndef RESONANCE_PATHING_LEVEL_PANNING_H
#define RESONANCE_PATHING_LEVEL_PANNING_H

#include "resonance_constants.h"
#include <algorithm>
#include <phonon.h>

namespace godot {

/// Fyvem-Change: spatial-crossfade. Pathing for a voice without HRTF: the path EQ as three one-pole bands and a level difference
/// between the ears, from the omni and first-order coefficients. IPLPathEffect costs about ten times as much per block.
class PathingLevelPanning {
    float low_ = 0.0f;
    float mid_ = 0.0f;
    // Per ear and band, at the end of the last block.
    float gains_[2][3] = {};

  public:
    /// Writes over the two channels of out. level = gain at the end of the block; the start is the end of the last block.
    void process(const IPLAudioBuffer& in, const IPLPathEffectParams& params, IPLAudioBuffer& out, float level, int frame_size, int sample_rate) {
        // Steam Audio's real SH: Y00 = 0.2821, Y1 = 0.4886 * (-x, y, -z) in world space.
        const IPLVector3& right = params.listener.right;
        const float* sh = params.shCoeffs;
        const float omni = sh[0] / 0.28209479f;
        const float side = params.order < 1 ? 0.0f : (-sh[1] * right.x + sh[2] * right.y - sh[3] * right.z) / 0.48860251f;
        const float ears[2] = {std::max(0.0f, resonance::kLevelPanCenter * omni - resonance::kLevelPanSide * side) * level,
                               std::max(0.0f, resonance::kLevelPanCenter * omni + resonance::kLevelPanSide * side) * level};
        float steps[2][3];
        for (int c = 0; c < 2; c++) {
            for (int b = 0; b < 3; b++)
                steps[c][b] = (ears[c] * std::clamp(params.eqCoeffs[b], resonance::kPathEQCoeffMin, resonance::kPathEQCoeffMax) - gains_[c][b]) /
                              static_cast<float>(frame_size);
        }
        // Steam Audio's band edges, 800 Hz and 8 kHz.
        const float k_low = std::min(1.0f, 6.2831853f * 800.0f / static_cast<float>(sample_rate));
        const float k_mid = std::min(1.0f, 6.2831853f * 8000.0f / static_cast<float>(sample_rate));
        for (int i = 0; i < frame_size; i++) {
            const float x = 0.5f * (in.data[0][i] + in.data[1][i]);
            low_ += k_low * (x - low_);
            mid_ += k_mid * (x - mid_);
            const float bands[3] = {low_, mid_ - low_, x - mid_};
            for (int c = 0; c < 2; c++) {
                float y = 0.0f;
                for (int b = 0; b < 3; b++) {
                    gains_[c][b] += steps[c][b];
                    y += gains_[c][b] * bands[b];
                }
                out.data[c][i] = y;
            }
        }
    }
};

} // namespace godot

#endif // RESONANCE_PATHING_LEVEL_PANNING_H
