// lumen-video's controls overlay (ADR-010 §5.6 components and §5.4 inputs over one reducer).
// The video itself is NOT part of this tree: it renders through libmpv's OpenGL render API
// onto a wl_subsurface below this surface (the engine half, in main.cpp), so the window is
// translucent everywhere but the controls bar and the video shows through the empty area.
//
// A module of its own so tests/test_video_ui.cpp drives this very tree headlessly, the way
// test_app_window drives lumen-hello's.
export module lumen.video.ui;

import std;

import lx.ui;

export namespace lumen::video {

// ── state ──
// One reducer holds it; the engine mirrors mpv's (and the toplevel's) truth into it, and a
// user action dispatches here and goes to the engine through the bridge. The retained tree
// below is derived from it, so a mirrored tick repaints only the changed controls.

struct player_state {
    bool playing = false;
    double time_pos = 0.0; ///< seconds
    double duration = 0.0; ///< seconds; 0 until mpv reports one
    int volume = 100;      ///< 0..100
    bool fullscreen = false;
};

enum class action_kind : std::uint8_t {
    toggle_play,
    user_seek,   ///< value: the seek slider's step index (0..1000)
    user_volume, ///< value: the volume slider's step index (0..100)
    toggle_fullscreen,
    set_time,       ///< num: mpv's time-pos (the engine's mirror)
    set_duration,   ///< num: mpv's duration
    set_playing,    ///< value: 1 playing, 0 paused
    set_volume,     ///< value: 0..100
    set_fullscreen, ///< value: 1 fullscreen, 0 windowed
};

struct player_action {
    action_kind kind = action_kind::toggle_play;
    int value = 0;
    double num = 0.0;
};

/// The seek slider's quantization: sub-second steps on an hour's file, coarse enough that
/// a drag reports a bounded number of events.
inline constexpr int k_seek_steps = 1000;

void reduce(player_state& s, const player_action& a) {
    switch (a.kind) {
    case action_kind::toggle_play:
        s.playing = !s.playing;
        break;
    case action_kind::user_seek:
        if (s.duration > 0.0)
            s.time_pos = s.duration * static_cast<double>(a.value) / k_seek_steps;
        break;
    case action_kind::user_volume:
        s.volume = a.value;
        break;
    case action_kind::toggle_fullscreen:
        s.fullscreen = !s.fullscreen;
        break;
    case action_kind::set_time:
        s.time_pos = a.num;
        break;
    case action_kind::set_duration:
        s.duration = a.num;
        break;
    case action_kind::set_playing:
        s.playing = a.value != 0;
        break;
    case action_kind::set_volume:
        s.volume = a.value;
        break;
    case action_kind::set_fullscreen:
        s.fullscreen = a.value != 0;
        break;
    }
}

/// "1:23", "1:23:45"; negative or unknown clamps to "0:00" — a player's clock never reads
/// oddly because a probe queried a fraction of a second early.
[[nodiscard]] std::string fmt_time(double seconds) {
    if (!(seconds > 0.0))
        seconds = 0.0;
    auto total = static_cast<long long>(seconds + 0.5);
    const long long h = total / 3600;
    total %= 3600;
    const long long m = total / 60;
    const long long s = total % 60;
    if (h > 0)
        return std::format("{}:{:02}:{:02}", h, m, s);
    return std::format("{}:{:02}", m, s);
}

// Keys the engine and the tests find nodes by.
inline constexpr lx::ui::element_key k_reducer = 0x7669'0001;
inline constexpr lx::ui::element_key k_play = 0x7669'0002;
inline constexpr lx::ui::element_key k_time = 0x7669'0003;
inline constexpr lx::ui::element_key k_seek = 0x7669'0004;
inline constexpr lx::ui::element_key k_volume = 0x7669'0005;
inline constexpr lx::ui::element_key k_fullscreen = 0x7669'0006;

// ── the engine bridge ──
// A user action mutates the reducer state and is executed on mpv / the toplevel by the
// engine (main.cpp). The bridge is installed once at start-up; the UI reads it inside its
// handlers, so the handler lambdas stay trivially copyable within `handler::k_storage`.
struct player_bridge {
    void (*on_user)(void* user, const player_action& a) = nullptr;
    void* user = nullptr;
};

// Module-linkage (not exported): the installed bridge.
player_bridge g_bridge{};

} // namespace lumen::video

export namespace lumen::video {

void set_bridge(const player_bridge& b) {
    g_bridge = b;
}
[[nodiscard]] const player_bridge& bridge() {
    return g_bridge;
}

/// A user action: dispatch into the state AND tell the engine (the handlers' leg).
void dispatch_user(lx::ui::reducer_node<player_state, player_action>* host,
                   const player_action& a) {
    if (!host)
        return;
    host->dispatch(a);
    if (g_bridge.on_user)
        g_bridge.on_user(g_bridge.user, a);
}

/// The buttons' labels as a pure function of the state (the test pins the flip).
[[nodiscard]] const char* play_label(bool playing) {
    return playing ? "Pause" : "Play";
}
[[nodiscard]] const char* fullscreen_label(bool fullscreen) {
    return fullscreen ? "Exit fullscreen" : "Fullscreen";
}

lx::ui::child build_controls(const player_state& s,
                             lx::ui::reducer_node<player_state, player_action>& host) {
    using namespace lx::ui;
    const auto press = [h = &host](action_kind k) {
        return handler([k, h] { dispatch_user(h, player_action{k}); });
    };
    const auto slide = [h = &host](action_kind k) {
        return handler([k, h](int value) { dispatch_user(h, player_action{k, value}); });
    };

    // The relabeling toggles sit in fixed-width cells (`full_width` fills the cell, the
    // label centres): "Pause" measures wider than "Play" and "Exit fullscreen" wider than
    // "Fullscreen", so a content-sized control shrinks or grows under a resting pointer at
    // the moment it activates — and the next press at the same spot resolves to nothing
    // (the measured once-per-control click anomaly,
    // evidence/2026-12-22-t1-click-once-anomaly; the cells hold the bounds at the rem, 52
    // and 104 px at the 16 px rem, over both labels' widths).
    const float rem = ui_rem_px();
    const child play_cell[1] = {
        button(play_label(s.playing))
            .style(button_style::filled)
            .full_width()
            .on_press(press(action_kind::toggle_play))
            .key(k_play),
    };
    const child fs_cell[1] = {
        button(fullscreen_label(s.fullscreen))
            .full_width()
            .on_press(press(action_kind::toggle_fullscreen))
            .key(k_fullscreen),
    };

    // The bar overlays the video's bottom edge: play/pause, the clock, the seek bar, the
    // volume, fullscreen. Nothing else — the owner's "keep it as simple as possible".
    const child bar[5] = {
        div(style{}.flex_none().w(px(52.f * rem / 16.f)), play_cell),
        label(frame_format("{} / {}", fmt_time(s.time_pos), fmt_time(s.duration)))
            .color(tok::text_muted)
            .single_line()
            .key(k_time),
        slider(s.duration > 0.0 ? static_cast<float>(s.time_pos / s.duration) : 0.f, 0.f, 1.f)
            .steps(k_seek_steps)
            .on_change(slide(action_kind::user_seek))
            .key(k_seek),
        slider(static_cast<float>(s.volume) / 100.f, 0.f, 1.f)
            .steps(100)
            .on_change(slide(action_kind::user_volume))
            .layout(style{}.w(px(112)))
            .key(k_volume),
        div(style{}.flex_none().w(px(104.f * rem / 16.f)), fs_cell),
    };
    const child bar_wrap[1] = {div(
        style{}.flex_row().items_center().gap(sp::b16).px(sp::b16).py(sp::b12).bg(tok::background),
        bar)};
    // Above the bar: the video area — deliberately unpainted (elevation::flat backgrounds
    // resolve to no quad at all), because the video renders on the subsurface below this
    // surface and shows through.
    const child rows[2] = {div(style{}.flex_grow().min_w(px(0)).min_h(px(0)), {}), bar_wrap[0]};
    return div(style{}.size_full().flex_col(), rows);
}

lx::ui::child describe_player(lx::ui::build_context&) {
    using namespace lx::ui;
    // No background: the window is translucent (window_options::opaque = false), the video
    // subsurface shows through everything but the controls bar.
    const child body[1] = {
        reducer<player_state, player_action>(player_state{}, &reduce, &build_controls, k_reducer)};
    return div(style{}.size_full(), body);
}

/// The reducer node of a built root (null until the first frame described it): the engine's
/// door into the UI state. `reducer_node::dispatch` is the engine's only write, so "the UI
/// is a function of state" holds with two writers too.
[[nodiscard]] lx::ui::reducer_node<player_state, player_action>*
player_reducer(lx::ui::ui_root& root) {
    const lx::ui::element_type_id type =
        lx::ui::reducer_node<player_state, player_action>::static_type();
    const auto walk =
        [&](auto&& self, lx::ui::ui_node* n) -> lx::ui::reducer_node<player_state, player_action>* {
        if (!n)
            return nullptr;
        if (n->type() == type)
            return static_cast<lx::ui::reducer_node<player_state, player_action>*>(n);
        for (unsigned i = 0; i < n->child_count(); ++i)
            if (auto* hit = self(self, n->child_at(i)))
                return hit;
        return nullptr;
    };
    return walk(walk, root.tree());
}

} // namespace lumen::video
