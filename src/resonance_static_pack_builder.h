#ifndef RESONANCE_STATIC_PACK_BUILDER_H
#define RESONANCE_STATIC_PACK_BUILDER_H

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace resonance {

/// Fyvem-Change: static-pack-build-thread. Builds the sub-scene of a static pack on its own thread, so the simulation worker
/// only attaches it. Keeps the latest request per pack id. Output releases what it holds in its destructor, on any thread.
template <typename Input, typename Output>
class StaticPackBuilder {
  public:
    using Build = std::function<std::optional<Output>(const Input&)>;
    using Finished = std::map<uint64_t, std::pair<Input, Output>>;

    StaticPackBuilder() = default;
    ~StaticPackBuilder() { stop(); }
    StaticPackBuilder(const StaticPackBuilder&) = delete;
    StaticPackBuilder& operator=(const StaticPackBuilder&) = delete;

    /// on_finished runs on the builder thread, without its lock.
    void start(Build build, std::function<void()> on_finished) {
        stop();
        build_ = std::move(build);
        on_finished_ = std::move(on_finished);
        running_ = true;
        thread_ = std::thread(&StaticPackBuilder::_run, this);
    }

    /// Waits for the build in progress and drops everything else.
    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            running_ = false;
        }
        work_cv_.notify_all();
        if (thread_.joinable())
            thread_.join();
        clear();
    }

    void submit(uint64_t id, Input input) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            _cancel_locked(id);
            pending_.insert_or_assign(id, std::move(input));
        }
        work_cv_.notify_one();
    }

    /// True when the latest request of the id is this input and it is not taken yet.
    bool holds(uint64_t id, const Input& input) const {
        std::lock_guard<std::mutex> lock(mutex_);
        if (const auto it = pending_.find(id); it != pending_.end())
            return it->second == input;
        if (const auto it = finished_.find(id); it != finished_.end())
            return it->second.first == input;
        return building_ && building_wanted_ && building_id_ == id && *building_input_ == input;
    }

    void cancel(uint64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        _cancel_locked(id);
    }

    /// Returns when no build is in progress, so the caller may release what the builds use.
    void clear() {
        std::unique_lock<std::mutex> lock(mutex_);
        pending_.clear();
        finished_.clear();
        building_wanted_ = false;
        idle_cv_.wait(lock, [this] { return !building_; });
    }

    void wait_until_idle() {
        std::unique_lock<std::mutex> lock(mutex_);
        idle_cv_.wait(lock, [this] { return !building_ && (pending_.empty() || !running_); });
    }

    bool has_finished() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return !finished_.empty();
    }

    Finished take_finished() {
        std::lock_guard<std::mutex> lock(mutex_);
        return std::exchange(finished_, {});
    }

  private:
    void _cancel_locked(uint64_t id) {
        pending_.erase(id);
        finished_.erase(id);
        if (building_id_ == id)
            building_wanted_ = false;
    }

    void _run() {
        std::unique_lock<std::mutex> lock(mutex_);
        while (true) {
            work_cv_.wait(lock, [this] { return !running_ || !pending_.empty(); });
            if (!running_)
                return;
            auto node = pending_.extract(pending_.begin());
            building_id_ = node.key();
            building_input_ = &node.mapped();
            building_ = building_wanted_ = true;
            lock.unlock();
            std::optional<Output> output = build_(node.mapped());
            lock.lock();
            const bool keep = building_wanted_ && output;
            building_wanted_ = false;
            if (keep)
                finished_.insert_or_assign(node.key(), std::make_pair(std::move(node.mapped()), std::move(*output)));
            lock.unlock();
            // An output nobody wants goes before clear() returns: it uses the same context.
            output.reset();
            if (keep)
                on_finished_();
            lock.lock();
            building_ = false;
            idle_cv_.notify_all();
        }
    }

    mutable std::mutex mutex_;
    std::condition_variable work_cv_;
    std::condition_variable idle_cv_;
    std::thread thread_;
    Build build_;
    std::function<void()> on_finished_;
    std::map<uint64_t, Input> pending_;
    Finished finished_;
    uint64_t building_id_ = 0;
    const Input* building_input_ = nullptr;
    bool building_ = false;
    bool building_wanted_ = false;
    bool running_ = false;
};

} // namespace resonance

#endif // RESONANCE_STATIC_PACK_BUILDER_H
