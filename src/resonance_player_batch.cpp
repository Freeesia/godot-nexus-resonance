// Fyvem-Change: batch-source-update. The caller drives batch-driven players once per frame.

#include "resonance_player.h"
#include "resonance_server.h"

#include <godot_cpp/classes/engine.hpp>

using namespace godot;

void ResonancePlayer::set_batch_driven(bool p_enable) {
    batch_driven_ = p_enable;
    if (p_enable) {
        if (is_inside_tree())
            batch_pose_ = get_global_transform();
        set_process(false);
        set_physics_process(false);
        return;
    }
    Engine* eng = Engine::get_singleton();
    set_process(player_config.is_valid() && !(eng && eng->is_editor_hint()));
    if (is_inside_tree())
        call_deferred("_apply_process_mode_for_tracer");
}

void ResonancePlayer::internal_batch_tick(const Transform3D& p_pose, double p_delta) {
    batch_pose_ = p_pose;
    batch_tick_active_ = true;
    batch_playing_ = AudioStreamPlayer3D::is_playing();
    _process(p_delta);
    batch_playing_ = AudioStreamPlayer3D::is_playing();
    _physics_process(p_delta);
    batch_tick_active_ = false;
}

Transform3D ResonancePlayer::_source_transform() const {
    return batch_driven_ ? batch_pose_ : get_global_transform();
}

Vector3 ResonancePlayer::_source_position() const {
    return batch_driven_ ? batch_pose_.origin : get_global_position();
}

void ResonanceServer::update_batch(const Transform3D& listener, const TypedArray<Node>& players, const PackedFloat32Array& poses,
                                   double delta) {
    ERR_FAIL_COND_MSG(poses.size() != players.size() * 12, "update_batch: poses needs 12 floats per player.");
    listener_batch_driven_ = true;
    update_listener(listener.origin, -listener.basis.get_column(2), listener.basis.get_column(1));
    set_listener_valid(true);
    const float* p = poses.ptr();
    for (int64_t i = 0; i < players.size(); ++i, p += 12) {
        ResonancePlayer* player = Object::cast_to<ResonancePlayer>(players[i]);
        if (!player || !player->is_batch_driven())
            continue;
        const Basis basis(Vector3(p[0], p[1], p[2]), Vector3(p[3], p[4], p[5]), Vector3(p[6], p[7], p[8]));
        player->internal_batch_tick(Transform3D(basis, Vector3(p[9], p[10], p[11])), delta);
    }
}
