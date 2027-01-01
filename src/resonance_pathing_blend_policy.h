#ifndef RESONANCE_PATHING_BLEND_POLICY_H
#define RESONANCE_PATHING_BLEND_POLICY_H

// Fyvem-Change: pathing-blend

#include <algorithm>
#include <cstdint>

namespace resonance {

/// The probe batches the game wants the pathing from. next = -1 or weight = 0: only current.
struct PathingBlend {
    int32_t current = -1;
    int32_t next = -1;
    /// Share of next, 0 to 1.
    float weight = 0.0f;

    float share(int32_t p_batch) const {
        const float w = next >= 0 && next != current ? weight : 0.0f;
        return p_batch == current ? 1.0f - w : (p_batch == next ? w : 0.0f);
    }

    /// The batch to play beside p_held, or p_held when no other batch has a share.
    int32_t beside(int32_t p_held) const {
        const float of_current = p_held == current ? 0.0f : share(current);
        const float of_next = p_held == next ? 0.0f : share(next);
        if (of_current <= 0.0f && of_next <= 0.0f)
            return p_held;
        return of_next > of_current ? next : current;
    }

    /// Weight of p_incoming against p_held. When the game wants neither, the louder one now takes over, and then makes way.
    float incoming_weight(int32_t p_held, int32_t p_incoming, float p_weight) const {
        const float incoming = share(p_incoming);
        const float sum = incoming + share(p_held);
        if (sum <= 0.0f)
            return p_weight < 0.5f ? 0.0f : 1.0f;
        return incoming / sum;
    }
};

/// Moves p_weight towards p_target by at most p_step.
inline float pathing_blend_step(float p_weight, float p_target, float p_step) {
    return p_weight < p_target ? std::min(p_target, p_weight + p_step) : std::max(p_target, p_weight - p_step);
}

} // namespace resonance

#endif // RESONANCE_PATHING_BLEND_POLICY_H
