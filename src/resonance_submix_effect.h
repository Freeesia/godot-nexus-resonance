#ifndef RESONANCE_SUBMIX_EFFECT_H
#define RESONANCE_SUBMIX_EFFECT_H

#include "resonance_exit_pins.h"
#include "resonance_latest_value_slot.h"
#include "resonance_submix_chain.h"
#include <godot_cpp/classes/audio_effect.hpp>
#include <godot_cpp/classes/audio_effect_instance.hpp>
#include <godot_cpp/classes/ref.hpp>

#include <atomic>
#include <mutex>

namespace godot {

class ResonanceSubmixEffect;

class ResonanceSubmixEffectInstance : public AudioEffectInstance {
    GDCLASS(ResonanceSubmixEffectInstance, AudioEffectInstance)

  private:
    Ref<ResonanceSubmixEffect> effect_;
    resonance::SubmixChain chain_;
    uint32_t serial_ = 0;
    float mix_rate_ = 48000.0f;
    resonance::ExitPinned exit_pin_{this};

  public:
    void setup(const Ref<ResonanceSubmixEffect>& effect, float mix_rate);
    virtual void _process(const void* src_buffer, AudioFrame* dst_buffer, int32_t frame_count) override;

  protected:
    static void _bind_methods() {}
};

/// Bus effect of an Audio Submix for non-spatial (terminal) audio: the RadioFX chain, then one output slot's gain.
class ResonanceSubmixEffect : public AudioEffect {
    GDCLASS(ResonanceSubmixEffect, AudioEffect)
    friend class ResonanceSubmixEffectInstance;

  private:
    std::mutex mutex_;
    resonance::SubmixParams params_{};
    std::atomic<uint32_t> serial_{0};
    resonance::ExitPinned exit_pin_{this};

    /// Audio thread. Copies the parameters when they changed since serial; never blocks.
    bool try_copy(uint32_t serial, resonance::SubmixParams& out);

  public:
    /// effects: SubmixParams::kPackedStride floats per RadioFX, in effect-slot order.
    void set_submix(const PackedFloat32Array& effects, float gain_left, float gain_right);
    virtual Ref<AudioEffectInstance> _instantiate() override;

  protected:
    static void _bind_methods();
};

} // namespace godot

#endif // RESONANCE_SUBMIX_EFFECT_H
