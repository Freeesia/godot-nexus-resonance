#include "resonance_submix_chain.h"

#include <algorithm>
#include <cmath>

namespace resonance {

namespace {
constexpr double kTwoPi = 6.283185307179586;
constexpr float kButterworthQ = 0.70710678f;

float clamp_freq(float freq, float rate) { return std::clamp(freq, 10.0f, rate * 0.45f); }
} // namespace

bool SubmixParams::set(const godot::PackedFloat32Array& packed, float left, float right) {
    const int64_t size = packed.size();
    if (size % kPackedStride != 0 || size / kPackedStride > kMaxEffects)
        return false;
    // A non-finite value would stay in the filter states for good, so the whole setting is refused.
    const float* p = packed.ptr();
    if (!std::all_of(p, p + size, [](float v) { return std::isfinite(v); }) || !std::isfinite(left) || !std::isfinite(right))
        return false;
    effect_count = static_cast<int32_t>(size / kPackedStride);
    for (int i = 0; i < effect_count; ++i, p += kPackedStride)
        effects[i] = {p[0], p[1], p[2], p[3], p[4], p[5], p[6]};
    gain_left = left;
    gain_right = right;
    ++serial;
    return true;
}

// RBJ Audio EQ Cookbook, Q = 1/sqrt(2).
void SubmixChain::Biquad::set_highpass(float freq, float rate) {
    const float w = static_cast<float>(kTwoPi) * clamp_freq(freq, rate) / rate;
    const float alpha = std::sin(w) / (2.0f * kButterworthQ);
    const float cw = std::cos(w);
    const float a0 = 1.0f + alpha;
    b0 = (1.0f + cw) * 0.5f / a0;
    b1 = -(1.0f + cw) / a0;
    b2 = b0;
    a1 = -2.0f * cw / a0;
    a2 = (1.0f - alpha) / a0;
}

void SubmixChain::Biquad::set_lowpass(float freq, float rate) {
    const float w = static_cast<float>(kTwoPi) * clamp_freq(freq, rate) / rate;
    const float alpha = std::sin(w) / (2.0f * kButterworthQ);
    const float cw = std::cos(w);
    const float a0 = 1.0f + alpha;
    b0 = (1.0f - cw) * 0.5f / a0;
    b1 = (1.0f - cw) / a0;
    b2 = b0;
    a1 = -2.0f * cw / a0;
    a2 = (1.0f - alpha) / a0;
}

void SubmixChain::configure(const SubmixParams& params, float mix_rate) {
    for (int i = params_.effect_count; i < params.effect_count; ++i)
        states_[i] = {};
    params_ = params;
    mix_rate_ = mix_rate;
    for (int i = 0; i < params_.effect_count; ++i) {
        const RadioFxParams& fx = params_.effects[i];
        RadioFxState& st = states_[i];
        st.in_hp.set_highpass(fx.freq_low, mix_rate_);
        st.in_lp.set_lowpass(fx.freq_hi, mix_rate_);
        st.out_hp.set_highpass(fx.o_freq_lo, mix_rate_);
        st.out_lp.set_lowpass(fx.o_freq_hi, mix_rate_);
    }
}

void SubmixChain::process_effects(float* left, float* right, int frames, int stride) {
    for (int e = 0; e < params_.effect_count; ++e) {
        const RadioFxParams& fx = params_.effects[e];
        RadioFxState& st = states_[e];
        // Soft clip whose small-signal gain is 1; fudge 0 (the pma-voice default) leaves the signal as is.
        const bool distort = fx.fudge > 0.0f;
        const float drive = 1.0f + fx.fudge;
        const float mix = std::clamp(fx.rm_mix, 0.0f, 1.0f);
        const double step = kTwoPi * static_cast<double>(fx.rm_mod_freq) / mix_rate_;
        float* ch[2] = {left, right};
        double phase = st.phase;
        for (int i = 0; i < frames; ++i) {
            const float ring = (1.0f - mix) + mix * static_cast<float>(std::cos(phase));
            phase += step;
            for (int c = 0; c < 2; ++c) {
                float& s = ch[c][i * stride];
                float x = st.in_lp.process(st.in_hp.process(s, c), c);
                if (distort)
                    x = std::tanh(x * drive) / drive;
                x *= ring;
                s = st.out_lp.process(st.out_hp.process(x, c), c);
            }
        }
        st.phase = std::fmod(phase, kTwoPi);
    }
}

void SubmixChain::apply_gain(float* left, float* right, int frames, int stride) {
    const float gl = params_.gain_left;
    const float gr = params_.gain_right;
    if (frames <= 0)
        return;
    const float inv = 1.0f / static_cast<float>(frames);
    for (int i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i + 1) * inv;
        left[i * stride] *= prev_gain_left_ + (gl - prev_gain_left_) * t;
        right[i * stride] *= prev_gain_right_ + (gr - prev_gain_right_) * t;
    }
    prev_gain_left_ = gl;
    prev_gain_right_ = gr;
}

} // namespace resonance
