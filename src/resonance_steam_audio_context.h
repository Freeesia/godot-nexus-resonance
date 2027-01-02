#ifndef RESONANCE_STEAM_AUDIO_CONTEXT_H
#define RESONANCE_STEAM_AUDIO_CONTEXT_H

#include "resonance_constants.h"
#include "resonance_sofa_asset.h"
#include <atomic>
#include <phonon.h>

namespace godot {

struct ResonanceSteamAudioContextConfig {
    int sample_rate = 48000;
    int frame_size = resonance::kGodotDefaultFrameSize;
    int ambisonic_order = 1;
    float max_reverb_duration = 2.0f;
    int reflection_type = resonance::kReflectionConvolution;
    int scene_type = 0;         // 0=Default, 1=Embree, 2=Radeon, 3=Custom (Godot Physics)
    int opencl_device_type = 0; // 0=GPU, 1=CPU, 2=Any
    int opencl_device_index = 0;
    bool context_validation = false;
    int context_simd_level = -1;
    float hrtf_volume_db = 0.0f;
    /// 0=None, 1=RMS - embedded default HRTF only.
    int hrtf_normalization_type = 0;
    int max_simulation_sources = resonance::kMaxSimulationSources;
    Ref<ResonanceSOFAAsset> hrtf_sofa_asset;
};

/// Owns the Steam Audio context, its devices (Embree, OpenCL, Radeon Rays, TAN) and the HRTF.
/// A failed init() can leave handles allocated: call shutdown() before retrying.
class ResonanceSteamAudioContext {
  public:
    ResonanceSteamAudioContext() = default;
    ~ResonanceSteamAudioContext();

    ResonanceSteamAudioContext(const ResonanceSteamAudioContext&) = delete;
    ResonanceSteamAudioContext& operator=(const ResonanceSteamAudioContext&) = delete;
    ResonanceSteamAudioContext(ResonanceSteamAudioContext&&) = delete;
    ResonanceSteamAudioContext& operator=(ResonanceSteamAudioContext&&) = delete;

    /// May change config.reflection_type (TAN fallback) and sets config.scene_type to the tracer actually used.
    bool init(ResonanceSteamAudioContextConfig& config);

    void shutdown();

    IPLContext get_context() const { return context_; }
    IPLEmbreeDevice get_embree_device() const { return embree_device_; }
    IPLOpenCLDevice get_opencl_device() const { return opencl_device_; }
    IPLRadeonRaysDevice get_radeon_rays_device() const { return radeon_rays_device_; }
    IPLTrueAudioNextDevice get_tan_device() const { return tan_device_; }
    /// Despite const, the first call after init swaps in the HRTF that init wrote to hrtf_[1]. Creating the effects of a
    /// voice makes that call before the voice is mixed, so the threads that mix only read.
    IPLHRTF get_hrtf() const;
    /// Fyvem-Change: parallel-mix-safe. An IPLHRTF keeps the scratch of its direction lookup inside, so two binaural
    /// effects must not run on it at once. A loan yields until the HRTF is free, as each effect holds it only for one block.
    class HrtfLoan {
      public:
        explicit HrtfLoan(const ResonanceSteamAudioContext& context);
        ~HrtfLoan() { busy_.store(false, std::memory_order_release); }
        HrtfLoan(const HrtfLoan&) = delete;
        HrtfLoan& operator=(const HrtfLoan&) = delete;
        HrtfLoan(HrtfLoan&&) = delete;
        HrtfLoan& operator=(HrtfLoan&&) = delete;

        IPLHRTF get() const { return hrtf_; }

      private:
        std::atomic<bool>& busy_;
        IPLHRTF hrtf_ = nullptr;
    };
    IPLSceneType get_scene_type() const { return scene_type_; }

  private:
    IPLContext context_ = nullptr;
    IPLEmbreeDevice embree_device_ = nullptr;
    IPLOpenCLDeviceList opencl_device_list_ = nullptr;
    IPLOpenCLDevice opencl_device_ = nullptr;
    IPLRadeonRaysDevice radeon_rays_device_ = nullptr;
    IPLTrueAudioNextDevice tan_device_ = nullptr;
    mutable IPLHRTF hrtf_[2] = {nullptr, nullptr};
    mutable std::atomic<bool> new_hrtf_written_{false};
    mutable std::atomic<bool> hrtf_busy_{false}; // Fyvem-Change: parallel-mix-safe.
    IPLSceneType scene_type_ = IPL_SCENETYPE_DEFAULT;
};

// iplContextCreate resets Steam Audio's process-wide SIMD level, IPP dispatch and log callback, so a second
// context would switch them under the live one. Release the result with iplContextRelease.
IPLContext acquire_export_context(IPLContext live_context);

} // namespace godot

#endif // RESONANCE_STEAM_AUDIO_CONTEXT_H
