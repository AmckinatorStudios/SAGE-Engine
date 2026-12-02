#include "TestFramework.h"
#include "sage/core/SystemScheduler.h"
#include "sage/scene/Scene.h"
#include <thread>
#include <memory>
#include <stdexcept>
using sage::Stage;

TEST(Scheduler_self_remove_keeps_capture_alive_and_finishes_frame) {
    sage::SystemScheduler s; Scene scene("test");
    auto token = std::make_shared<int>(42); std::weak_ptr<int> weak = token;
    int after = 0;
    s.Add(Stage::Update, "self", [&, token](Scene&, float) {
        CHECK_TRUE(s.Remove("self")); CHECK_FALSE(weak.expired()); CHECK_EQ(*token, 42);
    });
    token.reset();
    s.Add(Stage::Effects, "after", [&](Scene&, float) { ++after; });
    s.Run(scene, 0); CHECK_EQ(after, 1); CHECK_TRUE(weak.expired());
    s.Run(scene, 0); CHECK_EQ(after, 2);
}
TEST(Scheduler_add_reallocation_and_replacement_wait_for_next_run) {
    sage::SystemScheduler s; Scene scene("test"); int old = 0, added = 0, replaced = 0;
    s.Add(Stage::Update, "edit", [&](Scene&, float) {
        s.Remove("edit");
        for (int i = 0; i < 1024; ++i) s.Add(Stage::Effects, std::to_string(i), [&](Scene&, float) { ++added; });
        s.Add(Stage::Effects, "target", [&](Scene&, float) { ++replaced; });
    });
    s.Add(Stage::Effects, "target", [&](Scene&, float) { ++old; });
    s.Run(scene, 0); CHECK_EQ(old, 1); CHECK_EQ(added, 0); CHECK_EQ(replaced, 0);
    s.Run(scene, 0); CHECK_EQ(old, 1); CHECK_EQ(added, 1024); CHECK_EQ(replaced, 1);
}
TEST(Scheduler_clear_then_add_and_throw_preserves_current_frame_and_timings) {
    sage::SystemScheduler s; Scene scene("test"); int tail = 0, next = 0;
    s.Add(Stage::Update, "clear", [&](Scene&, float) {
        s.Clear(); CHECK_EQ(s.Count(), 0);
        s.Add(Stage::Update, "next", [&](Scene&, float) { ++next; });
        CHECK_TRUE(s.Order() == std::vector<std::string>{"next"});
        throw std::runtime_error("expected");
    });
    s.Add(Stage::Effects, "tail", [&](Scene&, float) { ++tail; });
    s.Run(scene, 0); CHECK_EQ(tail, 1); CHECK_EQ(next, 0); CHECK_EQ(s.LastTimings().size(), 2u);
    s.Run(scene, 0); CHECK_EQ(tail, 1); CHECK_EQ(next, 1); CHECK_EQ(s.LastTimings().size(), 1u);
}
TEST(Scheduler_self_replacement_retains_mutable_callback_state) {
    sage::SystemScheduler s; Scene scene("test"); int state = 0;
    s.Add(Stage::Update, "self", [&, n = 0](Scene&, float) mutable {
        state = ++n;
        if (n == 2) s.Add(Stage::Update, "self", [&](Scene&, float) { state = 99; });
    });
    s.Run(scene, 0); CHECK_EQ(state, 1);
    s.Run(scene, 0); CHECK_EQ(state, 2);
    s.Run(scene, 0); CHECK_EQ(state, 99);
}
TEST(Scheduler_reentrant_run_rejected_and_later_run_works) {
    sage::SystemScheduler s; Scene scene("test"); int tail = 0;
    s.Add(Stage::Update, "recursive", [&](Scene& sc, float dt) { s.Run(sc, dt); });
    s.Add(Stage::Effects, "tail", [&](Scene&, float) { ++tail; });
    s.Run(scene, 0); CHECK_EQ(tail, 1);
    s.Remove("recursive"); s.Run(scene, 0); CHECK_EQ(tail, 2);
}
TEST(Scheduler_foreign_thread_access_rejected) {
    sage::SystemScheduler s; Scene scene("test"); int rejected = 0;
    std::thread worker([&] {
        auto check = [&](auto fn) { try { fn(); } catch (const std::logic_error&) { ++rejected; } };
        check([&] { s.Add(Stage::Update, "bad", [](Scene&, float) {}); });
        check([&] { s.Remove("bad"); }); check([&] { s.Clear(); });
        check([&] { s.Run(scene, 0); }); check([&] { s.Count(); }); check([&] { s.Order(); });
        check([&] { s.LastTimings(); }); check([&] { s.SetProfilingEnabled(false); });
    });
    worker.join(); CHECK_EQ(rejected, 8); CHECK_EQ(s.Count(), 0); s.Run(scene, 0);
}
