// lumen-video's controls in vitro: reducer and engine bridge, actual toggle glyphs and
// accessible names, stable bounds and the fullscreen-only inactivity clock.
//
// The video itself is not testable here (a seat smoke proves the mpv/EGL chain — the
// phase-0 probe's evidence plus the live-session run); this file pins the UI contract the
// engine depends on: the keys, the state, the dispatch paths.

#include "lumen_test.hpp"

import std;

import lx.a11y;
import lx.foundation;
import lx.gfx;
import lx.runtime;
import lx.scene;
import lx.ui;
import lx.wayland.client;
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

    // Requests do not optimistically change the confirmed state, in either direction.
    reduce(s, player_action{action_kind::toggle_fullscreen});
    LUMEN_CHECK(!s.fullscreen);
    reduce(s, player_action{action_kind::set_fullscreen, 1});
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

LUMEN_TEST(toggle_controls_draw_the_named_glyphs_in_stable_bounds) {
    using namespace lx::ui;
    lx::gfx::atlas atlas;
    icon_cache icons{atlas};
    const ui_resources previous = active_ui_resources();
    ui_resources resources = previous;
    resources.icons = &icons;
    set_ui_resources(resources);

    lx::runtime::memory_arena arena{256 * 1024};
    ui_root root{arena};
    root.set_describer(&describe_player);
    root.set_bounds({0, 0, 960, 540});
    lx::scene::draw_list list;
    LUMEN_CHECK(root.tick(list));

    auto* play = find_key(root.tree(), k_play);
    auto* fullscreen = find_key(root.tree(), k_fullscreen);
    auto* reducer = player_reducer(root);
    LUMEN_CHECK(play && fullscreen && reducer);
    if (play && fullscreen && reducer) {
        const auto check_button = [&](ui_node& n, const char* name, icon glyph) {
            const auto a11y = n.accessibility_node();
            LUMEN_CHECK(a11y.role_ == lx::a11y::role::button);
            LUMEN_CHECK(a11y.name && std::string_view{a11y.name} == name);
            LUMEN_CHECK(n.child_count() == 1);
            const auto* wrapped = n.child_at(0);
            LUMEN_CHECK(wrapped && wrapped->child_count() == 1);
            const auto* child = wrapped ? wrapped->child_at(0) : nullptr;
            LUMEN_CHECK(child && child->type() == icon_node::static_type());
            if (child && child->type() == icon_node::static_type() && icons_available()) {
                // Rendering must already have rasterized this exact glyph and size. Looking
                // it up in the dedicated cache after the frame must not cause another raster.
                const auto before = icons.counters().rasterized;
                const auto size = static_cast<const icon_node*>(child)->device_px();
                LUMEN_CHECK(icons.get(glyph, size).ok());
                LUMEN_CHECK(icons.counters().rasterized == before);
            }
        };
        const auto box = [](const ui_node& n) {
            const auto b = surface_bounds(n);
            return std::array{b.x, b.y, b.width, b.height};
        };
        const auto play_bounds = box(*play);
        const auto fullscreen_bounds = box(*fullscreen);
        check_button(*play, "Play", icon::play);
        check_button(*fullscreen, "Fullscreen", icon::maximize);
        reducer->dispatch(player_action{action_kind::set_playing, 1});
        reducer->dispatch(player_action{action_kind::set_fullscreen, 1});
        LUMEN_CHECK(root.tick(list));
        auto* play_after = find_key(root.tree(), k_play);
        auto* fullscreen_after = find_key(root.tree(), k_fullscreen);
        LUMEN_CHECK(play_after == play);
        LUMEN_CHECK(fullscreen_after == fullscreen);
        if (play_after && fullscreen_after) {
            LUMEN_CHECK(box(*play_after) == play_bounds);
            LUMEN_CHECK(box(*fullscreen_after) == fullscreen_bounds);
            check_button(*play_after, "Pause", icon::pause);
            check_button(*fullscreen_after, "Exit fullscreen", icon::minimize);
        }
    }
    set_ui_resources(previous);
}

LUMEN_TEST(transport_fallbacks_paint_when_no_svg_can_be_drawn) {
    using namespace lx::ui;
    lx::gfx::atlas atlas;
    icon_cache missing_icons{atlas, ""};
    const ui_resources previous = active_ui_resources();
    for (auto* cache : {static_cast<icon_cache*>(nullptr), &missing_icons}) {
        ui_resources resources = previous;
        resources.icons = cache;
        set_ui_resources(resources);
        lx::runtime::memory_arena arena{256 * 1024};
        ui_root root{arena};
        root.set_describer(&describe_player);
        root.set_bounds({0, 0, 960, 540});
        lx::scene::draw_list list;
        LUMEN_CHECK(root.tick(list));
        auto* reducer = player_reducer(root);
        LUMEN_CHECK(reducer);
        if (!reducer)
            continue;

        const auto glyph = [&](element_key key, const char* name) {
            std::vector<std::array<float, 4>> strokes;
            const auto* button = find_key(root.tree(), key);
            const auto* image = button ? button->child_at(0) : nullptr;
            LUMEN_CHECK(image && button->child_count() == 1);
            if (!image)
                return strokes;
            const auto a11y = button->accessibility_node();
            LUMEN_CHECK(a11y.name && std::string_view{a11y.name} == name);
            list.begin({960, 540});
            draw_scope out{list, {0, 0, 960, 540}};
            image->emit(out);
            LUMEN_CHECK(!list.quad_instances().empty());
            for (const auto& q : list.quad_instances()) {
                LUMEN_CHECK(q.background[3] != 0);
                strokes.push_back({q.bounds[0], q.bounds[1], q.bounds[2], q.bounds[3]});
            }
            return strokes;
        };
        const auto play = glyph(k_play, "Play");
        const auto open = glyph(k_fullscreen, "Fullscreen");
        reducer->dispatch(player_action{action_kind::set_playing, 1});
        reducer->dispatch(player_action{action_kind::set_fullscreen, 1});
        LUMEN_CHECK(root.tick(list));
        LUMEN_CHECK(glyph(k_play, "Pause") != play);
        LUMEN_CHECK(glyph(k_fullscreen, "Exit fullscreen") != open);
    }
    set_ui_resources(previous);
}

LUMEN_TEST(fullscreen_idle_deadline_follows_activity_and_holds) {
    toolbar_idle idle;
    const auto delay = toolbar_idle::delay;
    LUMEN_CHECK(delay == 2'000'000'000);
    idle.activity(1, false);
    idle.expire(2 * delay, false);
    LUMEN_CHECK(idle.visible() && idle.deadline() == 0); // windowed never hides

    const auto entered = 3 * delay;
    idle.configure(true, entered);
    LUMEN_CHECK(idle.fullscreen() && idle.deadline() == entered + delay);
    idle.activity(entered + 50, false);
    idle.expire(entered + delay, false); // superseded deadline
    LUMEN_CHECK(idle.visible());
    idle.expire(entered + delay + 50, false);
    LUMEN_CHECK(!idle.visible() && idle.deadline() == 0);

    idle.activity(5 * delay, true); // wake and hold (hover, drag or keyboard focus)
    idle.expire(7 * delay, true);
    LUMEN_CHECK(idle.visible() && idle.deadline() == 0);
    idle.activity(8 * delay, false);
    LUMEN_CHECK(idle.deadline() == 9 * delay);
    idle.expire(9 * delay, true); // an interaction became active before the expiry ran
    LUMEN_CHECK(idle.visible() && idle.deadline() == 0);
    idle.activity(10 * delay, false);
    idle.expire(11 * delay, false);
    LUMEN_CHECK(!idle.visible());
    idle.configure(false, 12 * delay);
    LUMEN_CHECK(idle.visible() && idle.deadline() == 0 && !idle.fullscreen());
}

LUMEN_TEST(fullscreen_shortcut_matches_unmodified_initial_f_only) {
    using namespace lx::wayland;
    key_event e{.state = key_state::pressed, .keysym = 'f', .repeats = true};
    LUMEN_CHECK(fullscreen_shortcut(e));
    e.state = key_state::repeated;
    LUMEN_CHECK(!fullscreen_shortcut(e));
    e.state = key_state::released;
    LUMEN_CHECK(!fullscreen_shortcut(e));
    e.state = key_state::pressed;
    for (const auto mod : {mod_shift, mod_ctrl, mod_alt, mod_super}) {
        e.modifiers = mod;
        LUMEN_CHECK(!fullscreen_shortcut(e));
    }
    e.keysym = 'F';
    e.modifiers = mod_caps | mod_num;
    LUMEN_CHECK(fullscreen_shortcut(e));
    e.keysym = 'g';
    LUMEN_CHECK(!fullscreen_shortcut(e));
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

    // User actions reach the bridge; only playback/slider actions update optimistically.
    // Fullscreen stays at the last confirmed state until an engine mirror arrives.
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
    LUMEN_CHECK(!node->state().fullscreen);
    LUMEN_CHECK(!g_sink.fullscreen_at_bridge);
    node->dispatch(player_action{action_kind::set_fullscreen, 1});
    LUMEN_CHECK(node->state().fullscreen);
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

LUMEN_TEST(hwdec_report_names_the_hardware_decoder_in_use) {
    hwdec_report report;

    // Not resolved yet: mpv reports "hwdec-current" only once the decoder opened.
    LUMEN_CHECK(report.observe("") == hwdec_verdict::none);
    LUMEN_CHECK(!report.reported());

    LUMEN_CHECK(report.observe("vaapi-copy") == hwdec_verdict::active);
    LUMEN_CHECK(report.reported());

    // The report is one-shot.
    LUMEN_CHECK(report.observe("vaapi-copy") == hwdec_verdict::none);
}

LUMEN_TEST(hwdec_report_confirms_the_software_fallback) {
    hwdec_report report;

    // One "no" is not proof: the tick before a hardware decoder claims the file
    // reads "no" too.
    LUMEN_CHECK(report.observe("no") == hwdec_verdict::none);
    LUMEN_CHECK(!report.reported());

    LUMEN_CHECK(report.observe("no") == hwdec_verdict::software);
    LUMEN_CHECK(report.reported());
    LUMEN_CHECK(report.observe("no") == hwdec_verdict::none);
}

LUMEN_TEST(hwdec_report_does_not_warn_when_the_hardware_decoder_claims_the_file) {
    hwdec_report report;

    LUMEN_CHECK(report.observe("no") == hwdec_verdict::none);
    LUMEN_CHECK(report.observe("vaapi") == hwdec_verdict::active);
    LUMEN_CHECK(report.reported());
}

} // namespace

int main(int argc, char** argv) {
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    return lumen_test::run_all(argc, argv);
}
