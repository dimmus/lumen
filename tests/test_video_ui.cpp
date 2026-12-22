// lumen-video's controls, in vitro: the reducer's transitions (user actions and the
// engine's mirrors over one state), the labels as functions of the state, the described
// tree carrying exactly the five controls (play/pause, time, seek, volume, fullscreen —
// the owner's "nothing more") in the bottom band, and the bridge the UI notifies the
// engine through. Headless, the way test_shell_menu drives its describer: one ui_root
// over an arena, no Wayland.
//
// The video itself is not testable here (a seat smoke proves the mpv/EGL chain — the
// phase-0 probe's evidence plus the live-session run); this file pins the UI contract the
// engine depends on: the keys, the state, the dispatch paths.

#include "lumen_test.hpp"

import std;

import lx.foundation;
import lx.runtime;
import lx.scene;
import lx.ui;
import lumen.video.ui;

namespace {

using namespace lumen::video;

[[nodiscard]] lx::ui::ui_node* find_key(lx::ui::ui_node* n, lx::ui::element_key key) {
    if (!n)
        return nullptr;
    if (n->key() == key)
        return n;
    for (unsigned i = 0; i < n->child_count(); ++i)
        if (lx::ui::ui_node* hit = find_key(n->child_at(i), key))
            return hit;
    return nullptr;
}

/// What the engine's user-action sink saw.
struct user_sink {
    unsigned fired = 0;
    player_action last{};
    lx::ui::reducer_node<player_state, player_action>* host = nullptr;
    bool playing_at_bridge = false;
    bool fullscreen_at_bridge = false;
} g_sink;

LUMEN_TEST(reduce_user_actions_and_engine_mirrors) {
    player_state s{};

    // The engine's mirror: a loaded file gives duration and time; playback starts.
    reduce(s, player_action{action_kind::set_duration, 0, 90.0});
    reduce(s, player_action{action_kind::set_playing, 1});
    LUMEN_CHECK(s.duration == 90.0);
    LUMEN_CHECK(s.playing);

    // A user seek: the slider's step index maps onto the duration.
    reduce(s, player_action{action_kind::user_seek, k_seek_steps / 2});
    LUMEN_CHECK(std::abs(s.time_pos - 45.0) < 1e-9);
    reduce(s, player_action{action_kind::user_seek, k_seek_steps});
    LUMEN_CHECK(std::abs(s.time_pos - 90.0) < 1e-9);
    // No duration yet (the file still probing): a seek cannot move the clock.
    player_state early{};
    reduce(early, player_action{action_kind::user_seek, k_seek_steps});
    LUMEN_CHECK(early.time_pos == 0.0);

    // Play/pause toggles; the engine's mirror wins over the optimistic toggle.
    reduce(s, player_action{action_kind::toggle_play});
    LUMEN_CHECK(!s.playing);
    reduce(s, player_action{action_kind::set_playing, 1});
    LUMEN_CHECK(s.playing);

    // Volume quantizes to what the slider reports.
    reduce(s, player_action{action_kind::user_volume, 40});
    LUMEN_CHECK(s.volume == 40);
    reduce(s, player_action{action_kind::set_volume, 55});
    LUMEN_CHECK(s.volume == 55);

    // Fullscreen toggles and mirrors.
    reduce(s, player_action{action_kind::toggle_fullscreen});
    LUMEN_CHECK(s.fullscreen);
    reduce(s, player_action{action_kind::set_fullscreen, 0});
    LUMEN_CHECK(!s.fullscreen);
}

LUMEN_TEST(labels_flip_with_the_state) {
    LUMEN_CHECK(std::strcmp(play_label(false), "Play") == 0);
    LUMEN_CHECK(std::strcmp(play_label(true), "Pause") == 0);
    LUMEN_CHECK(std::strcmp(fullscreen_label(false), "Fullscreen") == 0);
    LUMEN_CHECK(std::strcmp(fullscreen_label(true), "Exit fullscreen") == 0);

    LUMEN_CHECK(fmt_time(0.0) == "0:00");
    LUMEN_CHECK(fmt_time(-3.0) == "0:00"); // not yet reported reads as zero
    LUMEN_CHECK(fmt_time(59.4) == "0:59");
    LUMEN_CHECK(fmt_time(83.0) == "1:23");
    LUMEN_CHECK(fmt_time(3661.0) == "1:01:01");
}

LUMEN_TEST(describe_builds_exactly_the_five_controls) {
    lx::runtime::memory_arena arena{256 * 1024};
    lx::ui::ui_root root{arena};
    root.set_describer(&describe_player);
    root.set_bounds({0, 0, 960, 540});
    lx::scene::draw_list list;
    LUMEN_CHECK(root.tick(list));

    auto* node = player_reducer(root);
    LUMEN_CHECK(node != nullptr);
    LUMEN_CHECK(!node->state().playing);
    LUMEN_CHECK(node->state().volume == 100);

    // The five controls, all in the bottom band (the video area above stays empty — the
    // video shows through there, it is not ours to paint).
    constexpr int k_bar_top = 540 - 80;
    unsigned found = 0;
    for (const lx::ui::element_key k : {k_play, k_time, k_seek, k_volume, k_fullscreen}) {
        const lx::ui::ui_node* n = find_key(root.tree(), k);
        if (!n)
            continue;
        ++found;
        const lx::rect2i b = n->bounds();
        LUMEN_CHECK(b.width > 0);
        LUMEN_CHECK(b.height > 0);
        LUMEN_CHECK(b.y >= k_bar_top); // the control sits in the bottom band
    }
    LUMEN_CHECK(found == 5);
}

LUMEN_TEST(dispatch_updates_the_state_and_fires_the_bridge) {
    lx::runtime::memory_arena arena{256 * 1024};
    lx::ui::ui_root root{arena};
    root.set_describer(&describe_player);
    root.set_bounds({0, 0, 960, 540});
    lx::scene::draw_list list;
    LUMEN_CHECK(root.tick(list));

    auto* node = player_reducer(root);
    LUMEN_CHECK(node != nullptr);

    // The engine's side of the bridge: every user action lands here, engine mirrors do
    // not — and the bridge must observe the POST-toggle state (apply_user acts on it:
    // the mpv property and the fullscreen request say what the user asked for).
    g_sink = {};
    g_sink.host = node;
    set_bridge(player_bridge{[](void* user, const player_action& a) {
                                 auto* sink = static_cast<user_sink*>(user);
                                 ++sink->fired;
                                 sink->last = a;
                                 if (sink->host) {
                                     sink->playing_at_bridge = sink->host->state().playing;
                                     sink->fullscreen_at_bridge = sink->host->state().fullscreen;
                                 }
                             },
                             &g_sink});

    // User actions go through dispatch_user (what the controls' handlers run):
    dispatch_user(node, player_action{action_kind::toggle_play});
    LUMEN_CHECK(node->state().playing);
    LUMEN_CHECK(g_sink.playing_at_bridge); // the engine sees the state the user asked for
    dispatch_user(node, player_action{action_kind::toggle_fullscreen});
    LUMEN_CHECK(node->state().fullscreen);
    LUMEN_CHECK(g_sink.fullscreen_at_bridge);
    dispatch_user(node, player_action{action_kind::user_volume, 25});
    LUMEN_CHECK(node->state().volume == 25);
    LUMEN_CHECK(g_sink.fired == 3);
    LUMEN_CHECK(g_sink.last.kind == action_kind::user_volume);
    LUMEN_CHECK(g_sink.last.value == 25);
    // An engine mirror is not a user action: it reaches the state, not the engine.
    node->dispatch(player_action{action_kind::set_time, 0, 42.0});
    LUMEN_CHECK(std::abs(node->state().time_pos - 42.0) < 1e-9);
    LUMEN_CHECK(g_sink.fired == 3); // pause + fullscreen + volume, not the mirror

    // The re-described tree survives the changes (same five controls, still placed).
    LUMEN_CHECK(root.tick(list));
    unsigned found = 0;
    for (const lx::ui::element_key k : {k_play, k_time, k_seek, k_volume, k_fullscreen})
        if (find_key(root.tree(), k))
            ++found;
    LUMEN_CHECK(found == 5);

    set_bridge(player_bridge{});
}

LUMEN_TEST(second_click_on_the_relabeled_button_activates_headless) {
    // The measured seat behavior (smoke attempts 2 and 3): the first click on the
    // play/pause button activated, and no later click at the same spot did — so the file
    // sat paused and never reached EOF. Reproduce the sequence headlessly over the real
    // tree: click 1 (label flips, tree re-described), click 2 at the same position with
    // no motion in between (the injector writes the same absolute position and the
    // kernel emits no evdev event for it). If this passes here, the engine is fine and
    // the difference lives in the host router or the wire — the smoke's NOTE carries it.
    lx::runtime::memory_arena arena{256 * 1024};
    lx::ui::ui_root root{arena};
    root.set_describer(&describe_player);
    root.set_bounds({0, 0, 960, 540});
    lx::scene::draw_list list;
    LUMEN_CHECK(root.tick(list));

    auto* node = player_reducer(root);
    LUMEN_CHECK(node != nullptr);
    const lx::ui::ui_node* play = find_key(root.tree(), k_play);
    LUMEN_CHECK(play != nullptr);
    const lx::rect2i b = play->bounds();
    const lx::point2i at{b.x + b.width / 2, b.y + b.height / 2};

    // Click 1: paused → playing (the initial state), the label flips, the tree re-describes.
    (void)root.pointer_move(at); // "hover changed" — false on a repeat visit is normal
    LUMEN_CHECK(root.pointer_button(lx::ui::mouse_button::left, true));
    LUMEN_CHECK(root.pointer_button(lx::ui::mouse_button::left, false));
    LUMEN_CHECK(node->state().playing);
    LUMEN_CHECK(root.tick(list));

    // Click 2: the same spot, no motion in between — exactly the seat's injection.
    LUMEN_CHECK(root.pointer_button(lx::ui::mouse_button::left, true));
    LUMEN_CHECK(root.pointer_button(lx::ui::mouse_button::left, false));
    LUMEN_CHECK(!node->state().playing);

    // And with the motion a compositor re-enter would produce:
    (void)root.pointer_move(at);
    LUMEN_CHECK(root.pointer_button(lx::ui::mouse_button::left, true));
    LUMEN_CHECK(root.pointer_button(lx::ui::mouse_button::left, false));
    LUMEN_CHECK(node->state().playing);
}

} // namespace

int main(int argc, char** argv) {
    return lumen_test::run_all(argc, argv);
}
