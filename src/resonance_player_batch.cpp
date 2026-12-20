// Fyvem-Change: batch-source-update. The caller drives batch-driven players once per frame.
// internal_batch_tick does the work of _process for the node, but asks the engine for the playing state and the stream
// playback only after a play_stream or while no voice is registered, copies the voice list once, takes the volume from the caller instead of volume_db and
// max_db, and sends the source update only when it differs from the last one sent.

#include "resonance_constants.h"
#include "resonance_player.h"
#include "resonance_server.h"
#include "resonance_soft_stop_watchdog_policy.h"

#include <godot_cpp/classes/engine.hpp>

#include <algorithm>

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
           a.simulation_active == b.simulation_active;
}

} // namespace

void ResonancePlayer::set_batch_driven(bool p_enable) {
    batch_driven_ = p_enable;
    batch_update_sent_ = false;
    batch_playing_known_ = false;
    batch_source_handle_ = -1;
    batch_bound_voices_.clear();
    if (p_enable) {
        if (is_inside_tree())
            batch_pose_ = get_global_transform();
        set_process(false);
        set_physics_process(false);
        return;
    }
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
    for (ResonanceStreamPlayback* pb : batch_voices_) {
        if (pb)
            pb->resolve_stale_steam_context_on_main();
    }

    if (batch_playing_ && _batch_finish_or_drain(srv, p_delta)) {
        batch_playing_ = false;
        playing_for_audio_.store(false, std::memory_order_release);
    } else if (!batch_playing_) {
        _sync_source_simulation_activity(srv);
    } else {
        _invalidate_source_handle_if_stale(srv);
        if (source_handle < 0 && srv->is_initialized())
            _try_ensure_source_and_sync(srv, true);
        if (source_handle >= 0) {
            _ensure_config_valid();
            if (source_handle != batch_source_handle_ || batch_voices_ != batch_bound_voices_) {
                _ensure_voice_sources(srv);
                _setup_attenuation(srv);
                batch_source_handle_ = source_handle;
                batch_bound_voices_ = batch_voices_;
                batch_update_sent_ = false;
            }
            _batch_send_source_update(srv);
            _sync_playback_simulation_frame(p_delta, srv, false);
        }
    }
    batch_tick_active_ = false;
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
void ResonancePlayer::_batch_send_source_update(ResonanceServer* srv) {
    if (batch_bound_voices_.empty())
        return;
    const ResonanceServer::SourceUpdateParams params = _build_source_update_params(srv, _resolve_pathing_probe_batch());
    if (batch_update_sent_ && same_source_update(params, batch_last_update_))
        return;
    if (srv->uses_batch_source_updates())
        srv->enqueue_source_update(source_handle, params);
    else if (!srv->try_update_source(source_handle, params))
        return;
    source_simulation_active_pushed_ = params.simulation_active;
    batch_last_update_ = params;
    batch_update_sent_ = true;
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
