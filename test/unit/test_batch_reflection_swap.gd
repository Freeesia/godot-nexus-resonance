extends GutTest

## Batch-driven players take their reflections-only source and effect when they are selected and give both back once the
## tail has ended.

const Scene := preload("res://test/helpers/tail_drain_scene.gd")
const ReverbBusRoom := preload("res://test/helpers/reverb_bus_room.gd")

const PLAYERS := 64
const REFLECTING := 8
const OTHER_PROBE_BATCH := 1
const ROOM_CENTER := Vector3(0, 1.7, 0)

var _root: Node3D
var _players: Array[ResonancePlayer] = []
var _sources := PackedFloat32Array()


func after_each() -> void:
	set_process(false)
	Engine.get_singleton("ResonanceServer").set_batch_players([])
	_players.clear()
	if is_instance_valid(_root):
		_root.queue_free()
	await wait_process_frames(4)


func _process(delta: float) -> void:
	if not _players.is_empty():
		var listener := Transform3D(Basis.IDENTITY, ROOM_CENTER)
		Engine.get_singleton("ResonanceServer").update_batch(listener, _sources, delta)


func _build(count: int, pathing: bool, rays: int) -> void:
	_root = Node3D.new()
	add_child(_root)
	var config := ResonanceRuntimeConfig.new()
	config.reflection_type = Scene.REFLECTION_CONVOLUTION
	config.realtime_rays = rays
	config.realtime_simulation_duration = 0.1
	config.pathing_enabled = pathing
	config.max_simulation_sources = 256
	var runtime: Node = ClassDB.instantiate("ResonanceRuntime")
	runtime.set("runtime", config)
	_root.add_child(runtime)
	ReverbBusRoom.add_closed_room(_root, Scene.ROOM_SIZE)
	var camera := Camera3D.new()
	camera.current = true
	camera.position = ROOM_CENTER
	_root.add_child(camera)
	await wait_process_frames(6)
	var tone := ReverbBusRoom.make_looping_tone_stream()
	for i in count:
		var player_config := ResonancePlayerConfig.new()
		player_config.direct_mix_level = 0.0
		player_config.reverb_send = false
		var player := ClassDB.instantiate("ResonancePlayer") as ResonancePlayer
		player.batch_driven = true
		player.player_config = player_config
		player.set_resonance_stream(tone)
		_root.add_child(player)
		player.set_source_reflections(false)
		_players.append(player)
		var angle := TAU * i / count
		for value: float in [1, 0, 0, 0, 1, 0, 0, 0, 1, cos(angle) * 2.0, 1.5, sin(angle) * 2.0, 1]:
			_sources.append(value)
	Engine.get_singleton("ResonanceServer").set_batch_players(_players)
	for player in _players:
		player.play_stream()
	set_process(true)


func _wait_for_source_count(expected: int) -> int:
	var server := Engine.get_singleton("ResonanceServer")
	var end_ms := Time.get_ticks_msec() + 5000
	while server.get_active_source_count() != expected and Time.get_ticks_msec() < end_ms:
		await get_tree().process_frame
	return server.get_active_source_count()


func _peak_master_db(seconds: float) -> float:
	var peak := -200.0
	var end_ms := Time.get_ticks_msec() + int(seconds * 1000.0)
	while Time.get_ticks_msec() < end_ms:
		await get_tree().process_frame
		peak = maxf(peak, AudioServer.get_bus_peak_volume_left_db(0, 0))
	return peak


func test_every_selected_player_reflects_after_the_probe_batch_changes() -> void:
	_sources.clear()
	await _build(PLAYERS, true, Scene.REALTIME_RAYS)
	assert_eq(await _wait_for_source_count(PLAYERS), PLAYERS, "one source per player")
	for i in REFLECTING:
		_players[i].set_source_reflections(true)
	assert_eq(await _wait_for_source_count(PLAYERS + REFLECTING), PLAYERS + REFLECTING)

	for player in _players:
		player.set_pathing_probe_batch(OTHER_PROBE_BATCH)
	var with_pathing := PLAYERS * 2 + REFLECTING
	assert_eq(await _wait_for_source_count(with_pathing), with_pathing, "a pathing source per player")

	for i in REFLECTING:
		_players[i].set_source_reflections(false)
		_players[i + REFLECTING].set_source_reflections(true)
	# The old eight sound out first, so both groups hold a source for a while.
	await wait_seconds(1.0)
	assert_eq(await _wait_for_source_count(with_pathing), with_pathing, "the new eight reflect, the old eight gave back")
	assert_engine_error("no pathing layer", "the other batch is not loaded")


func test_reselected_player_reflects_at_the_same_level_in_a_still_scene() -> void:
	_sources.clear()
	await _build(1, false, 8192) # Enough rays to keep the level within the tolerance.
	_players[0].set_source_reflections(true)
	await wait_seconds(1.0)
	assert_eq(await _wait_for_source_count(2), 2, "reflections come from their own source")
	var first := await _peak_master_db(0.5)
	assert_gt(first, -60.0, "reflections are audible")

	_players[0].set_source_reflections(false)
	assert_eq(await _wait_for_source_count(1), 1, "the source goes back after the tail")
	await wait_seconds(0.5)
	assert_lt(await _peak_master_db(0.3), -90.0, "silent without reflections")

	_players[0].set_source_reflections(true)
	await wait_seconds(1.0)
	assert_eq(await _wait_for_source_count(2), 2, "the new effect has a new source")
	assert_almost_eq(await _peak_master_db(0.5), first, 2.0, "same level as before, up to ray noise")
