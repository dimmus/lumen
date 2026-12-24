// lumen-video's controls overlay (ADR-010 §5.6 components and §5.4 inputs over one reducer).
// The video itself is NOT part of this tree: it renders through libmpv's OpenGL render API
// onto a wl_subsurface below this surface (the engine half, in main.cpp), so the window is
// translucent everywhere but the controls bar and the video shows through the empty area.
//
// A module of its own so tests/test_video_ui.cpp drives this very tree headlessly, the way
// test_app_window drives lumen-hello's.
export module lumen.video.ui;

import std;

import lx.foundation;
import lx.runtime;
import lx.ui;
import lx.wayland.client;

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
        break; // a request only; the compositor's configure owns fullscreen state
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
inline constexpr lx::ui::element_key k_toolbar = 0x7669'0007;

// ── the decode path ──
// mpv resolves the hardware decoder when the decoder opens: "hwdec-current" is empty until
// then, "no" while the file is decoded in software, and the driver's name ("vaapi",
// "vaapi-copy", …) once one is in use. The software fallback is worth saying out loud — it
// costs CPU and the decoder's frame pool in RAM, and nothing else says so — but it needs two
// consecutive "no" readings to be believed: the tick before a hardware decoder claims the
// file reads "no" as well.

enum class hwdec_verdict : std::uint8_t {
    none,     ///< nothing to report yet (not resolved, or already reported)
    active,   ///< a hardware decoder is in use — report its name
    software, ///< the file is decoded in software — report it
};

/// The one-shot report of the decode path.
class hwdec_report {
public:
    /// Feed one reading of mpv's "hwdec-current" ("" when it has not resolved yet).
    [[nodiscard]] hwdec_verdict observe(std::string_view hwdec) {
        if (reported_ || hwdec.empty())
            return hwdec_verdict::none;
        if (hwdec != "no") {
            reported_ = true;
            return hwdec_verdict::active;
        }
        if (++software_ticks_ < 2)
            return hwdec_verdict::none;
        reported_ = true;
        return hwdec_verdict::software;
    }

    /// Whether the decode path has been reported (the report happens once).
    [[nodiscard]] bool reported() const noexcept { return reported_; }

private:
    bool reported_ = false;
    unsigned software_ticks_ = 0;
};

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

namespace {

// The normal icon node emits the Lucide raster when available. The same measured slot
// gets a built-in mark on cache miss (including async startup) or without SVG support.
class transport_glyph final : public lx::ui::ui_node {
public:
    [[nodiscard]] static lx::ui::element_type_id static_type() {
        static const auto id = lx::ui::next_element_type_id();
        return id;
    }
    [[nodiscard]] lx::ui::element_type_id type() const override { return static_type(); }
    [[nodiscard]] const char* type_name() const override { return "transport glyph"; }

    bool apply(lx::ui::icon glyph) {
        glyph_ = glyph;
        return false; // the icon child damages the slot on glyph or theme change
    }

    void emit(lx::ui::draw_scope& out) const override {
        using namespace lx::ui;
        const auto* image = child_at(0);
        if (!visible() || !image || out.culled(bounds()))
            return;
        const unsigned before = out.emitted();
        image->emit(out);
        if (out.emitted() != before)
            return;

        const auto b = bounds();
        const int side = std::min({b.width, b.height, static_cast<int>(std::lround(ui_rem_px()))});
        const int x0 = b.x + (b.width - side) / 2;
        const int y0 = b.y + (b.height - side) / 2;
        quad_style ink{};
        ink.background = active_theme().color(tok::icon);
        const auto draw = [&](int x, int y, int w, int h) {
            const auto edge = [side](int n) { return (n * side + 8) / 16; };
            out.quad({x0 + edge(x), y0 + edge(y), edge(x + w) - edge(x), edge(y + h) - edge(y)},
                     ink);
        };
        if (glyph_ == icon::play) {
            for (int i = 0; i < 6; ++i)
                draw(3 + i * 2, 2 + i, 2, 12 - i * 2);
        } else if (glyph_ == icon::pause) {
            draw(4, 2, 3, 12);
            draw(9, 2, 3, 12);
        } else {
            const bool outward = glyph_ == icon::maximize;
            for (int corner = 0; corner < 4; ++corner) {
                const auto stroke = [&](int x, int y, int w, int h) {
                    draw(corner & 1 ? 16 - x - w : x, corner & 2 ? 16 - y - h : y, w, h);
                };
                stroke(2, outward ? 2 : 5, 5, 2);
                stroke(outward ? 2 : 5, outward ? 4 : 2, 2, 3);
            }
        }
    }

private:
    lx::ui::icon glyph_ = lx::ui::icon::play;
};

[[nodiscard]] lx::ui::child with_transport_fallback(lx::ui::child button, lx::ui::icon glyph) {
    using namespace lx::ui;
    if (!button || button->child_count != 1)
        return button;
    const child wrapped =
        with_children(describe<transport_glyph, icon>(glyph), {button->children, 1});
    return with_children(button, {&wrapped, 1});
}

} // namespace

export namespace lumen::video {

void set_bridge(const player_bridge& b) {
    g_bridge = b;
}
[[nodiscard]] const player_bridge& bridge() {
    return g_bridge;
}

/// User actions also reach the engine. Fullscreen intent must not change the UI until confirmed.
void dispatch_user(lx::ui::reducer_node<player_state, player_action>* host,
                   const player_action& a) {
    if (!host)
        return;
    if (a.kind != action_kind::toggle_fullscreen)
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

    const auto play_glyph = s.playing ? icon::pause : icon::play;
    const auto fs_glyph = s.fullscreen ? icon::minimize : icon::maximize;
    const child play_cell[] = {
        with_transport_fallback(icon_button(play_glyph)
                                    .style(button_style::filled)
                                    .full_width()
                                    .name(play_label(s.playing))
                                    .on_press(press(action_kind::toggle_play))
                                    .key(k_play),
                                play_glyph),
    };
    const child fs_cell[] = {
        with_transport_fallback(icon_button(fs_glyph)
                                    .full_width()
                                    .name(fullscreen_label(s.fullscreen))
                                    .on_press(press(action_kind::toggle_fullscreen))
                                    .key(k_fullscreen),
                                fs_glyph),
    };

    // The bar overlays the video's bottom edge: play/pause, the clock, the seek bar, the
    // volume, fullscreen. Nothing else — the owner's "keep it as simple as possible".
    const child bar[5] = {
        div(style{}.flex_none().w(rems_from_px(52.f)), play_cell),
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
        div(style{}.flex_none().w(rems_from_px(104.f)), fs_cell),
    };
    const child toolbar =
        div(style{}.flex_row().items_center().gap(sp::b16).px(sp::b16).py(sp::b12).bg(
                tok::background),
            bar) |
        keyed(k_toolbar);
    // Above the bar: the video area — deliberately unpainted (elevation::flat backgrounds
    // resolve to no quad at all), because the video renders on the subsurface below this
    // surface and shows through.
    const child rows[] = {div(style{}.flex_grow().min_w(px(0)).min_h(px(0)), {}), toolbar};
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

/// One deadline, with no playback dependency. A held interaction pauses the countdown;
/// when it ends, the user gets a fresh interval in which to make the next move.
class toolbar_idle {
public:
    static constexpr lx::runtime::clock_time delay = 2'000'000'000;

    void configure(bool fullscreen, lx::runtime::clock_time now) {
        fullscreen_ = fullscreen;
        activity(now, false);
    }

    void activity(lx::runtime::clock_time now, bool held) {
        visible_ = true;
        deadline_ = fullscreen_ && !held ? now + delay : 0;
    }

    void expire(lx::runtime::clock_time now, bool held) {
        if (deadline_ == 0 || now < deadline_)
            return;
        deadline_ = 0;
        if (!held)
            visible_ = false;
    }

    [[nodiscard]] bool fullscreen() const { return fullscreen_; }
    [[nodiscard]] bool visible() const { return visible_; }
    [[nodiscard]] lx::runtime::clock_time deadline() const { return deadline_; }

private:
    bool fullscreen_ = false;
    bool visible_ = true;
    lx::runtime::clock_time deadline_ = 0;
};

[[nodiscard]] bool unmodified_player_key(const lx::wayland::key_event& e) {
    using namespace lx::wayland;
    constexpr auto command_modifiers = mod_shift | mod_ctrl | mod_alt | mod_super;
    return !(e.modifiers & command_modifiers); // Caps/Num Lock are not chords.
}

[[nodiscard]] bool fullscreen_shortcut(const lx::wayland::key_event& e) {
    // XKB's Latin-1 keysyms are the character values.
    return e.state == lx::wayland::key_state::pressed && unmodified_player_key(e) &&
           (e.keysym == 'f' || e.keysym == 'F');
}

/// Player-only seat adapter. The host still owns focus, input delivery and normal repeat.
/// Observe raw keys here because the UI key event cannot distinguish a repeat from a press.
class controls_input final : public lx::wayland::seat_handler, private lx::runtime::event_source {
public:
    controls_input(lx::wayland::display& display, lx::wayland::seat_handler& host,
                   lx::wayland::toplevel& toplevel, lx::ui::ui_root& root,
                   lx::runtime::event_loop& loop)
        : display_(display),
          host_(host),
          toplevel_(toplevel),
          root_(root),
          loop_(loop) {
        timer_.set_enabled(false);
        loop_.add_source(&timer_);
        loop_.add_source(this);
        if (auto* seat = display_.default_seat()) {
            for (unsigned i = 0; i < lx::wayland::display::k_max_seats; ++i) {
                if (display_.seat_at(i) != seat)
                    continue;
                seat_slot_ = i;
                seat_name_ = seat->global_name();
                seat->set_handler(this);
                break;
            }
        }
        sync_fullscreen();
    }

    controls_input(const controls_input&) = delete;
    controls_input& operator=(const controls_input&) = delete;

    ~controls_input() override {
        if (auto* seat = display_.seat_at(seat_slot_); seat && seat->global_name() == seat_name_)
            seat->set_handler(&host_);
        loop_.remove_source(this);
        loop_.remove_source(&timer_);
    }

    [[nodiscard]] bool request_fullscreen() {
        sync_fullscreen();
        const bool target = !pending_target_.value_or(confirmed_fullscreen());
        pending_target_ = target;
        ++pending_requests_;
        toplevel_.set_fullscreen(target);
        return target;
    }

private:
    // The loop already dispatches Wayland. Notice a latched configure at that wake, without
    // replacing the host's after-dispatch callback or introducing a poll/periodic wake.
    bool prepare(lx::runtime::clock_time& timeout) override {
        const bool ready = check();
        timeout = ready ? 0 : -1;
        return ready;
    }
    bool check() override {
        return toplevel_.configure_count() != seen_configures_ && player_reducer(root_);
    }
    bool dispatch() override {
        sync_fullscreen();
        return true;
    }

    void sync_fullscreen() {
        const unsigned count = toplevel_.configure_count();
        const unsigned received = count - seen_configures_;
        if (received == 0)
            return;
        auto* reducer = player_reducer(root_);
        if (!reducer)
            return;
        seen_configures_ = count;
        const bool fullscreen = confirmed_fullscreen();
        if (pending_target_) {
            // Requests get untagged configures. Matching state settles a coalesced reply;
            // an earlier opposite configure must not undo the latest in-flight intent.
            if (fullscreen == *pending_target_ || received >= pending_requests_) {
                pending_target_.reset();
                pending_requests_ = 0;
            } else {
                pending_requests_ -= received;
            }
        }
        if (fullscreen == idle_.fullscreen())
            return;
        reducer->dispatch(player_action{action_kind::set_fullscreen, fullscreen ? 1 : 0});
        // The host may still be laying out the new geometry; check hover at expiry.
        idle_.configure(fullscreen, loop_.now());
        apply_idle(toolbar());
    }

    [[nodiscard]] bool confirmed_fullscreen() const {
        return (toplevel_.last_configure().states & lx::wayland::state_fullscreen) != 0;
    }

    [[nodiscard]] lx::ui::ui_node* toolbar() {
        auto* reducer = player_reducer(root_);
        auto* rows = reducer ? reducer->child_at(0) : nullptr;
        if (rows)
            for (unsigned i = 0; i < rows->child_count(); ++i)
                if (auto* n = rows->child_at(i); n && n->key() == k_toolbar)
                    return n;
        return nullptr;
    }

    [[nodiscard]] static bool in_toolbar(const lx::ui::ui_node* bar, const lx::ui::ui_node* n) {
        for (; n; n = n->parent())
            if (n == bar)
                return true;
        return false;
    }

    [[nodiscard]] bool held(const lx::ui::ui_node* bar) {
        if (!bar)
            return false;
        const lx::rect2i b = lx::ui::surface_bounds(*bar);
        const bool hover = pointer_inside_ && pointer_x_ >= b.x && pointer_y_ >= b.y &&
                           pointer_x_ < b.x + b.width && pointer_y_ < b.y + b.height;
        return hover || in_toolbar(bar, root_.pointer().pressed()) ||
               (keyboard_controls_ && root_.focus().focus_visible() &&
                in_toolbar(bar, root_.focus().focused()));
    }

    void set_visible(lx::ui::ui_node* bar, bool visible) {
        if (!bar || bar->visible() == visible)
            return;
        if (!visible && in_toolbar(bar, root_.focus().focused()))
            root_.focus().blur();
        // Visibility excludes the whole subtree from paint, hit testing and tab order.
        // Retaining it lets the first Tab after a hide reach the controls immediately.
        bar->set_visible(visible);
        lx::ui::invalidate_paint(*bar);
    }

    void apply_idle(lx::ui::ui_node* bar) {
        set_visible(bar, idle_.visible());
        const auto due = idle_.deadline();
        if (due != 0)
            timer_.schedule_at(due);
        else
            timer_.set_enabled(false);
    }

    void activity() {
        auto* bar = toolbar();
        idle_.activity(loop_.now(), held(bar));
        apply_idle(bar);
    }

    void expire() {
        sync_fullscreen();
        auto* bar = toolbar();
        idle_.expire(loop_.now(), held(bar));
        apply_idle(bar);
    }

    void on_capabilities(lx::wayland::seat& s, std::uint32_t caps) override {
        host_.on_capabilities(s, caps);
    }

    void on_pointer(lx::wayland::seat& s, const lx::wayland::pointer_frame& f) override {
        using pf = lx::wayland::pointer_frame;
        auto* target = toplevel_.target();
        const bool leaving = (f.mask & pf::has_leave) && !(f.mask & pf::has_enter);
        if (target && leaving && (f.target == target || (!f.target && pointer_inside_))) {
            pointer_inside_ = false;
            // The host routes by target. Recover a targetless leave only when this window
            // owned the pointer, so its coalesced motion and hover are cleared as well.
            auto leave = f;
            leave.target = target;
            host_.on_pointer(s, leave);
            if (touch_id_ < 0)
                root_.pointer_cancel();
            if (idle_.fullscreen() && idle_.visible())
                activity();
            return;
        }
        if (!target || f.target != target) {
            host_.on_pointer(s, f);
            return;
        }
        sync_fullscreen();
        if (!pointer_inside_ || (f.mask & (pf::has_enter | pf::has_motion))) {
            pointer_inside_ = true;
            pointer_x_ = f.x;
            pointer_y_ = f.y;
        }
        // A press that wakes hidden controls must not also activate their old hit targets.
        host_.on_pointer(s, f);
        if ((f.mask & pf::has_button) && f.pressed)
            keyboard_controls_ = false;
        if (idle_.fullscreen() && (f.mask & (pf::has_enter | pf::has_motion | pf::has_button |
                                             pf::has_axis | pf::has_axis_value120)))
            activity();
    }

    void on_keymap(lx::wayland::seat& s) override { host_.on_keymap(s); }

    void on_keyboard_focus(lx::wayland::seat& s, lx::wayland::surface* target, std::uint32_t serial,
                           bool entered) override {
        if (!target || target != toplevel_.target()) {
            host_.on_keyboard_focus(s, target, serial, entered);
            return;
        }
        sync_fullscreen();
        auto* bar = toolbar();
        if (!entered)
            restore_keyboard_focus_ =
                root_.focus().focus_visible() && in_toolbar(bar, root_.focus().focused());
        else if (restore_keyboard_focus_)
            set_visible(bar, true); // the host only restores focus to visible nodes
        host_.on_keyboard_focus(s, target, serial, entered);
        keyboard_controls_ =
            entered && root_.focus().focus_visible() && in_toolbar(bar, root_.focus().focused());
        if (entered)
            restore_keyboard_focus_ = false;
        if (idle_.fullscreen()) {
            if (idle_.visible() || keyboard_controls_)
                activity();
            else
                set_visible(bar, false);
        }
    }

    [[nodiscard]] static bool toolbar_key(std::uint32_t keysym, lx::ui::element_key node) {
        // XKB keysyms recognized by the host: Tab/ISO_Left_Tab, slider arrows/Home/End
        // (including keypad equivalents), or Space/Return on a button.
        if (keysym == 0xff09 || keysym == 0xfe20)
            return true;
        if (node == k_seek || node == k_volume)
            return (keysym >= 0xff50 && keysym <= 0xff54) || keysym == 0xff57 ||
                   (keysym >= 0xff95 && keysym <= 0xff99) || keysym == 0xff9c;
        return keysym == ' ' || keysym == 0xff0d || keysym == 0xff8d;
    }

    void on_key(lx::wayland::seat& s, const lx::wayland::key_event& e) override {
        using lx::wayland::key_state;
        if (space_key_ == e.key) {
            if (e.state == key_state::repeated)
                return;
            space_key_.reset();
        }
        auto* target = toplevel_.target();
        const bool focused = target && s.keyboard_focus() == target;
        if (focused) {
            sync_fullscreen();
            if (idle_.fullscreen())
                set_visible(toolbar(), true); // Tab reaches the shown toolbar immediately
        }
        if (focused && e.keysym == ' ' && e.state == key_state::pressed &&
            unmodified_player_key(e)) {
            space_key_ = e.key;
            // Let the host cancel the previous key's repeat without activating a button.
            host_.on_key(s, {.serial = e.serial,
                             .time_ms = e.time_ms,
                             .key = e.key,
                             .state = key_state::pressed});
            dispatch_user(player_reducer(root_), player_action{action_kind::toggle_play});
            if (idle_.fullscreen())
                activity();
            return;
        }
        host_.on_key(s, e);
        if (focused) {
            const auto* node = root_.focus().focused();
            if (node && e.state != lx::wayland::key_state::released &&
                toolbar_key(e.keysym, node->key()) && in_toolbar(toolbar(), node))
                keyboard_controls_ = root_.focus().focus_visible();
            if (fullscreen_shortcut(e))
                dispatch_user(player_reducer(root_), player_action{action_kind::toggle_fullscreen});
            if (idle_.fullscreen())
                activity();
        }
    }

    void on_modifiers(lx::wayland::seat& s, std::uint32_t mods) override {
        host_.on_modifiers(s, mods);
    }

    void on_repeat_info(lx::wayland::seat& s, std::int32_t rate, std::int32_t delay_ms) override {
        host_.on_repeat_info(s, rate, delay_ms);
    }

    void on_touch(lx::wayland::seat& s, const lx::wayland::touch_event& e) override {
        using kind = lx::wayland::touch_event::kind;
        if (e.type == kind::down && e.target == toplevel_.target() && touch_id_ < 0)
            touch_id_ = e.id;
        const bool active = touch_id_ >= 0 && (e.id == touch_id_ || e.type == kind::cancel) &&
                            (e.type == kind::down || e.type == kind::motion || e.type == kind::up ||
                             e.type == kind::cancel);
        if (active) {
            if (e.type == kind::down)
                keyboard_controls_ = false;
            sync_fullscreen();
        }
        host_.on_touch(s, e);
        if (!active)
            return;
        if (e.type == kind::cancel)
            root_.pointer_cancel();
        if (e.type == kind::up || e.type == kind::cancel)
            touch_id_ = -1;
        if (idle_.fullscreen())
            activity();
    }

    lx::wayland::display& display_;
    lx::wayland::seat_handler& host_;
    lx::wayland::toplevel& toplevel_;
    lx::ui::ui_root& root_;
    lx::runtime::event_loop& loop_;
    unsigned seat_slot_ = lx::wayland::display::k_max_seats;
    std::uint32_t seat_name_ = 0;
    toolbar_idle idle_{};
    lx::runtime::timer_source timer_{0, lx::runtime::task{[this] { expire(); }}, false};
    unsigned seen_configures_ = 0;
    unsigned pending_requests_ = 0;
    std::optional<bool> pending_target_;
    std::optional<std::uint32_t> space_key_;
    std::int32_t touch_id_ = -1;
    bool keyboard_controls_ = false;
    bool restore_keyboard_focus_ = false;
    bool pointer_inside_ = false;
    double pointer_x_ = 0.0;
    double pointer_y_ = 0.0;
};

} // namespace lumen::video
