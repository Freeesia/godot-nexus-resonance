// Fyvem-Change: batch-source-update. The caller drives batch-driven players once per frame.
// internal_batch_tick does the work of _process for the node, but asks the engine for the playing state and the stream
// playback only after a play_stream or while no voice is registered, copies the voice list once, takes the volume from the caller instead of volume_db and
// max_db, and sends the source update only when it differs from the last one sent.

#include "resonance_constants.h"
#include "resonance_playback_lod_policy.h"
#include "resonance_player.h"
#include "resonance_server.h"
#include "resonance_soft_stop_watchdog_policy.h"
#include "resonance_source_update_policy.h"

#include <godot_cpp/classes/engine.hpp>

#include <algorithm>
#include <cmath>

using namespace godot;

namespace {

bool same_source_update(const ResonanceServer::SourceUpdateParams& a, const ResonanceServer::SourceUpdateParams& b) {
    return a.position == b.position && a.radius == b.radius && a.source_forward == b.source_forward && a.source_up == b.source_up &&
           a.directivity_weight == b.directivity_weight && a.directivity_power == b.directivity_power &&
           a.air_absorption_enabled == b.air_absorption_enabled && a.use_sim_distance_attenuation == b.use_sim_distance_attenuation &&
           a.min_distance == b.min_distance && a.distance_attenuation == b.distance_attenuation && a.attenuation_mode == b.attenuation_mode &&
           a.use_distance_curve_for_reflections == b.use_distance_curve_for_reflections &&
           a.path_validation_enabled == b.path_validation_enabled && a.find_alternate_paths == b.find_alternate_paths &&
           a.occlusion_samples == b.occlusion_samples && a.num_transmission_rays == b.num_transmission_rays &&
           a.baked_data_variation == b.baked_data_variation && a.baked_endpoint_center == b.baked_endpoint_center &&
           a.baked_endpoint_radius == b.baked_endpoint_radius && a.pathing_probe_batch_handle == b.pathing_probe_batch_handle &&
           a.reflections_enabled_override == b.reflections_enabled_override && a.pathing_enabled_override == b.pathing_enabled_override &&
           a.occlusion_type_override == b.occlusion_type_override && a.simulation_occlusion_enabled == b.simulation_occlusion_enabled &&
           a.simulation_transmission_enabled == b.simulation_transmission_enabled && a.direct_mix_level == b.direct_mix_level &&
           a.reflections_mix_level == b.reflections_mix_level && a.pathing_mix_level == b.pathing_mix_level &&
           a.simulation_active == b.simulation_active && a.play_serial == b.play_serial;
}

} // namespace

void ResonancePlayer::set_batch_driven(bool p_enable) {
    ERR_FAIL_COND_MSG(batch_driven_ && !p_enable && source_handle >= 0,
                      "ResonancePlayer.set_batch_driven: the source of a batch-driven player has no reflections.");
    batch_driven_ = p_enable;
    batch_update_sent_ = false;
    batch_playing_known_ = false;
    batch_source_handle_ = -1;
    batch_bound_voices_.clear();
    batch_internal_stopped_ = false;
    if (p_enable) {
        if (is_inside_tree())
            batch_pose_ = get_global_transform();
        set_process(false);
        set_physics_process(false);
        // Steam Audio spatializes the output. With these the volume Godot computes for the playback stays constant, so the
        // batch tick can stop the internal physics processing once the playback has started.
        set_panning_strength(0.0f);
        set_area_mask(0);
        set_doppler_tracking(DOPPLER_TRACKING_DISABLED);
        // AudioServer runs a high-shelf filter on every 3D playback, even at unity gain, and skips it only at a gain of 0. A
        // cone of 0 degrees with this attenuation gives 0. The gain is not used for anything else.
        set_emission_angle_enabled(true);
        set_emission_angle(0.0f);
        set_emission_angle_filter_attenuation_db(-1000.0f);
        return;
    }
    if (AudioStreamPlayer3D::is_playing())
        set_physics_process_internal(true);
    Engine* eng = Engine::get_singleton();
    set_process(player_config.is_valid() && !(eng && eng->is_editor_hint()));
    _refresh_effective_volume_cache();
    if (is_inside_tree())
        call_deferred("_apply_process_mode_for_tracer");
}

Transform3D ResonancePlayer::_source_transform() const {
    return batch_driven_ ? batch_pose_ : get_global_transform();
}

Vector3 ResonancePlayer::_source_position() const {
    return batch_driven_ ? batch_pose_.origin : get_global_position();
}

void ResonancePlayer::internal_batch_tick(ResonanceServer* srv, const Transform3D& p_pose, float p_volume_linear, double p_delta) {
    batch_pose_ = p_pose;
    batch_gain_volume_ = 0.0f;
    batch_roof_path_.ease_to(batch_roof_target_, p_delta);
    cached_effective_volume_linear_.store(std::max(p_volume_linear, 0.0f), std::memory_order_relaxed);
    if (!player_config.is_valid()) {
        playing_for_audio_.store(AudioStreamPlayer3D::is_playing(), std::memory_order_release);
        return;
    }

    _drain_voice_source_reclaims();
    internal_copy_internal_playbacks(batch_voices_);
    // Only play() and the stops in this file change the playing state while voices are registered. A stop with no voice
    // to soft-stop leaves the list empty, so the engine is asked again then.
    const bool replayed = play_serial_ != batch_play_serial_;
    if (replayed)
        batch_internal_stopped_ = batch_plays_without_source_ = false;
    if (replayed || batch_voices_.empty() || !batch_playing_known_) {
        batch_playing_ = AudioStreamPlayer3D::is_playing();
        batch_playing_known_ = true;
    }
    playing_for_audio_.store(batch_playing_, std::memory_order_release);
    batch_tick_active_ = true;
    // A replay's playback registers only on the next physics tick; until then it is the newest stream playback.
    if (replayed || batch_voices_.empty()) {
        ResonanceStreamPlayback* newest = _get_resonance_playback();
        if (!newest || std::find(batch_voices_.begin(), batch_voices_.end(), newest) != batch_voices_.end())
            batch_play_serial_ = play_serial_;
        else
            batch_voices_.push_back(newest);
    }
    // A voice registers in its _start, which the internal physics processing calls. After that the processing would only
    // recompute the constant volume each mix; the finish and the tail are handled below.
    if (!batch_internal_stopped_ && batch_play_serial_ == play_serial_ && !batch_voices_.empty()) {
        set_physics_process_internal(false);
        batch_internal_stopped_ = true;
    }
    // The voice settings are published every tick, before the spatial output is ready and between LOD updates too.
    for (ResonanceStreamPlayback* pb : batch_voices_) {
        if (!pb)
            continue;
        pb->resolve_stale_steam_context_on_main();
        if (pb->submix_published_ != batch_submix_.serial) {
            pb->submix_slot_.publish(batch_submix_);
            pb->submix_published_ = batch_submix_.serial;
        }
        pb->publish_bands(batch_bands_);
    }

    if (batch_playing_ && _batch_finish_or_drain(srv, p_delta)) {
        batch_playing_ = false;
        playing_for_audio_.store(false, std::memory_order_release);
    } else if (!batch_playing_) {
        _batch_release_pathing(srv);
        // A voice stays listed until its playback is destroyed, so nothing mixes this player when the list is empty.
        if (batch_voices_.empty() && shared_reflection_state_.load(std::memory_order_acquire) != SharedReflectionState::kNone)
            _batch_release_reflection(srv);
        if (batch_reflection_handle_.load(std::memory_order_relaxed) >= 0)
            _batch_send_reflection_update(srv, _build_source_update_params(srv, -1));
        _sync_source_simulation_activity(srv);
    } else {
        // Only a server reinit makes a bound handle stale; a new handle or voice is checked once.
        const uint32_t epoch = srv->get_source_lifecycle_epoch();
        if (batch_checked_epoch_ != epoch || source_handle != batch_source_handle_ || batch_voices_ != batch_bound_voices_) {
            _invalidate_source_handle_if_stale(srv);
            batch_checked_epoch_ = epoch;
        }
        if (source_handle < 0 && srv->is_initialized())
            _try_ensure_source_and_sync(srv, true);
        if (source_handle >= 0) {
            _ensure_config_valid();
            if (batch_source_reflections_ >= 0)
                config_cache_.reflections_enabled = batch_source_reflections_;
            _batch_ease_transmission(srv, p_delta);
            batch_gain_volume_ = cached_effective_volume_linear_.load(std::memory_order_relaxed);
            if (source_handle != batch_source_handle_ || batch_voices_ != batch_bound_voices_) {
                _ensure_voice_sources(srv);
                _setup_attenuation(srv);
                _batch_copy_attenuation(srv, batch_reflection_handle_.load(std::memory_order_relaxed));
                batch_source_handle_ = source_handle;
                batch_bound_voices_ = batch_voices_;
                batch_update_sent_ = false;
            }
            const ResonanceServer::SourceUpdateParams params = _build_source_update_params(srv, _resolve_pathing_probe_batch());
            _batch_send_source_update(srv, params);
            _batch_sync_pathing(srv, params, p_delta);
            _batch_sync_reflection(srv, params);
            _batch_sync_playback(srv, p_delta);
            // A source that came late has no result yet.
            if (batch_plays_without_source_)
                _batch_play_without_source(srv);
        } else if (srv->is_initialized()) {
            _batch_play_without_source(srv);
        }
    }
    batch_tick_active_ = false;
}

// Fyvem-Change: pathing-blend. At max_simulation_sources a voice gets no source, and without parameters it stays silent.
// Parameters without a source make it play its input as it is; the node volume carries the distance attenuation.
void ResonancePlayer::_batch_play_without_source(ResonanceServer* srv) {
    batch_plays_without_source_ = true;
    _ensure_config_valid();
    Vector3 listener_pos;
    IPLCoordinateSpace3 listener_orient;
    _compute_listener_data(srv, listener_pos, listener_orient);
    float attenuation;
    _compute_attenuation(batch_pose_.origin.distance_to(listener_pos), srv->get_source_occlusion_data(-1), attenuation);
    const float volume = cached_effective_volume_linear_.load(std::memory_order_relaxed);
    cached_effective_volume_linear_.store(volume * attenuation, std::memory_order_relaxed);
    PlaybackParameters params;
    params.enable_reverb = false;
    for (ResonanceStreamPlayback* pb : batch_voices_) {
        if (pb)
            pb->update_parameters(params);
    }
}

// The finished and tail-drain handling of _process. Returns true when it stopped the node.
bool ResonancePlayer::_batch_finish_or_drain(ResonanceServer* srv, double p_delta) {
    bool any_dry_playing = false;
    bool any_soft_stopped = false;
    bool all_tail_drained = !batch_voices_.empty();
    uint64_t total_mix_calls = 0;
    for (ResonanceStreamPlayback* pb : batch_voices_) {
        if (!pb) {
            all_tail_drained = false;
            continue;
        }
        if (!pb->has_started() || pb->is_base_playing())
            any_dry_playing = true;
        if (pb->stop_requested_.load(std::memory_order_acquire))
            any_soft_stopped = true;
        if (!pb->is_tail_drain_complete())
            all_tail_drained = false;
        total_mix_calls += pb->get_mix_call_count();
    }

    const bool dry_done_natural = !batch_voices_.empty() && !any_dry_playing && !any_soft_stopped;
    if (dry_done_natural && !dry_finished_emitted_) {
        dry_finished_emitted_ = true;
        // Deferred because a `finished` handler may call play_stream() while this tick is still running.
        if (!dry_finished_deferred_queued_) {
            dry_finished_deferred_queued_ = true;
            dry_finished_deferred_serial_ = play_serial_;
            call_deferred("_nexus_deferred_emit_finished");
        }
    }

    bool stop = all_tail_drained && (dry_finished_emitted_ || any_soft_stopped);
    if (!stop && any_soft_stopped && soft_stop_elapsed_sec_ >= 0.0) {
        soft_stop_elapsed_sec_ += p_delta;
        if (total_mix_calls == soft_stop_last_mix_calls_)
            soft_stop_mix_stall_sec_ += p_delta;
        else {
            soft_stop_mix_stall_sec_ = 0.0;
            soft_stop_last_mix_calls_ = total_mix_calls;
        }
        const float max_rev = srv ? srv->get_realtime_simulation_duration() : resonance::kDefaultReverbDurationSec;
        stop = resonance::soft_stop_watchdog_should_force_stop(max_rev, soft_stop_elapsed_sec_, soft_stop_mix_stall_sec_);
    }
    if (!stop)
        return false;
    soft_stop_elapsed_sec_ = -1.0;
    soft_stop_mix_stall_sec_ = 0.0;
    soft_stop_last_mix_calls_ = 0;
    AudioStreamPlayer3D::stop();
    return true;
}

// _apply_update_source without the voice-list copies. _ensure_voice_sources binds every voice to source_handle.
void ResonancePlayer::_batch_send_source_update(ResonanceServer* srv, const ResonanceServer::SourceUpdateParams& p_params) {
    if (batch_bound_voices_.empty() || (batch_update_sent_ && same_source_update(p_params, batch_last_update_)))
        return;
    if (srv->uses_batch_source_updates())
        srv->enqueue_source_update(source_handle, p_params);
    else if (!srv->try_update_source(source_handle, p_params))
        return;
    source_simulation_active_pushed_ = p_params.simulation_active;
    batch_last_update_ = p_params;
    batch_update_sent_ = true;
}

// The direct gain terms of _batch_apply_playback_params, without its LOD gate and smoothing. Before the first occlusion
// result the source counts as unoccluded (the occlusion cache default).
float ResonancePlayer::internal_get_batch_direct_gain(ResonanceServer* srv) {
    if (batch_gain_volume_ == 0.0f)
        return 0.0f;
    Vector3 listener_pos;
    IPLCoordinateSpace3 listener_orient;
    _compute_listener_data(srv, listener_pos, listener_orient);
    const OcclusionData occ_data = srv->get_source_occlusion_data(source_handle);
    float attenuation;
    const float dist = batch_pose_.origin.distance_to(listener_pos);
    _compute_attenuation(dist, occ_data, attenuation);
    const ConfigCache& c = config_cache_;
    float occ = (c.occlusion_input == 1) ? CLAMP(c.occlusion_value, 0.0f, 1.0f) : occ_data.occlusion;
    if (c.occlusion_input == 0 && !c.simulation_occlusion_enabled)
        occ = 1.0f;
    float tx_mid = (c.transmission_input == 1) ? CLAMP(c.transmission_mid, 0.0f, 1.0f) : occ_data.transmission[1];
    if (c.transmission_input == 0 && !c.simulation_transmission_enabled)
        tx_mid = 1.0f;
    float tx_low = 0.0f;
    float tx_high = 0.0f;
    _apply_eased_transmission(tx_low, tx_mid, tx_high);
    _apply_roof_path(srv, attenuation, occ_data, tx_low, tx_mid, tx_high);
    return batch_gain_volume_ * attenuation * (occ + (1.0f - occ) * tx_mid);
}

bool ResonancePlayer::_batch_wants_reflections() const {
    return batch_source_reflections_ >= 0 ? batch_source_reflections_ != 0 : config_cache_.reflections_enabled != 0;
}

// Only a player that reflects, or whose tail still sounds, keeps a reflection effect. Fyvem-Change: reflection-memory.
void ResonancePlayer::_batch_sync_reflection(ResonanceServer* srv, const ResonanceServer::SourceUpdateParams& p_params) {
    if (!_batch_wants_reflections()) {
        batch_reflections_audible_ = false;
        if (shared_reflection_state_.load(std::memory_order_acquire) == SharedReflectionState::kDrained)
            _batch_release_reflection(srv);
        _batch_send_reflection_update(srv, p_params);
        return;
    }
    ensure_shared_reflection_on_main(srv);
    int32_t handle = batch_reflection_handle_.load(std::memory_order_relaxed);
    if (handle < 0 && _shared_reflection_live()) {
        handle = srv->create_source_handle(batch_pose_.origin, 0.0f, String(), 0);
        _batch_copy_attenuation(srv, handle);
        batch_reflection_sent_.handle = -1;
        batch_reflection_handle_.store(handle, std::memory_order_release);
    }
    _batch_send_reflection_update(srv, p_params);
    IPLReflectionEffectParams ignored{};
    batch_reflections_audible_ = handle >= 0 && (batch_reflections_audible_ || !_batch_voice_has_processed() ||
                                                 srv->fetch_reverb_params(handle, ignored));
    if (!batch_reflections_audible_)
        return;
    for (ResonanceStreamPlayback* pb : batch_bound_voices_) {
        if (pb)
            pb->ensure_late_send_on_main(srv);
    }
}

bool ResonancePlayer::_batch_voice_has_processed() const {
    for (const ResonanceStreamPlayback* pb : batch_bound_voices_) {
        if (pb && pb->instrumentation_blocks_processed.load(std::memory_order_relaxed) > 0)
            return true;
    }
    return false;
}

// The mix no longer uses the effect or the source: the state is Drained, or no voice is left.
void ResonancePlayer::_batch_release_reflection(ResonanceServer* srv) {
    const int32_t handle = batch_reflection_handle_.load(std::memory_order_relaxed);
    _release_shared_reflection_effect();
    srv->destroy_source_handle(handle);
    for (ResonanceStreamPlayback* pb : batch_voices_) {
        if (pb)
            pb->release_late_send();
    }
}

// Per-source convolution reflections end at the IR length and the shared listener reverb carries the rest. The voice
// holds the delay only while this is true. Fyvem-Change: source-reflection-late-send, voice-buffers.
bool ResonancePlayer::_batch_late_reverb_send(const ResonanceServer* srv) const {
    return batch_source_reflections_ == 1 && batch_reflections_audible_ &&
           srv->get_source_reflection_type() == resonance::kReflectionConvolution;
}

// A reflections-only source: no pathing, occlusion or transmission. Fyvem-Change: reflection-source.
void ResonancePlayer::_batch_send_reflection_update(ResonanceServer* srv, ResonanceServer::SourceUpdateParams p_params) {
    const int32_t handle = batch_reflection_handle_.load(std::memory_order_relaxed);
    if (handle < 0)
        return;
    p_params.pathing_probe_batch_handle = -1;
    p_params.reflections_enabled_override = _batch_wants_reflections() ? 1 : 0;
    p_params.pathing_enabled_override = 0;
    p_params.simulation_occlusion_enabled = false;
    p_params.simulation_transmission_enabled = false;
    _batch_send_update(srv, handle, p_params, batch_reflection_sent_);
}

// The extra sources use the distance model of source_handle (_setup_attenuation).
void ResonancePlayer::_batch_copy_attenuation(ResonanceServer* srv, int32_t p_handle) {
    const AttenuationSetupCache& a = attenuation_setup_cache_;
    if (p_handle < 0 || !a.valid)
        return;
    PackedFloat32Array curve;
    curve.resize(a.num_curve_samples);
    for (int i = 0; i < a.num_curve_samples; i++)
        curve[i] = a.curve_samples[i];
    srv->set_source_attenuation_callback_data(p_handle, a.mode, a.min_distance, a.max_distance, curve);
}

// Fyvem-Change: direct-pass-interval. An unchanged update would still make the worker run a direct pass.
void ResonancePlayer::_batch_send_update(ResonanceServer* srv, int32_t p_handle, const ResonanceServer::SourceUpdateParams& p_params,
                                         SentUpdate& r_sent) {
    if (r_sent.handle == p_handle && same_source_update(p_params, r_sent.params))
        return;
    if (srv->uses_batch_source_updates())
        srv->enqueue_source_update(p_handle, p_params);
    else if (!srv->try_update_source(p_handle, p_params))
        return;
    r_sent.handle = p_handle;
    r_sent.params = p_params;
}

// Copy of ResonancePlayer::_sync_playback_simulation_frame with show_debug_hud false (upstream v1.2.0, 8e5a75c). The caller
// has synced the config and the voices. A player excluded from debug skips the debug overlay data.
void ResonancePlayer::_batch_sync_playback(ResonanceServer* srv, double p_delta) {
    if (!srv->is_simulating())
        return;
    if (_reverb_send_wanted(srv) != reverb_send_active_)
        _sync_reverb_send_child(srv);
    const bool coeff_smooth_active = (config_cache_.playback_coeff_smoothing_time > 0.0f) &&
                                     ((config_cache_.occlusion_input == 0) || (config_cache_.transmission_input == 0));
    const bool lod_gate_open = _playback_lod_should_apply_playback_params(p_delta, false, batch_pose_.origin);
    const bool virtual_state_changed = _update_voice_virtual_state(srv, p_delta);
    const bool apply_playback =
        resonance::playback_should_apply_full_params(lod_gate_open, coeff_smooth_active, virtual_state_changed);

    const bool debug = !exclude_from_debug_;
    ResonanceDebugData dbg_data;
    if (apply_playback)
        _batch_apply_playback_params(srv, debug ? &dbg_data : nullptr, p_delta);
    else if (resonance::playback_lod_should_push_coeff_refresh(false))
        _apply_playback_coeff_refresh_from_simulation(srv, p_delta);
    else if (debug)
        dbg_data = debug_overlay_last_data_;
    if (!debug)
        return;

    _apply_debug_hud_overlay_hints(dbg_data, !apply_playback);
    _enrich_debug_overlay_signal_levels(dbg_data, srv, false, false);
    if (apply_playback) {
        debug_overlay_last_data_ = dbg_data;
        debug_overlay_has_last_data_ = true;
    }
    _sync_player_debug_drawer(p_delta, srv, dbg_data, false);
}

// Copy of ResonancePlayer::_apply_playback_params_from_simulation and _broadcast_update_parameters (upstream v1.2.0,
// 8e5a75c). The calculation is the same. It sends to batch_bound_voices_ instead of copying the voice list, asks the engine
// for the viewport only for perspective correction, and leaves the voice binding to the batch tick.
void ResonancePlayer::_batch_apply_playback_params(ResonanceServer* srv, ResonanceDebugData* opt_debug_out, double delta_seconds) {
    if (!srv->is_source_spatial_output_ready(source_handle))
        return;

    const ConfigCache& c = config_cache_;
    Vector3 listener_pos;
    IPLCoordinateSpace3 listener_orient;
    _compute_listener_data(srv, listener_pos, listener_orient);

    const Vector3 source_pos = batch_pose_.origin;
    OcclusionData occ_data = srv->get_source_occlusion_data(source_handle);
    float dist = source_pos.distance_to(listener_pos);
    float attenuation;
    _compute_attenuation(dist, occ_data, attenuation);

    Vector3 air_abs;
    if (c.air_absorption_enabled && c.air_absorption_input == 1) {
        air_abs.x = CLAMP(c.air_absorption_low, 0.0f, 1.0f);
        air_abs.y = CLAMP(c.air_absorption_mid, 0.0f, 1.0f);
        air_abs.z = CLAMP(c.air_absorption_high, 0.0f, 1.0f);
    } else {
        air_abs = Vector3(occ_data.air_absorption[0], occ_data.air_absorption[1], occ_data.air_absorption[2]);
    }
    float occ_val = 0.0f;
    float tx_low = 0.0f;
    float tx_mid = 0.0f;
    float tx_high = 0.0f;
    float directivity_val = 0.0f;
    _resolve_playback_occ_tx_directivity(occ_data, delta_seconds, true, occ_val, tx_low, tx_mid, tx_high, directivity_val);
    _apply_eased_transmission(tx_low, tx_mid, tx_high);
    _apply_roof_path(srv, attenuation, occ_data, tx_low, tx_mid, tx_high);

    IPLReflectionEffectParams ignored_params{};
    const int32_t reflection_source = _reflection_source_handle();
    bool has_reverb = srv->peek_reverb_params_likely_available(reflection_source);
    if (!has_reverb)
        has_reverb = srv->fetch_reverb_params(reflection_source, ignored_params);

    const bool direct_enabled = resonance::playback_enable_direct(srv->is_output_direct_enabled());
    const bool reverb_enabled = _playback_wet_enabled(srv);

    const bool apply_perspective =
        (c.perspective_override == 1) || (c.perspective_override == -1 && srv->is_perspective_correction_enabled());
    Vector3 effective_source_pos = source_pos;
    if (apply_perspective) {
        const float perspective_factor_val =
            (c.perspective_override == 1)
                ? CLAMP(c.perspective_factor, resonance::kPlayerPerspectiveFactorMin, resonance::kPlayerPerspectiveFactorMax)
                : srv->get_perspective_correction_factor();
        effective_source_pos = _apply_perspective_correction(listener_pos, get_viewport(), true, perspective_factor_val);
    }

    PlaybackParameters new_params =
        _build_playback_params(listener_pos, listener_orient, attenuation, dist, effective_source_pos, occ_val, tx_low, tx_mid,
                               tx_high, directivity_val, air_abs, has_reverb, direct_enabled, reverb_enabled);
    new_params.virtualized = voice_virtual_state_.virtualized;
    new_params.late_reverb_send = _batch_late_reverb_send(srv);
    // Per-source hybrid reflections carry their own tail, so the source leaves the shared listener reverb.
    if (batch_source_reflections_ == 1 && batch_reflections_audible_ && !new_params.late_reverb_send)
        new_params.reverb_send = false;

    for (ResonanceStreamPlayback* pb : batch_bound_voices_) {
        if (!pb)
            continue;
        PlaybackParameters voice = new_params;
        if (new_params.source_handle >= 0) {
            const int32_t owned = pb->get_voice_source_handle();
            if (owned >= 0) {
                voice.source_handle = owned;
            } else {
                voice.source_handle = -1;
                voice.has_valid_reverb = false;
            }
        }
        pb->update_parameters(voice);
    }
    batch_plays_without_source_ = false;
    last_pushed_playback_params_ = new_params;
    last_pushed_playback_params_valid_ = true;

    if (opt_debug_out) {
        opt_debug_out->source_pos = source_pos;
        opt_debug_out->listener_pos = listener_pos;
        opt_debug_out->occlusion = occ_val;
        opt_debug_out->transmission[0] = tx_low;
        opt_debug_out->transmission[1] = tx_mid;
        opt_debug_out->transmission[2] = tx_high;
        opt_debug_out->hit0_transmission[0] = occ_data.hit0_transmission[0];
        opt_debug_out->hit0_transmission[1] = occ_data.hit0_transmission[1];
        opt_debug_out->hit0_transmission[2] = occ_data.hit0_transmission[2];
        opt_debug_out->hit0_valid = occ_data.hit0_valid;
        opt_debug_out->num_transmission_rays = occ_data.num_transmission_rays;
        opt_debug_out->attenuation = attenuation;
        opt_debug_out->distance = dist;
        opt_debug_out->air_absorption = air_abs;
        opt_debug_out->directivity_val = directivity_val;
        opt_debug_out->air_abs_enabled = c.air_absorption_enabled;
        opt_debug_out->directivity_enabled = c.directivity_enabled;
    }
}

ResonancePlayer::BatchSlot::~BatchSlot() {
    if (index < 0)
        return;
    if (ResonanceServer* srv = ResonanceServer::get_singleton())
        srv->internal_release_batch_slot(index, owner);
}

void ResonanceServer::internal_release_batch_slot(int32_t index, const ResonancePlayer* player) {
    if (index < static_cast<int32_t>(batch_players_.size()) && batch_players_[static_cast<size_t>(index)] == player)
        batch_players_[static_cast<size_t>(index)] = nullptr;
}

void ResonanceServer::set_batch_players(const TypedArray<Node>& players) {
    for (ResonancePlayer* player : batch_players_) {
        if (player)
            player->internal_set_batch_slot(-1);
    }
    batch_players_.assign(static_cast<size_t>(players.size()), nullptr);
    for (int64_t i = 0; i < players.size(); ++i) {
        ResonancePlayer* player = Object::cast_to<ResonancePlayer>(players[i]);
        ERR_CONTINUE_MSG(!player, "set_batch_players: each entry must be a ResonancePlayer.");
        const int32_t listed = player->internal_get_batch_slot();
        ERR_CONTINUE_MSG(listed >= 0 && listed < i && batch_players_[static_cast<size_t>(listed)] == player,
                         "set_batch_players: a player is listed twice.");
        player->internal_set_batch_slot(static_cast<int32_t>(i));
        batch_players_[static_cast<size_t>(i)] = player;
    }
}

void ResonanceServer::update_batch(const Transform3D& listener, const PackedFloat32Array& sources, double delta) {
    ERR_FAIL_COND_MSG(static_cast<size_t>(sources.size()) != batch_players_.size() * 13,
                      "update_batch: sources needs 13 floats per set_batch_players slot.");
    listener_batch_driven_ = true;
    update_listener(listener.origin, -listener.basis.get_column(2), listener.basis.get_column(1));
    set_listener_valid(true);
    const float* p = sources.ptr();
    for (size_t i = 0; i < batch_players_.size(); ++i, p += 13) {
        ResonancePlayer* player = batch_players_[i];
        if (!player || !player->is_batch_driven())
            continue;
        const Basis basis(Vector3(p[0], p[1], p[2]), Vector3(p[3], p[4], p[5]), Vector3(p[6], p[7], p[8]));
        player->internal_batch_tick(this, Transform3D(basis, Vector3(p[9], p[10], p[11])), p[12], delta);
    }
}

void ResonancePlayer::set_submix(const PackedFloat32Array& p_effects, float p_gain_left, float p_gain_right) {
    ERR_FAIL_COND_MSG(!batch_driven_, "ResonancePlayer.set_submix: the player must be batch_driven.");
    ERR_FAIL_COND_MSG(!batch_submix_.set(p_effects, p_gain_left, p_gain_right),
                      "ResonancePlayer.set_submix: effects must be up to 8 groups of 7 floats, all values finite.");
}

void ResonanceStreamPlayback::publish_bands(const resonance::BandGains& p_bands) {
    if (band_published_ != p_bands.serial) {
        band_slot_.publish(p_bands);
        band_published_ = p_bands.serial;
    }
}

void ResonanceStreamPlayback::_sync_submix() {
    if (submix_slot_.consume())
        submix_chain_.configure(submix_slot_.front(), static_cast<float>(current_sample_rate));
}

void ResonanceServer::update_batch_bands(const PackedFloat32Array& direct_db) {
    ERR_FAIL_COND_MSG(static_cast<size_t>(direct_db.size()) != batch_players_.size() * resonance::kEqBands,
                      "update_batch_bands: direct_db needs 8 floats per set_batch_players slot.");
    const float* p = direct_db.ptr();
    for (size_t i = 0; i < batch_players_.size(); ++i, p += resonance::kEqBands) {
        ResonancePlayer* player = batch_players_[i];
        if (player && player->is_batch_driven())
            player->internal_set_direct_bands(p, static_cast<float>(get_sample_rate()));
    }
}

void ResonancePlayer::internal_set_direct_bands(const float* p_decibels, float p_mix_rate) {
    // Changes under 0.05 dB are not heard; skipping them keeps still speakers from costing a solve each update.
    bool moved = false;
    for (int i = 0; i < resonance::kEqBands; ++i)
        moved |= std::abs(p_decibels[i] - batch_direct_target_[i]) >= 0.05f;
    if (!moved)
        return;
    std::copy_n(p_decibels, resonance::kEqBands, batch_direct_target_.begin());
    resonance::solve_band_filters(batch_direct_target_, p_mix_rate, batch_bands_.direct);
    ++batch_bands_.serial;
}

void ResonancePlayer::set_indirect_bands(const PackedFloat32Array& p_decibels) {
    ERR_FAIL_COND_MSG(!batch_driven_, "ResonancePlayer.set_indirect_bands: the player must be batch_driven.");
    ERR_FAIL_COND_MSG(p_decibels.size() != resonance::kEqBands, "ResonancePlayer.set_indirect_bands: needs 8 floats.");
    const ResonanceServer* srv = ResonanceServer::get_singleton();
    ERR_FAIL_NULL(srv);
    resonance::BandDecibels target{};
    std::copy_n(p_decibels.ptr(), resonance::kEqBands, target.begin());
    batch_bands_.indirect = {};
    resonance::solve_band_filters(target, static_cast<float>(srv->get_sample_rate()), batch_bands_.indirect);
    ++batch_bands_.serial;
}

void ResonancePlayer::set_source_reflections(bool p_enabled) {
    ERR_FAIL_COND_MSG(!batch_driven_, "ResonancePlayer.set_source_reflections: the player must be batch_driven.");
    batch_source_reflections_ = p_enabled ? 1 : 0;
}

void ResonancePlayer::set_pathing_probe_batch(int32_t p_handle) {
    ERR_FAIL_COND_MSG(!batch_driven_, "ResonancePlayer.set_pathing_probe_batch: the player must be batch_driven.");
    batch_pathing_probe_batch_ = p_handle < 0 ? -1 : p_handle;
    // Before the first update of the source there is nothing to fade from. Fyvem-Change: pathing-batch-select.
    if (source_handle < 0)
        batch_pathing_batch_ = batch_pathing_probe_batch_;
}

void ResonancePlayer::set_roof_path(const Vector3& p_gains, float p_length) {
    ERR_FAIL_COND_MSG(!batch_driven_, "ResonancePlayer.set_roof_path: the player must be batch_driven.");
    ERR_FAIL_COND_MSG(!p_gains.is_finite() || !std::isfinite(p_length), "ResonancePlayer.set_roof_path: the values must be finite.");
    batch_roof_target_ = { { p_gains.x, p_gains.y, p_gains.z }, p_length };
    if (batch_roof_path_.length < 0.0f || !AudioStreamPlayer3D::is_playing())
        batch_roof_path_ = batch_roof_target_;
}

void ResonancePlayer::_batch_ease_transmission(ResonanceServer* srv, double p_delta) {
    const OcclusionData occ_data = srv->get_source_occlusion_data(source_handle);
    batch_transmission_ = batch_transmission_ease_.step(
        { occ_data.transmission[0], occ_data.transmission[1], occ_data.transmission[2] }, occ_data.occlusion, occ_data.place, p_delta);
}

void ResonancePlayer::_apply_eased_transmission(float& r_low, float& r_mid, float& r_high) const {
    if (!batch_driven_ || config_cache_.transmission_input != 0 || !config_cache_.simulation_transmission_enabled)
        return;
    r_low = batch_transmission_[0];
    r_mid = batch_transmission_[1];
    r_high = batch_transmission_[2];
}

// What the voices play now: the fades of the pathing run on the audio thread. A voice without a block yet starts with the
// fetched paths.
std::array<float, 3> ResonancePlayer::_played_pathing_gains(ResonanceServer* srv) const {
    std::array<float, 3> gains{};
    for (const ResonanceStreamPlayback* pb : batch_bound_voices_) {
        if (!pb)
            continue;
        if (pb->pathing_played_gains_[0].load(std::memory_order_relaxed) < 0.0f) {
            FetchedPathingParams fetched{};
            return srv->fetch_pathing_params(source_handle, fetched) ? resonance::pathing_band_gains(fetched.params) : gains;
        }
        for (size_t b = 0; b < gains.size(); b++)
            gains[b] = std::max(gains[b], pb->pathing_played_gains_[b].load(std::memory_order_relaxed));
    }
    return gains;
}

void ResonancePlayer::_apply_roof_path(ResonanceServer* srv, float p_attenuation, const OcclusionData& p_occ_data, float& r_low,
                                       float& r_mid, float& r_high) {
    if (batch_roof_path_.length < 0.0f)
        return;
    const std::array<float, 3> pathing = _played_pathing_gains(srv);
    float at_length;
    _compute_attenuation(batch_roof_path_.length, p_occ_data, at_length);
    r_low = resonance::roof_path_transmission(r_low, batch_roof_path_.gains[0], at_length, p_attenuation, pathing[0]);
    r_mid = resonance::roof_path_transmission(r_mid, batch_roof_path_.gains[1], at_length, p_attenuation, pathing[1]);
    r_high = resonance::roof_path_transmission(r_high, batch_roof_path_.gains[2], at_length, p_attenuation, pathing[2]);
}

void ResonanceServer::set_batch_pathing_blend(int32_t next_handle, float weight) {
    ERR_FAIL_COND_MSG(!std::isfinite(weight), "set_batch_pathing_blend: the weight must be finite.");
    batch_pathing_next_ = next_handle;
    batch_pathing_weight_ = CLAMP(weight, 0.0f, 1.0f);
}

void ResonancePlayer::_batch_sync_pathing(ResonanceServer* srv, const ResonanceServer::SourceUpdateParams& p_params, double p_delta) {
    PathingSources& p = batch_pathing_;
    // A server reinit drops every source; the new source_handle takes the requested batch without a fade.
    const uint32_t epoch = srv->get_source_lifecycle_epoch();
    if (batch_pathing_epoch_ != epoch) {
        p = PathingSources{};
        batch_pathing_batch_ = batch_pathing_probe_batch_;
        batch_pathing_epoch_ = epoch;
        batch_pathing_sent_[0].handle = batch_pathing_sent_[1].handle = -1;
    }
    const resonance::PathingBlend blend{ batch_pathing_probe_batch_, srv->get_batch_pathing_next(), srv->get_batch_pathing_weight() };
    const int32_t beside = blend.beside(batch_pathing_batch_);
    if (p.incoming < 0 && beside != batch_pathing_batch_) {
        if (!srv->is_pathing_enabled()) {
            if (_is_own_source(p.handle))
                batch_pathing_batch_ = batch_pathing_probe_batch_;
        } else {
            const bool own = !_is_own_source(p.handle);
            p.incoming = own ? source_handle : srv->create_source_handle_without_reflections(batch_pose_.origin, 0.0f, String(), 1);
            if (p.incoming >= 0) {
                batch_pathing_incoming_batch_ = beside;
                batch_pathing_incoming_ready_ = false;
                batch_pathing_sent_[1].handle = -1;
                p.weight = 0.0f;
                if (!own)
                    _batch_copy_attenuation(srv, p.incoming);
            }
        }
    }
    if (!_is_own_source(p.handle))
        _batch_send_pathing_update(srv, p_params, p.handle, batch_pathing_batch_);
    if (p.incoming >= 0) {
        if (!_is_own_source(p.incoming))
            _batch_send_pathing_update(srv, p_params, p.incoming, batch_pathing_incoming_batch_);
        FetchedPathingParams fetched{};
        const float target = blend.incoming_weight(batch_pathing_batch_, batch_pathing_incoming_batch_, p.weight);
        if (p.weight == 0.0f && target == 0.0f) {
            if (!_is_own_source(p.incoming))
                srv->destroy_source_handle(p.incoming);
            p.incoming = -1;
        } else if (!batch_pathing_incoming_ready_) {
            batch_pathing_incoming_ready_ = srv->fetch_pathing_params(p.incoming, fetched);
        } else if (p.weight != target) {
            p.weight = resonance::pathing_blend_step(p.weight, target, static_cast<float>(p_delta / kPathingFadeSec));
        } else if (p.weight == 1.0f) {
            // The voices had the full weight on the incoming source for a tick.
            if (!_is_own_source(p.handle))
                srv->destroy_source_handle(p.handle);
            p.handle = p.incoming;
            batch_pathing_sent_[0] = batch_pathing_sent_[1];
            batch_pathing_batch_ = batch_pathing_incoming_batch_;
            p.incoming = -1;
            p.weight = 0.0f;
        }
    }
    _batch_publish_pathing();
}

// A stopped player (tails drained) keeps no pathing-only source; on the next play source_handle carries the requested
// batch.
void ResonancePlayer::_batch_release_pathing(ResonanceServer* srv) {
    if (batch_pathing_.handle < 0 && batch_pathing_.incoming < 0)
        return;
    if (batch_pathing_epoch_ == srv->get_source_lifecycle_epoch()) {
        for (const int32_t h : {batch_pathing_.handle, batch_pathing_.incoming}) {
            if (!_is_own_source(h))
                srv->destroy_source_handle(h);
        }
    }
    batch_pathing_ = PathingSources{};
    batch_pathing_batch_ = batch_pathing_probe_batch_;
    batch_pathing_sent_[0].handle = batch_pathing_sent_[1].handle = -1;
    _batch_publish_pathing();
}

void ResonancePlayer::_batch_publish_pathing() {
    for (ResonanceStreamPlayback* pb : batch_bound_voices_) {
        if (pb && !(pb->pathing_sources_published_ == batch_pathing_)) {
            pb->pathing_sources_slot_.publish(batch_pathing_);
            pb->pathing_sources_published_ = batch_pathing_;
        }
    }
}

// A pathing-only source: no reflections, occlusion or transmission. Steam Audio still runs its plain direct pass.
void ResonancePlayer::_batch_send_pathing_update(ResonanceServer* srv, ResonanceServer::SourceUpdateParams p_params, int32_t p_handle,
                                                 int32_t p_batch) {
    p_params.pathing_probe_batch_handle = p_batch >= 0 ? p_batch : _node_pathing_probe_batch();
    p_params.pathing_enabled_override = 1;
    p_params.reflections_enabled_override = 0;
    p_params.simulation_occlusion_enabled = false;
    p_params.simulation_transmission_enabled = false;
    _batch_send_update(srv, p_handle, p_params, batch_pathing_sent_[p_handle == batch_pathing_.incoming ? 1 : 0]);
}

PackedFloat32Array ResonanceServer::get_batch_direct_gains() {
    PackedFloat32Array gains;
    gains.resize(static_cast<int64_t>(batch_players_.size()));
    float* out = gains.ptrw();
    for (size_t i = 0; i < batch_players_.size(); ++i) {
        ResonancePlayer* player = batch_players_[i];
        out[i] = player && player->is_batch_driven() ? player->internal_get_batch_direct_gain(this) : 0.0f;
    }
    return gains;
}
