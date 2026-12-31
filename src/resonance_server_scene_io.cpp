#include "resonance_constants.h"
#include "resonance_dynamic_transform_queue_policy.h"
#include "resonance_geometry.h"
#include "resonance_geometry_asset.h"
#include "resonance_log.h"
#include "resonance_scene_manager.h"
#include "resonance_server.h"
#include "resonance_utils.h"
#include <algorithm>
#include <chrono>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/main_loop.hpp>
#include <godot_cpp/classes/node.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/viewport.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/variant/char_string.hpp>
#include <godot_cpp/variant/utility_functions.hpp>
#include <unordered_set>

using namespace godot;

namespace {

void refresh_geometry_recursive(Node* node) {
    if (!node)
        return;
    if (ResonanceGeometry* geom = Object::cast_to<ResonanceGeometry>(node))
        geom->refresh_geometry();
    for (int i = 0; i < node->get_child_count(); ++i)
        refresh_geometry_recursive(node->get_child(i));
}

} // namespace

void ResonanceServer::notify_geometry_changed_assume_locked(int triangle_delta) {
    if (!_ctx())
        return;
    if (triangle_delta == 0)
        return;
    const int after = global_triangle_count.fetch_add(triangle_delta, std::memory_order_release) + triangle_delta;
    const int before = after - triangle_delta;
    scene_dirty.store(true, std::memory_order_release);
    // Arm the gate only when the scene goes from empty to non-empty, not on every add or remove.
    if (resonance::spatial_audio_geometry_notify_should_arm_gate(before, after))
        arm_spatial_audio_output_gate();
}

void ResonanceServer::notify_geometry_changed(int triangle_delta) {
    if (!_ctx())
        return;
    notify_geometry_changed_assume_locked(triangle_delta);
    _wake_phonon_worker_for_lifecycle();
}

void ResonanceServer::mark_scene_commit_pending_assume_locked() {
    if (!_ctx())
        return;
    scene_dirty.store(true, std::memory_order_release);
}

void ResonanceServer::mark_scene_commit_pending() {
    if (!_ctx())
        return;
    scene_dirty.store(true, std::memory_order_release);
}

void ResonanceServer::save_scene_data(String filename) {
    if (_scene_type() == IPL_SCENETYPE_CUSTOM) {
        UtilityFunctions::push_warning(
            "Nexus Resonance: save_scene_data is not supported when scene_type is Custom (no Phonon mesh data).");
        return;
    }
    std::lock_guard<std::mutex> lock(simulation_mutex);
    scene_manager_.save_scene_data(_ctx(), scene, filename);
}

void ResonanceServer::save_scene_obj(String file_base_name) {
    std::lock_guard<std::mutex> lock(simulation_mutex);
    if (!scene) {
        UtilityFunctions::push_warning("Nexus Resonance: No scene to export (save_scene_obj).");
        return;
    }
    String abs_path = file_base_name;
    if (file_base_name.begins_with("res://") || file_base_name.begins_with("user://")) {
        ProjectSettings* ps = ProjectSettings::get_singleton();
        if (ps)
            abs_path = ps->globalize_path(file_base_name);
    }
    // Steam Audio uses the path verbatim and adds no extension.
    if (!abs_path.ends_with(".obj")) {
        abs_path = abs_path + ".obj";
    }
    Error write_err = ResonanceSceneManager::save_phonon_scene_obj_atomic(scene, abs_path);
    if (write_err != OK)
        UtilityFunctions::push_warning("Nexus Resonance: save_scene_obj failed (error " + String::num_int64(write_err) + ").");
    Engine* eng = Engine::get_singleton();
    if (eng && eng->is_editor_hint()) {
        UtilityFunctions::print_rich("[color=cyan]Nexus Resonance:[/color] Scene exported to OBJ (base: " + file_base_name + ").");
    }
}

void ResonanceServer::load_scene_data(String filename) {
    if (!_ctx() || !simulator)
        return;
    if (_scene_type() == IPL_SCENETYPE_CUSTOM) {
        UtilityFunctions::push_warning(
            "Nexus Resonance: load_scene_data is not supported when scene_type is Custom (Godot Physics).");
        return;
    }
    bool loaded = false;
    {
        std::lock_guard<std::mutex> lock(simulation_mutex);
        // Drop the instanced packs before the scene is released, or their handles point into a freed scene.
        _clear_static_packs_assume_locked();
        loaded = scene_manager_.load_scene_data(_ctx(), &scene, simulator, _tracer_type_for_mesh_operations(), _embree(), _radeon(), filename,
                                                &global_triangle_count);
    }
    if (loaded)
        call_deferred("_deferred_refresh_all_geometry_after_scene_load");
}

void ResonanceServer::refresh_all_geometry_from_scene_tree() {
    Engine* eng = Engine::get_singleton();
    if (!eng)
        return;
    MainLoop* ml = eng->get_main_loop();
    SceneTree* tree = Object::cast_to<SceneTree>(ml);
    if (!tree)
        return;
    Window* win = tree->get_root();
    if (!win)
        return;
    Node* root = static_cast<Node*>(static_cast<Viewport*>(win));
    refresh_geometry_recursive(root);
}

void ResonanceServer::_deferred_refresh_all_geometry_after_scene_load() {
    refresh_all_geometry_from_scene_tree();
    arm_spatial_audio_output_gate();
}

Ref<ResonanceGeometryAsset> ResonanceServer::export_static_scene_to_geometry_asset(Node* scene_root) {
    return scene_manager_.export_static_scene_to_geometry_asset(scene_root, _ctx());
}

Error ResonanceServer::export_static_scene_to_asset(Node* scene_root, const String& p_path) {
    return scene_manager_.export_static_scene_to_asset(scene_root, p_path, _ctx());
}

Error ResonanceServer::export_static_scene_to_obj(Node* scene_root, const String& file_base_name) {
    return scene_manager_.export_static_scene_to_obj(scene_root, file_base_name, _ctx());
}

StaticSceneHashFn ResonanceServer::_static_scene_hash_fn() {
    return [](const PackedByteArray& pba) { return _hash_probe_data(pba); };
}

int64_t ResonanceServer::get_static_scene_hash(Node* scene_root) {
    return scene_manager_.get_static_scene_hash(scene_root, _static_scene_hash_fn());
}

Dictionary ResonanceServer::build_static_scene_export(Node* scene_root, int64_t skip_if_hash) {
    const StaticSceneExport result = scene_manager_.build_static_scene_export(scene_root, _ctx(), _static_scene_hash_fn(), skip_if_hash);
    Dictionary out;
    out["hash"] = result.hash;
    out["asset"] = result.asset;
    return out;
}

Error ResonanceServer::save_geometry_asset(const Ref<ResonanceGeometryAsset>& p_asset, const String& p_path) {
    return ResonanceSceneManager::save_geometry_asset_atomic(p_asset, p_path);
}

int64_t ResonanceServer::get_geometry_asset_hash(const Ref<ResonanceGeometryAsset>& p_asset) const {
    if (!p_asset.is_valid() || !p_asset->is_valid())
        return 0;
    PackedByteArray data = p_asset->get_mesh_data();
    return static_cast<int64_t>(_hash_probe_data(data));
}
uint64_t ResonanceServer::_hash_probe_data(const PackedByteArray& pba) {
    return _hash_probe_data(pba.ptr(), static_cast<size_t>(pba.size()));
}

uint64_t ResonanceServer::_hash_probe_data(const uint8_t* ptr, size_t size) {
    return resonance::fnv1a_hash(ptr, size);
}

void ResonanceServer::enqueue_dynamic_instanced_mesh_transform(uint64_t scene_mesh, const IPLMatrix4x4& transform) {
    if (!scene_mesh || !_ctx())
        return;
    const auto t0 = std::chrono::steady_clock::now();
    DynamicInstancedTransformEntry entry{};
    entry.transform = transform;
    entry.force_apply = false;
    {
        std::lock_guard<std::mutex> qlock(dynamic_instanced_transform_queue_mutex_);
        const auto it = dynamic_instanced_transform_queue_.find(scene_mesh);
        if (it != dynamic_instanced_transform_queue_.end())
            entry.force_apply = resonance::dynamic_instanced_transform_force_apply_merge(it->second.force_apply,
                                                                                         entry.force_apply);
        dynamic_instanced_transform_queue_[scene_mesh] = entry;
    }
    const auto t1 = std::chrono::steady_clock::now();
    const uint64_t us = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
    instrumentation_main_us_last_dynamic_transform_enqueue_.store(us, std::memory_order_relaxed);
    instrumentation_main_us_dynamic_transform_enqueue_.fetch_add(us, std::memory_order_relaxed);
    instrumentation_dynamic_transform_enqueue_events_.fetch_add(1, std::memory_order_relaxed);
}

void ResonanceServer::flush_dynamic_instanced_mesh_transform(uint64_t scene_mesh, const IPLMatrix4x4& transform) {
    if (!scene_mesh || !_ctx())
        return;
    DynamicInstancedTransformEntry entry{};
    entry.transform = transform;
    entry.force_apply = true;
    {
        std::lock_guard<std::mutex> qlock(dynamic_instanced_transform_queue_mutex_);
        const auto it = dynamic_instanced_transform_queue_.find(scene_mesh);
        if (it != dynamic_instanced_transform_queue_.end())
            entry.force_apply = resonance::dynamic_instanced_transform_force_apply_merge(it->second.force_apply,
                                                                                         entry.force_apply);
        dynamic_instanced_transform_queue_[scene_mesh] = entry;
    }
    mark_scene_commit_pending();
    _wake_phonon_worker_for_lifecycle();
}

uint64_t ResonanceServer::queue_scene_mesh_create(SceneMeshSource&& source, uint64_t replaced) {
    SceneMeshChange change;
    change.kind = SceneMeshChangeKind::Create;
    change.replaced_id = replaced;
    change.source = std::move(source);
    int triangle_delta = change.source.triangle_count;
    {
        std::lock_guard<std::mutex> qlock(scene_mesh_queue_mutex_);
        change.id = ++last_scene_mesh_id_;
        triangle_delta -= _take_scene_mesh_triangles_assume_queue_locked(replaced);
        scene_mesh_triangles_[change.id] = change.source.triangle_count;
    }
    const uint64_t id = change.id;
    _queue_scene_mesh_change(std::move(change));
    notify_geometry_changed(triangle_delta);
    return id;
}

void ResonanceServer::queue_scene_mesh_remove(uint64_t scene_mesh) {
    int triangles = 0;
    {
        std::lock_guard<std::mutex> qlock(scene_mesh_queue_mutex_);
        triangles = _take_scene_mesh_triangles_assume_queue_locked(scene_mesh);
    }
    SceneMeshChange change;
    change.kind = SceneMeshChangeKind::Remove;
    change.id = scene_mesh;
    _queue_scene_mesh_change(std::move(change));
    notify_geometry_changed(-triangles);
}

void ResonanceServer::queue_scene_mesh_material(uint64_t scene_mesh, const IPLMaterial& material) {
    {
        // Steam Audio ignores a material set on a static mesh before its first commit.
        std::lock_guard<std::mutex> qlock(scene_mesh_queue_mutex_);
        const auto it = _find_queued_scene_mesh_create_assume_queue_locked(scene_mesh);
        if (it != scene_mesh_queue_.end() && !it->source.sub_scene) {
            it->source.material = material;
            return;
        }
    }
    SceneMeshChange change;
    change.kind = SceneMeshChangeKind::SetMaterial;
    change.id = scene_mesh;
    change.material = material;
    _queue_scene_mesh_change(std::move(change));
}

void ResonanceServer::remove_scene_mesh_now(uint64_t scene_mesh) {
    std::lock_guard<std::mutex> lock(simulation_mutex);
    apply_queued_scene_mesh_changes_assume_locked();
    _remove_scene_mesh_assume_locked(scene_mesh);
    _release_removed_scene_meshes_assume_locked(removed_scene_meshes_.size());
    int triangles = 0;
    {
        std::lock_guard<std::mutex> qlock(scene_mesh_queue_mutex_);
        triangles = _take_scene_mesh_triangles_assume_queue_locked(scene_mesh);
    }
    notify_geometry_changed_assume_locked(-triangles);
}

void ResonanceServer::_queue_scene_mesh_change(SceneMeshChange&& change) {
    {
        std::lock_guard<std::mutex> qlock(scene_mesh_queue_mutex_);
        scene_mesh_queue_.push_back(std::move(change));
    }
    scene_dirty.store(true, std::memory_order_release);
    _wake_phonon_worker_for_lifecycle();
}

bool ResonanceServer::_has_pending_scene_mesh_changes() {
    std::lock_guard<std::mutex> qlock(scene_mesh_queue_mutex_);
    return !scene_mesh_queue_.empty();
}

bool ResonanceServer::_is_scene_mesh_create_pending(uint64_t id) {
    std::lock_guard<std::mutex> qlock(scene_mesh_queue_mutex_);
    return _find_queued_scene_mesh_create_assume_queue_locked(id) != scene_mesh_queue_.end();
}

std::vector<ResonanceServer::SceneMeshChange>::iterator ResonanceServer::_find_queued_scene_mesh_create_assume_queue_locked(uint64_t id) {
    return std::find_if(scene_mesh_queue_.begin(), scene_mesh_queue_.end(), [id](const SceneMeshChange& change) {
        return change.kind == SceneMeshChangeKind::Create && change.id == id;
    });
}

int ResonanceServer::_take_scene_mesh_triangles_assume_queue_locked(uint64_t id) {
    const auto it = scene_mesh_triangles_.find(id);
    if (it == scene_mesh_triangles_.end())
        return 0;
    const int triangles = it->second;
    scene_mesh_triangles_.erase(it);
    return triangles;
}

void ResonanceServer::apply_queued_scene_mesh_changes_assume_locked() {
    std::vector<SceneMeshChange> changes;
    {
        std::lock_guard<std::mutex> qlock(scene_mesh_queue_mutex_);
        changes.swap(scene_mesh_queue_);
    }
    const size_t removed_earlier = removed_scene_meshes_.size();
    for (SceneMeshChange& change : changes) {
        switch (change.kind) {
        case SceneMeshChangeKind::Create:
            _apply_scene_mesh_create_assume_locked(change);
            break;
        case SceneMeshChangeKind::Remove:
            _remove_scene_mesh_assume_locked(change.id);
            break;
        case SceneMeshChangeKind::SetMaterial:
            _apply_scene_mesh_material_assume_locked(change.id, change.material);
            break;
        }
        scene_dirty.store(true, std::memory_order_release);
    }
    _release_removed_scene_meshes_assume_locked(removed_earlier);
}

void ResonanceServer::_apply_scene_mesh_create_assume_locked(SceneMeshChange& change) {
    SceneMesh created;
    if (!_create_scene_mesh_assume_locked(change.source, created)) {
        _keep_replaced_scene_mesh_assume_locked(change.id, change.replaced_id);
        // A material set while the new static mesh was queued went into its source.
        if (!change.source.sub_scene)
            _apply_scene_mesh_material_assume_locked(change.id, change.source.material);
        _release_sub_scene(change.source.mesh_in_sub, change.source.sub_scene);
        return;
    }
    _remove_scene_mesh_assume_locked(change.replaced_id);
    scene_meshes_[change.id] = created;
}

bool ResonanceServer::_create_scene_mesh_assume_locked(SceneMeshSource& source, SceneMesh& out) {
    if (!scene)
        return false;
    out.triangle_count = source.triangle_count;
    if (source.sub_scene) {
        IPLInstancedMeshSettings settings{};
        settings.subScene = source.sub_scene;
        settings.transform = source.transform;
        if (iplInstancedMeshCreate(scene, &settings, &out.instanced_mesh) != IPL_STATUS_SUCCESS) {
            ResonanceLog::error("ResonanceServer: iplInstancedMeshCreate failed (dynamic geometry).");
            return false;
        }
        iplInstancedMeshAdd(out.instanced_mesh, scene);
        out.sub_scene = source.sub_scene;
        out.static_mesh = source.mesh_in_sub;
        return true;
    }
    IPLStaticMeshSettings settings{};
    settings.numVertices = static_cast<IPLint32>(source.vertices.size());
    settings.numTriangles = static_cast<IPLint32>(source.triangles.size());
    settings.numMaterials = 1;
    settings.vertices = source.vertices.data();
    settings.triangles = source.triangles.data();
    settings.materials = &source.material;
    settings.materialIndices = source.material_indices.data();
    if (iplStaticMeshCreate(scene, &settings, &out.static_mesh) != IPL_STATUS_SUCCESS) {
        ResonanceLog::error("ResonanceServer: iplStaticMeshCreate failed (static geometry).");
        return false;
    }
    iplStaticMeshAdd(out.static_mesh, scene);
    return true;
}

// The geometry already uses the new id and its triangle count, so move the old mesh there and correct the count.
void ResonanceServer::_keep_replaced_scene_mesh_assume_locked(uint64_t id, uint64_t replaced_id) {
    int kept_triangles = 0;
    auto node = scene_meshes_.extract(replaced_id);
    if (!node.empty()) {
        kept_triangles = node.mapped().triangle_count;
        node.key() = id;
        scene_meshes_.insert(std::move(node));
    }
    int triangle_delta = 0;
    {
        std::lock_guard<std::mutex> qlock(scene_mesh_queue_mutex_);
        const auto it = scene_mesh_triangles_.find(id);
        if (it != scene_mesh_triangles_.end()) {
            triangle_delta = kept_triangles - it->second;
            it->second = kept_triangles;
        }
    }
    notify_geometry_changed_assume_locked(triangle_delta);
}

void ResonanceServer::_remove_scene_mesh_assume_locked(uint64_t id) {
    const auto it = scene_meshes_.find(id);
    if (it == scene_meshes_.end())
        return;
    if (it->second.instanced_mesh)
        iplInstancedMeshRemove(it->second.instanced_mesh, scene);
    else
        iplStaticMeshRemove(it->second.static_mesh, scene);
    removed_scene_meshes_.push_back(it->second);
    scene_meshes_.erase(it);
}

void ResonanceServer::_release_removed_scene_meshes_assume_locked(size_t count) {
    bool has_sub_scene = false;
    for (size_t i = 0; i < count; i++) {
        SceneMesh& mesh = removed_scene_meshes_[i];
        if (mesh.instanced_mesh) {
            iplInstancedMeshRelease(&mesh.instanced_mesh);
            has_sub_scene = true;
        } else {
            iplStaticMeshRelease(&mesh.static_mesh);
        }
    }
    // The parent scene must commit the removal before the sub-scenes go away.
    if (has_sub_scene)
        iplSceneCommit(scene);
    for (size_t i = 0; i < count; i++)
        _release_sub_scene(removed_scene_meshes_[i].static_mesh, removed_scene_meshes_[i].sub_scene);
    removed_scene_meshes_.erase(removed_scene_meshes_.begin(), removed_scene_meshes_.begin() + count);
}

void ResonanceServer::_release_sub_scene(IPLStaticMesh& mesh_in_sub, IPLScene& sub_scene) {
    if (!sub_scene)
        return;
    iplStaticMeshRemove(mesh_in_sub, sub_scene);
    iplStaticMeshRelease(&mesh_in_sub);
    // Steam Audio 4.8.1 leaks an Embree mesh destroyed with its scene. The commit destroys it while the scene is alive.
    iplSceneCommit(sub_scene);
    iplSceneRelease(&sub_scene);
}

void ResonanceServer::_apply_scene_mesh_material_assume_locked(uint64_t id, const IPLMaterial& material) {
    constexpr IPLint32 kMaterialIndex = 0;
    const auto it = scene_meshes_.find(id);
    if (it == scene_meshes_.end())
        return;
    IPLMaterial applied = material;
    IPLScene sub_scene = it->second.sub_scene;
    iplStaticMeshSetMaterial(it->second.static_mesh, sub_scene ? sub_scene : scene, &applied, kMaterialIndex);
    if (sub_scene)
        iplSceneCommit(sub_scene);
}

void ResonanceServer::_clear_scene_meshes_assume_locked() {
    std::vector<SceneMeshChange> changes;
    {
        std::lock_guard<std::mutex> qlock(scene_mesh_queue_mutex_);
        changes.swap(scene_mesh_queue_);
        scene_mesh_triangles_.clear();
    }
    for (SceneMeshChange& change : changes)
        _release_sub_scene(change.source.mesh_in_sub, change.source.sub_scene);
    while (!scene_meshes_.empty())
        _remove_scene_mesh_assume_locked(scene_meshes_.begin()->first);
    _release_removed_scene_meshes_assume_locked(removed_scene_meshes_.size());
    if (scene)
        iplSceneCommit(scene);
}

// Transforms that are not due under dynamic_scene_commit_min_interval_ go back into the queue.
bool ResonanceServer::_apply_queued_dynamic_instanced_mesh_transforms_assume_locked() {
    if (!_ctx() || !scene)
        return false;

    std::unordered_map<uint64_t, DynamicInstancedTransformEntry> local;
    {
        std::lock_guard<std::mutex> qlock(dynamic_instanced_transform_queue_mutex_);
        local.swap(dynamic_instanced_transform_queue_);
    }

    if (local.empty())
        return false;

    bool any_force = false;
    for (const auto& kv : local) {
        if (kv.second.force_apply) {
            any_force = true;
            break;
        }
    }

    const bool static_wants_commit = scene_dirty.load(std::memory_order_acquire);
    const auto now = std::chrono::steady_clock::now();
    bool apply_now = any_force || static_wants_commit || dynamic_scene_commit_min_interval_ <= 0.0f;
    if (!apply_now) {
        const float dt_sec = std::chrono::duration<float>(now - last_dynamic_scene_commit_time_).count();
        apply_now = (dt_sec >= dynamic_scene_commit_min_interval_);
    }

    if (!apply_now) {
        std::lock_guard<std::mutex> qlock(dynamic_instanced_transform_queue_mutex_);
        for (auto& kv : local) {
            const auto it = dynamic_instanced_transform_queue_.find(kv.first);
            DynamicInstancedTransformEntry merged = kv.second;
            if (it != dynamic_instanced_transform_queue_.end()) {
                merged.force_apply = resonance::dynamic_instanced_transform_force_apply_merge(
                    kv.second.force_apply, it->second.force_apply);
                merged.transform = it->second.transform;
            }
            dynamic_instanced_transform_queue_[kv.first] = merged;
        }
        return false;
    }

    for (const auto& kv : local) {
        const auto it = scene_meshes_.find(kv.first);
        if (it != scene_meshes_.end()) {
            if (it->second.instanced_mesh)
                iplInstancedMeshUpdateTransform(it->second.instanced_mesh, scene, kv.second.transform);
        } else if (_is_scene_mesh_create_pending(kv.first)) {
            // Queued after this tick took the scene mesh queue. try_emplace keeps a newer transform.
            std::lock_guard<std::mutex> qlock(dynamic_instanced_transform_queue_mutex_);
            dynamic_instanced_transform_queue_.try_emplace(kv.first, kv.second);
        }
    }
    last_dynamic_scene_commit_time_ = now;
    mark_scene_commit_pending_assume_locked();
    return true;
}

void ResonanceServer::set_physics_world(const Ref<World3D>& world) {
    godot_physics_bridge_.set_world(world);
    if (world.is_valid() && !godot_physics_bridge_.has_material_map())
        godot_physics_bridge_.refresh_material_map();
}

void ResonanceServer::refresh_physics_materials() {
    godot_physics_bridge_.refresh_material_map();
}

void ResonanceServer::_rebuild_and_apply_physics_ray_excludes_unlocked() {
    std::unordered_set<int64_t> seen;
    TypedArray<RID> merged;
    auto append = [&seen, &merged](RID r) {
        if (!r.is_valid())
            return;
        const int64_t id = r.get_id();
        if (!seen.insert(id).second)
            return;
        merged.append(r);
    };
    const int nu = physics_ray_exclude_rids_user_.size();
    for (int i = 0; i < nu; ++i)
        append(physics_ray_exclude_rids_user_[i]);
    const int nl = listener_physics_ray_exclude_rids_.size();
    for (int i = 0; i < nl; ++i)
        append(listener_physics_ray_exclude_rids_[i]);
    for (const RID& r : physics_ray_auto_exclude_active_)
        append(r);
    godot_physics_bridge_.set_exclude_rids(merged);
}

void ResonanceServer::_clear_physics_ray_excludes_state() {
    std::lock_guard<std::mutex> lock(physics_ray_excludes_mutex_);
    physics_ray_exclude_rids_user_.clear();
    listener_physics_ray_exclude_rids_.clear();
    physics_ray_auto_exclude_refcount_.clear();
    physics_ray_auto_exclude_active_.clear();
    godot_physics_bridge_.set_exclude_rids(TypedArray<RID>());
}

void ResonanceServer::set_physics_ray_exclude_rids(const TypedArray<RID>& exclude) {
    std::lock_guard<std::mutex> lock(physics_ray_excludes_mutex_);
    physics_ray_exclude_rids_user_ = exclude;
    _rebuild_and_apply_physics_ray_excludes_unlocked();
}

void ResonanceServer::set_listener_physics_ray_exclude_rids(const TypedArray<RID>& rids) {
    std::lock_guard<std::mutex> lock(physics_ray_excludes_mutex_);
    listener_physics_ray_exclude_rids_ = rids;
    _rebuild_and_apply_physics_ray_excludes_unlocked();
}

void ResonanceServer::register_physics_ray_auto_exclude_rid(RID rid) {
    if (!rid.is_valid())
        return;
    std::lock_guard<std::mutex> lock(physics_ray_excludes_mutex_);
    const int64_t id = rid.get_id();
    int& c = physics_ray_auto_exclude_refcount_[id];
    if (c == 0)
        physics_ray_auto_exclude_active_.push_back(rid);
    c++;
    _rebuild_and_apply_physics_ray_excludes_unlocked();
}

void ResonanceServer::unregister_physics_ray_auto_exclude_rid(RID rid) {
    if (!rid.is_valid())
        return;
    std::lock_guard<std::mutex> lock(physics_ray_excludes_mutex_);
    const int64_t id = rid.get_id();
    auto it = physics_ray_auto_exclude_refcount_.find(id);
    if (it == physics_ray_auto_exclude_refcount_.end() || it->second <= 0)
        return;
    it->second--;
    if (it->second == 0) {
        physics_ray_auto_exclude_refcount_.erase(it);
        auto vit = std::find_if(physics_ray_auto_exclude_active_.begin(), physics_ray_auto_exclude_active_.end(),
                                [id](const RID& r) { return r.get_id() == id; });
        if (vit != physics_ray_auto_exclude_active_.end())
            physics_ray_auto_exclude_active_.erase(vit);
    }
    _rebuild_and_apply_physics_ray_excludes_unlocked();
}
