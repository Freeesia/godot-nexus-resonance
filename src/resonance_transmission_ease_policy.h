#ifndef RESONANCE_TRANSMISSION_EASE_POLICY_H
#define RESONANCE_TRANSMISSION_EASE_POLICY_H

// Fyvem-Change: transmission-ease

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace resonance {

/// Time constants (seconds, on the decibel scale) of the transmission of a source that stays behind walls.
constexpr double kTransmissionRiseSec = 2.0;
constexpr double kTransmissionFallSec = 0.25;
/// A source or a listener that moves further than this (metres) from one direct pass to the next was teleported.
constexpr float kTransmissionTeleportDistance = 5.0f;

/// Where a direct pass computed a transmission, and for which play of the source.
struct TransmissionPlace {
    std::array<float, 3> source{};
    std::array<float, 3> listener{};
    uint64_t play = 0;

    bool follows(const TransmissionPlace& p_last) const {
        return play == p_last.play && near(source, p_last.source) && near(listener, p_last.listener);
    }

private:
    static bool near(const std::array<float, 3>& a, const std::array<float, 3>& b) {
        const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
        return x * x + y * y + z * z <= kTransmissionTeleportDistance * kTransmissionTeleportDistance;
    }
};

/// Steam Audio traces the transmission along the one line from the source to the listener. A gap of a metre between thick
/// walls, or a thin wall, changes it by 20 dB from one step to the next. Only changes from wall to wall are eased: a
/// source that goes behind a wall, or comes out, takes the new value at once, and so does the first result after a play or
/// a teleport.
class TransmissionEase {
public:
    const std::array<float, 3>& step(const std::array<float, 3>& p_target, float p_occlusion, const TransmissionPlace& p_place, double p_delta) {
        const bool behind_wall = p_occlusion < 1.0f && *std::min_element(p_target.begin(), p_target.end()) < 1.0f;
        const bool ease = behind_wall && behind_wall_ && p_place.follows(place_);
        for (size_t i = 0; i < value_.size(); ++i) {
            constexpr float kFloor = 1.0e-5f;
            const float target = std::max(p_target[i], kFloor);
            const double tau = target > value_[i] ? kTransmissionRiseSec : kTransmissionFallSec;
            value_[i] = ease ? value_[i] * std::pow(target / value_[i], static_cast<float>(1.0 - std::exp(-p_delta / tau))) : target;
        }
        behind_wall_ = behind_wall;
        place_ = p_place;
        return value_;
    }

private:
    std::array<float, 3> value_{ 1.0f, 1.0f, 1.0f };
    bool behind_wall_ = false;
    TransmissionPlace place_;
};

} // namespace resonance

#endif // RESONANCE_TRANSMISSION_EASE_POLICY_H
