#ifndef RESONANCE_SUBMIX_CHAIN_H
#define RESONANCE_SUBMIX_CHAIN_H

#include <godot_cpp/variant/packed_float32_array.hpp>

#include <array>
#include <cstdint>

namespace resonance {

/// One RadioFX in an Audio Submix: input band-pass -> distortion -> ring modulation -> output band-pass. Hz.
struct RadioFxParams {
    float freq_low = 0.0f;
    float freq_hi = 0.0f;
    float fudge = 0.0f;
    float rm_mod_freq = 0.0f;
    float rm_mix = 0.0f;
    float o_freq_lo = 0.0f;
    float o_freq_hi = 0.0f;
};

/// Effects and output gain of the Audio Submix a voice or bus goes through. Trivially copyable for LatestValueSlot.
struct SubmixParams {
    static constexpr int kMaxEffects = 8;
    /// Floats per effect in the packed form: the RadioFxParams fields in order.
    static constexpr int kPackedStride = 7;

    int32_t effect_count = 0;
    std::array<RadioFxParams, kMaxEffects> effects{};
    float gain_left = 1.0f;
    float gain_right = 1.0f;
    /// Bumped on every change, so a consumer can tell a new value from the one it holds.
    uint32_t serial = 0;

    /// Main thread. Returns false, keeping the previous setting, when the array is not a whole number of effects, holds more
    /// than kMaxEffects or has a non-finite value.
    bool set(const godot::PackedFloat32Array& packed, float left, float right);
};

/// Audio-thread state of one SubmixParams over a stereo signal. No allocation after construction.
class SubmixChain {
  public:
    /// Takes new parameters. Filter memory is kept when only the values change, so a change does not click.
    void configure(const SubmixParams& params, float mix_rate);
    /// RadioFX chain in place over interleaved stereo (stride in floats between frames).
    void process_effects(float* left, float* right, int frames, int stride);
    /// Output gain in place, ramped from the previous block's gain.
    void apply_gain(float* left, float* right, int frames, int stride);
    bool has_effects() const { return params_.effect_count > 0; }
    bool needs_gain() const {
        return params_.gain_left != 1.0f || params_.gain_right != 1.0f || prev_gain_left_ != 1.0f || prev_gain_right_ != 1.0f;
    }

  private:
    struct Biquad {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        float z1[2] = {}, z2[2] = {};
        void set_highpass(float freq, float rate);
        void set_lowpass(float freq, float rate);
        float process(float x, int channel) {
            const float y = b0 * x + z1[channel];
            z1[channel] = b1 * x - a1 * y + z2[channel];
            z2[channel] = b2 * x - a2 * y;
            return y;
        }
    };

    struct RadioFxState {
        Biquad in_hp, in_lp, out_hp, out_lp;
        double phase = 0.0;
    };

    SubmixParams params_{};
    std::array<RadioFxState, SubmixParams::kMaxEffects> states_{};
    float mix_rate_ = 48000.0f;
    float prev_gain_left_ = 1.0f;
    float prev_gain_right_ = 1.0f;
};

} // namespace resonance

#endif // RESONANCE_SUBMIX_CHAIN_H
