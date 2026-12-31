#ifndef RESONANCE_TRANSMISSION_EASE_POLICY_H
#define RESONANCE_TRANSMISSION_EASE_POLICY_H

// Fyvem-Change: transmission-ease

#include <algorithm>
#include <array>
#include <cmath>

namespace resonance {

/// Time constants (seconds, on the decibel scale) of the transmission of a source that stays behind walls.
constexpr double kTransmissionRiseSec = 2.0;
constexpr double kTransmissionFallSec = 0.25;
/// A pooled player that starts again keeps the last occlusion of its old place until the next direct pass.
constexpr double kTransmissionSettleSec = 0.1;

/// Steam Audio traces the transmission along the one line from the source to the listener. A gap of a metre between thick
/// walls, or a thin wall, changes it by 20 dB from one step to the next. Only changes from wall to wall are eased: a
/// source that goes behind a wall, or comes out, takes the new value at once.
class TransmissionEase {
public:
    void restart() { playing_seconds_ = 0.0; }

    const std::array<float, 3>& step(const std::array<float, 3>& p_target, float p_occlusion, double p_delta) {
        const bool behind_wall = p_occlusion < 1.0f && *std::min_element(p_target.begin(), p_target.end()) < 1.0f;
        const bool ease = behind_wall && behind_wall_ && playing_seconds_ > kTransmissionSettleSec;
        for (size_t i = 0; i < value_.size(); ++i) {
            constexpr float kFloor = 1.0e-5f;
            const float target = std::max(p_target[i], kFloor);
            const double tau = target > value_[i] ? kTransmissionRiseSec : kTransmissionFallSec;
            value_[i] = ease ? value_[i] * std::pow(target / value_[i], static_cast<float>(1.0 - std::exp(-p_delta / tau))) : target;
        }
        behind_wall_ = behind_wall;
        playing_seconds_ += p_delta;
        return value_;
    }

private:
    std::array<float, 3> value_{ 1.0f, 1.0f, 1.0f };
    bool behind_wall_ = false;
    double playing_seconds_ = 0.0;
};

} // namespace resonance

#endif // RESONANCE_TRANSMISSION_EASE_POLICY_H
