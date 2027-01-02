#include "../lib/catch2/single_include/catch2/catch.hpp"
#include "../resonance_static_pack_builder.h"
#include <atomic>
#include <future>
#include <memory>
#include <optional>
#include <utility>

namespace {
// Counts like a sub-scene: one release for each build that is not taken.
struct Built {
    std::shared_ptr<int> pack;
};

using Builder = resonance::StaticPackBuilder<int, Built>;

struct Fixture {
    std::atomic<int> wakes{0};
    std::promise<void> started;
    std::promise<void> release;
    std::weak_ptr<int> first;
    Builder builder;

    // The first build waits for release, so a test can act while it is in progress.
    void start() {
        builder.start(
            [this, held = false](const int& input) mutable -> std::optional<Built> {
                if (input < 0)
                    return std::nullopt;
                Built built{std::make_shared<int>(input)};
                if (!std::exchange(held, true)) {
                    first = built.pack;
                    started.set_value();
                    release.get_future().wait();
                }
                return built;
            },
            [this] { wakes++; });
    }
};
} // namespace

TEST_CASE("StaticPackBuilder: a finished pack comes back with its input and wakes the worker", "[static_pack]") {
    Fixture f;
    f.start();
    f.builder.submit(7, 70);
    f.started.get_future().wait();
    REQUIRE_FALSE(f.builder.has_finished());
    f.release.set_value();
    f.builder.wait_until_idle();
    REQUIRE(f.builder.has_finished());
    REQUIRE(f.wakes == 1);
    const auto finished = f.builder.take_finished();
    REQUIRE(finished.size() == 1);
    REQUIRE(finished.at(7).first == 70);
    REQUIRE(*finished.at(7).second.pack == 70);
    REQUIRE_FALSE(f.builder.has_finished());
}

TEST_CASE("StaticPackBuilder: a newer request replaces the build in progress", "[static_pack]") {
    Fixture f;
    f.start();
    f.builder.submit(7, 70);
    f.started.get_future().wait();
    f.builder.submit(7, 71);
    f.release.set_value();
    f.builder.wait_until_idle();
    REQUIRE(f.first.expired());
    const auto finished = f.builder.take_finished();
    REQUIRE(finished.size() == 1);
    REQUIRE(*finished.at(7).second.pack == 71);
}

TEST_CASE("StaticPackBuilder: a removed pack never comes back", "[static_pack]") {
    Fixture f;
    f.start();
    f.builder.submit(7, 70);
    f.started.get_future().wait();
    f.builder.submit(8, 80);
    f.builder.cancel(7);
    f.builder.cancel(8);
    f.release.set_value();
    f.builder.wait_until_idle();
    REQUIRE(f.first.expired());
    REQUIRE_FALSE(f.builder.has_finished());
    REQUIRE(f.wakes == 0);
}

TEST_CASE("StaticPackBuilder: clear returns after the build in progress is released", "[static_pack]") {
    Fixture f;
    f.start();
    f.builder.submit(7, 70);
    f.started.get_future().wait();
    auto cleared = std::async(std::launch::async, [&f] { f.builder.clear(); return f.first.expired(); });
    f.release.set_value();
    REQUIRE(cleared.get());
}

TEST_CASE("StaticPackBuilder: a failed build returns nothing and the next one still runs", "[static_pack]") {
    Fixture f;
    f.release.set_value();
    f.start();
    f.builder.submit(7, -1);
    f.builder.submit(8, 80);
    f.builder.wait_until_idle();
    const auto finished = f.builder.take_finished();
    REQUIRE(finished.size() == 1);
    REQUIRE(finished.count(8) == 1);
}

TEST_CASE("StaticPackBuilder: holds the latest request until it is taken", "[static_pack]") {
    Fixture f;
    f.start();
    f.builder.submit(7, 70);
    f.started.get_future().wait();
    f.builder.submit(8, 80);
    REQUIRE(f.builder.holds(7, 70));
    REQUIRE_FALSE(f.builder.holds(7, 71));
    REQUIRE(f.builder.holds(8, 80));
    f.builder.cancel(7);
    REQUIRE_FALSE(f.builder.holds(7, 70));
    f.release.set_value();
    f.builder.wait_until_idle();
    REQUIRE(f.builder.holds(8, 80));
    f.builder.take_finished();
    REQUIRE_FALSE(f.builder.holds(8, 80));
}
