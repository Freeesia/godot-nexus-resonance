#include "resonance_submix_effect.h"

#include <godot_cpp/classes/audio_server.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

#include <cstring>

namespace godot {

void ResonanceSubmixEffectInstance::setup(const Ref<ResonanceSubmixEffect>& effect, float mix_rate) {
    effect_ = effect;
    mix_rate_ = mix_rate;
}

void ResonanceSubmixEffectInstance::_process(const void* src_buffer, AudioFrame* dst_buffer, int32_t frame_count) {
    resonance::SubmixParams params;
    if (effect_.is_valid() && effect_->try_copy(serial_, params)) {
        serial_ = params.serial;
        chain_.configure(params, mix_rate_);
    }
    if (src_buffer != dst_buffer)
        std::memcpy(dst_buffer, src_buffer, sizeof(AudioFrame) * frame_count);
    float* left = &dst_buffer[0].left;
    float* right = &dst_buffer[0].right;
    chain_.process_effects(left, right, frame_count, 2);
    chain_.apply_gain(left, right, frame_count, 2);
}

bool ResonanceSubmixEffect::try_copy(uint32_t serial, resonance::SubmixParams& out) {
    if (serial_.load(std::memory_order_acquire) == serial)
        return false;
    std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock())
        return false;
    out = params_;
    return true;
}

void ResonanceSubmixEffect::set_submix(const PackedFloat32Array& effects, float gain_left, float gain_right) {
    std::lock_guard lock(mutex_);
    if (!params_.set(effects, gain_left, gain_right)) {
        UtilityFunctions::push_error("ResonanceSubmixEffect.set_submix: effects must be up to ",
                                     resonance::SubmixParams::kMaxEffects, " groups of ",
                                     resonance::SubmixParams::kPackedStride, " floats, all values finite.");
        return;
    }
    serial_.store(params_.serial, std::memory_order_release);
}

Ref<AudioEffectInstance> ResonanceSubmixEffect::_instantiate() {
    Ref<ResonanceSubmixEffectInstance> instance;
    instance.instantiate();
    instance->setup(this, AudioServer::get_singleton()->get_mix_rate());
    return instance;
}

void ResonanceSubmixEffect::_bind_methods() {
    ClassDB::bind_method(D_METHOD("set_submix", "effects", "gain_left", "gain_right"),
                         &ResonanceSubmixEffect::set_submix);
}

} // namespace godot
