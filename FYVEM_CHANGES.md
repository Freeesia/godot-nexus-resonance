# Fyvem の変更

[Fyvem](https://github.com/Freeesia/Fyvem) が使う Nexus Resonance のフォーク。上流は [undomick/godot-nexus-resonance](https://github.com/undomick/godot-nexus-resonance) の v1.2.0。同梱の Steam Audio は上流の版（Valve のビルド）のまま使う。ビルドは Windows x86_64 と Linux x86_64 だけで、`.github/workflows/fyvem-build.yml` が行う。上流のワークフローは GitHub の設定で止める。

コミットは件名の先頭に `[Fyvem]`、本文の末尾に `Fyvem-Change: <ID>` を書く。`git log --grep "Fyvem-Change: <ID>"` でその変更のコミットを集められる。

| ID | 目的 | Fyvem の Issue | 取り込み元 | 主に触るファイル | 状態 |
|---|---|---|---|---|---|
| `godot48-bindings` | Godot 4.8 は拡張が親クラスのメンバーを定義し直すことを許さない（godotengine/godot#123752）。`ResonancePlayer` の `set_stream`・`get_stream`・`play`・`stop`・`ATTENUATION_DISABLED` の登録をやめ、`set_resonance_stream`・`get_resonance_stream`・`play_stream`（既存）・`stop_stream` で使う。`ATTENUATION_DISABLED` は親の同じ値（3）を使う。`stream` のプロパティで設定した流れは `play_stream` が包む | #53 | 自作（上流の Issue undomick/godot-nexus-resonance#26） | `src/resonance_player_binding.cpp` | 有効 |
| `no-tan` | AMD TrueAudio Next（`TrueAudioNext.dll`・`GPUUtilities.dll`）を `.gdextension` の依存・書き出し・ビルドの複製から外す。GPU の畳み込み・レイの計算は使わない | #53 | 自作 | `addons/nexus_resonance/nexus_resonance.gdextension`、`addons/nexus_resonance/editor/nexus_resonance_export_plugin.gd`、`SConstruct` | 有効 |
| `batch-source-update` | `ResonancePlayer.batch_driven` を真にすると、ノードの `_process`・`_physics_process` を止める。呼び出し側が `ResonanceServer.update_batch(listener, players, poses, delta)` をフレームに1回呼び、聴取者の姿勢と各音源の姿勢（1つにつき 12 個の float。基底の列 x・y・z、原点）を渡す。各音源は渡された姿勢で今の `_process` と同じ処理を行う。そのとき、設定の定期の読み直し（15 フレームごと）をやめて設定の `changed` だけで読み直し、`is_playing` を1回だけ問い合わせ、指向性の表示と聴取者の同期を省く。`update_batch` を1度呼ぶと、`ResonanceRuntime` は聴取者の姿勢を送らなくなる | #53 | 自作 | `src/resonance_player_batch.cpp`、`src/resonance_player.cpp`、`src/resonance_player_spatial.cpp`、`src/resonance_runtime_tick.cpp` | 有効 |
