module;

// xdg-desktop-portal-lumen's interactive surfaces (design-app-compat-capture E.2), drawn
// as lx.ui trees on lx.ui.host surfaces (ADR-010 Phase 5 P5-9) on the overlay's own
// lx.wayland.client connection — the capture machinery stays on `desktop`'s raw one —
// with wlr-layer-shell overlay surfaces and exclusive keyboard focus:
//
//   - select: one surface per output showing the frozen capture dimmed. Drag to select an
//     area (it shows undimmed, with a border), click to take that output, Enter for every
//     output, Escape or a right click to cancel.
//   - pick: the same frozen backdrop; a swatch with the colour under the pointer follows it,
//     a click picks that colour (read from the capture at the output's own resolution).
//   - choose: a list (the ScreenCast source chooser, the Screenshot window target):
//     Up/Down/Home/End or the pointer to choose, Enter or a click to accept, Escape to
//     decline.
//
// The backdrop is the capture as an atlas tile drawn 1:1, a dim quad over it; the selection
// shows it undimmed through a clipped second child, the pick's swatch and the hint pill are
// literal boxes. A change re-describes; the engine's damage ledger repaints only what
// moved. The surfaces sit on the automatic client tier like every view's.

// Bodies of `:overlay`. See overlay.cppm for the model.

#include <stdint.h>

#include <errno.h>

#include <poll.h>
#include <unistd.h>

export module lx.portal:overlay;

import std;

import lx.foundation;
import lx.gfx;
import lx.layout;
import lx.runtime;
import lx.text;
import lx.ui;
import lx.ui.host;
import lx.wayland.client;
import :compose;
import :chooser;
import :desktop;

import lx.trace;
import lx.shell;
export namespace lx::portal {

struct overlay_result {
    enum class kind : unsigned char { pending, cancelled, area, output, all, colour, choice, failed };
    kind what = kind::pending;
    lx::rect2i area{};       // area: layout rect
    int output = -1;         // output: index into the shots
    std::uint32_t colour = 0; // colour: 0xFFRRGGBB
    int choice = -1;         // choice: index into the entries
    const char* reason = ""; // failed: why
};

class overlay {
public:
    explicit overlay(desktop& d);
    ~overlay();
    overlay(const overlay&) = delete;
    overlay& operator=(const overlay&) = delete;

    /// Area / output / everything over the frozen `shots` (kept alive by the caller).
    [[nodiscard]] lx::result<void> start_select(std::span<const output_shot> shots);
    /// A colour from the frozen `shots`.
    [[nodiscard]] lx::result<void> start_pick(std::span<const output_shot> shots);
    /// One of `entries` under `heading`.
    [[nodiscard]] lx::result<void> start_choose(std::vector<chooser_entry> entries, std::string heading);

    /// A row's stable identity for the tree's callbacks.
    struct row_ref {
        overlay* self = nullptr;
        int entry = -1;
    };
    /// One surface: a backdrop view (`output` into the shots) or the chooser (-1).
    struct view {
        overlay* owner = nullptr;
        int output = -1;
        lx::ui::host::surface surface{};
        lx::ui::host::layer_role role{};
        bool dirty = true;
        /// The chooser's rows' callback identities (the retained nodes hold them).
        row_ref rows[10]{};
        /// The backdrop, composed once at the surface's pixel size, its atlas tile and
        /// the tile's RGBA bytes (re-encoded only when the size changes).
        image composed{};
        std::vector<std::uint8_t> rgba{};
        int tile_w = 0;
        int tile_h = 0;
        lx::gfx::atlas_tile_id tile{};
    };

    /// After events were dispatched: re-describes what changed and runs the views' frame
    /// loops.
    void update();
    /// The overlay's own event loop step: flushes and dispatches the ui connection (and,
    /// with `timeout_ms` ≥ 0, waits on it and `desktop`'s fd together — the chooser's
    /// drive). False when a connection broke.
    [[nodiscard]] bool pump(int timeout_ms);
    /// The ui connection's fd for a caller's poll set (-1: none); `pump_ui` flushes and
    /// dispatches it (false: broken).
    [[nodiscard]] int ui_fd() const;
    [[nodiscard]] bool pump_ui();
    [[nodiscard]] bool done() const { return result_.what != overlay_result::kind::pending; }
    [[nodiscard]] const overlay_result& result() const { return result_; }

private:
    enum class mode : unsigned char { none, select, pick, choose };
    friend class overlay_root_node;
    friend lx::ui::child overlay_describe(lx::ui::build_context& ctx);

    [[nodiscard]] lx::result<void> start_ui();
    [[nodiscard]] unsigned slot_of(const std::string& output_name) const;
    [[nodiscard]] lx::result<void> add_view(int output_index);
    void finish(overlay_result r);
    [[nodiscard]] lx::ui::child build_ui(view& v);
    [[nodiscard]] lx::gfx::atlas_tile_id backdrop_tile(view& v);
    [[nodiscard]] lx::rect2i hint_box(const view& v) const;
    [[nodiscard]] bool swatch_box(const view& v, lx::rect2i& box) const;
    [[nodiscard]] const char* hint_text() const;
    void pointer_moved();
    void button(unsigned code, bool pressed);
    void key(unsigned code);
    void mark_all_dirty();
    void on_root_key(view& v, const lx::ui::key_event& e);
    void on_root_pointer(view& v, const lx::ui::pointer_event& e);
    void on_root_hover(view& v, bool hovered);
    void on_row_hover(const row_ref& ref, bool hovered);
    void on_row_event(const row_ref& ref, const lx::ui::pointer_event& e);
    void on_key_focus(view& v);

    desktop& desktop_;
    mode mode_ = mode::none;
    std::span<const output_shot> shots_{};
    std::vector<std::unique_ptr<view>> views_;
    overlay_result result_{};

    /// The overlay's own connection and UI context (started at the first start_*).
    lx::wayland::display client_{};
    lx::runtime::event_loop ui_loop_{};
    lx::ui::host::context ui_{};
    bool ui_started_ = false;

    // The pointer, in layout coordinates (the shot's logical rect offsets the surface's).
    view* pointer_view_ = nullptr;
    double gx_ = 0, gy_ = 0; // pointer, layout coordinates
    bool pointer_known_ = false;
    bool pressed_ = false;
    bool dragging_ = false;
    double press_x_ = 0, press_y_ = 0;
    // Selection (layout, logical): empty when none.
    double sel_x0_ = 0, sel_y0_ = 0, sel_x1_ = 0, sel_y1_ = 0;
    bool has_sel_ = false;

    // Chooser.
    std::vector<chooser_entry> entries_;
    std::string heading_;
    int selected_ = 0;
    int top_ = 0;
};

} // namespace lx::portal

namespace lx::portal {

namespace {

// evdev codes (linux/input-event-codes.h); the engine's key_event carries xkb's (evdev+8).
constexpr unsigned k_key_esc = 1, k_key_tab = 15, k_key_enter = 28, k_key_kpenter = 96;
constexpr unsigned k_key_home = 102, k_key_up = 103, k_key_pageup = 104, k_key_end = 107;
constexpr unsigned k_key_down = 108, k_key_pagedown = 109;
constexpr unsigned k_btn_left = 0x110, k_btn_right = 0x111;

constexpr std::uint32_t k_border = 0xFFFFFFFFu;
constexpr std::uint32_t k_box = 0xFF202024u;
constexpr std::uint32_t k_row_selected = 0xFF2F5C9Cu;
/// The dim over the backdrop: the capture's channels at 140/256 — a black quad at alpha
/// 115/255 multiplies by 0.549 (the canvas multiplied by 0.547; within one step of a step).
constexpr std::uint32_t k_dim_quad = 0x73000000u;

constexpr std::uint32_t k_text = 0xFFEEEEEEu;
constexpr std::uint32_t k_text_dim = 0xFFA0A0A6u;
constexpr lx::text::font_desc k_font{"Sans", 10.5f, lx::text::weight::normal, lx::text::style::normal};
constexpr lx::text::font_desc k_font_bold{"Sans", 11.f, lx::text::weight::bold, lx::text::style::normal};
constexpr lx::text::font_desc k_font_small{"Sans", 9.f, lx::text::weight::normal, lx::text::style::normal};

constexpr int k_list_width = 560;
constexpr int k_list_head = 44;
constexpr int k_list_row = 40;
constexpr int k_list_foot = 30;
constexpr int k_list_rows = 10;

constexpr lx::trace::category log_overlay{"portal.overlay"};

overlay* g_describing = nullptr;
overlay::view* g_describing_view = nullptr;
struct describing_guard {
    describing_guard(overlay* o, overlay::view* v)
        : previous_{g_describing}, previous_view_{g_describing_view} {
        g_describing = o;
        g_describing_view = v;
    }
    ~describing_guard() {
        g_describing = previous_;
        g_describing_view = previous_view_;
    }
    describing_guard(const describing_guard&) = delete;
    describing_guard& operator=(const describing_guard&) = delete;

private:
    overlay* previous_;
    overlay::view* previous_view_;
};

[[nodiscard]] lx::ui::style at(lx::rect2i r) {
    return lx::ui::style{}
        .absolute()
        .top(lx::layout::px(static_cast<float>(r.y)))
        .left(lx::layout::px(static_cast<float>(r.x)))
        .w(lx::layout::px(static_cast<float>(r.width)))
        .h(lx::layout::px(static_cast<float>(r.height)));
}

[[nodiscard]] lx::ui::quad_style fill_quad(std::uint32_t argb, float radius = 0.f) {
    lx::ui::quad_style q{};
    q.background = lx::color::rgb(static_cast<float>((argb >> 16) & 0xFF) / 255.f,
                                  static_cast<float>((argb >> 8) & 0xFF) / 255.f,
                                  static_cast<float>(argb & 0xFF) / 255.f,
                                  static_cast<float>((argb >> 24) & 0xFF) / 255.f);
    if (radius > 0.f)
        for (float& r : q.corner_radii)
            r = radius;
    return q;
}

[[nodiscard]] lx::ui::child overlay_text(const char* text, std::uint32_t argb,
                                         const lx::text::font_desc& font, lx::ui::element_key key,
                                         lx::text::text_align align = lx::text::text_align::start) {
    lx::ui::text_block_props t{};
    t.text = text;
    t.font = font;
    t.color = lx::color::rgb(static_cast<float>((argb >> 16) & 0xFF) / 255.f,
                             static_cast<float>((argb >> 8) & 0xFF) / 255.f,
                             static_cast<float>(argb & 0xFF) / 255.f, 1.f);
    t.wrap = lx::text::text_wrap::none;
    t.align = align;
    t.context = lx::ui::active_ui_resources().text;
    return lx::ui::text_block(t, key);
}

/// The dimmed capture as a sprite over `device` (the surface's pixel size) — whether the
/// tile is that size or a downscaled stand-in for it. `lx::ui::image` draws pixel-exactly and
/// at the tile's own size, which is what a picture wants and what a backdrop must not do.
[[nodiscard]] lx::ui::child backdrop_image(lx::ui::host::surface& surface,
                                           lx::gfx::atlas_tile_id tile, lx::size2i device,
                                           lx::ui::element_key key) {
    lx::ui::image_props p{};
    p.atlas = &surface.atlas();
    p.tile = tile;
    p.pixel_exact = false; // scaled to its bounds
    lx::ui::style box = lx::ui::style{}
                            .absolute()
                            .top(lx::layout::px(0.f))
                            .left(lx::layout::px(0.f))
                            .w(lx::layout::px(static_cast<float>(device.width)))
                            .h(lx::layout::px(static_cast<float>(device.height)));
    const lx::ui::child content =
        lx::ui::describe<lx::ui::image_node, lx::ui::image_props>(p, key);
    const lx::ui::child one[1] = {content};
    lx::shell::shell_box_props b{};
    b.control.layout = box;
    // The key belongs to the sprite inside, not the wrapper: the reconciler matches it
    // there across frames, and the wrapper is anonymous.
    return lx::shell::shell_box(b, one);
}

[[nodiscard]] lx::ui::child overlay_box(lx::ui::style layout, lx::ui::quad_style quad,
                                        std::span<const lx::ui::child> children,
                                        lx::ui::element_key key) {
    lx::shell::shell_box_props p{};
    p.control.layout = layout;
    p.rest = quad;
    return lx::shell::shell_box(p, children, key);
}

} // namespace

// ── The describing function and the root node (friends of `overlay`) ─────────

lx::ui::child overlay_describe(lx::ui::build_context&) {
    if (!g_describing)
        return nullptr;
    return g_describing->build_ui(*g_describing_view);
}

/// The root: focusable (the exclusive keyboard's keys are its), interactive (the pointer's
/// fallback over what no row took), the crosshair over the backdrops.
struct overlay_root_props {
    lx::shell::shell_box_props box{};
    overlay* self = nullptr;
    overlay::view* view_ptr = nullptr;
};

class overlay_root_node final : public lx::shell::shell_box_node {
public:
    [[nodiscard]] static lx::ui::element_type_id static_type() {
        static const lx::ui::element_type_id id = lx::ui::next_element_type_id();
        return id;
    }
    [[nodiscard]] lx::ui::element_type_id type() const override { return static_type(); }
    [[nodiscard]] const char* type_name() const override { return "overlay_root"; }

    bool apply(const overlay_root_props& p) {
        self_ = p.self;
        view_ = p.view_ptr;
        return lx::shell::shell_box_node::apply(p.box);
    }

    [[nodiscard]] lx::ui::cursor_style cursor() const override {
        return self_ && view_ && view_->output >= 0 ? lx::ui::cursor_style::crosshair
                                                   : lx::shell::shell_box_node::cursor();
    }

    bool on_focus_key(lx::ui::key_event event, lx::ui::focus_manager& focus) override {
        (void)focus;
        if (self_ && view_)
            self_->on_root_key(*view_, event);
        return true; // the overlay owns every key while it has the keyboard
    }

    bool on_pointer(const lx::ui::pointer_event& e) override {
        if (self_ && view_)
            self_->on_root_pointer(*view_, e);
        return lx::shell::shell_box_node::on_pointer(e);
    }

private:
    overlay* self_ = nullptr;
    overlay::view* view_ = nullptr;
};

// ── The engine's start and the views ─────────────────────────────────────────

overlay::overlay(desktop& d) : desktop_{d} {}

lx::result<void> overlay::start_ui() {
    if (ui_started_)
        return {};
    if (auto connected = client_.connect({}); !connected) {
        log_overlay.error(connected.get_error());
        return connected.get_error();
    }
    if (auto started = ui_.start(client_, ui_loop_, {}); !started) {
        log_overlay.error(started.get_error());
        return started.get_error();
    }
    // The outputs' names the views' slots need (and a first drain of the socket).
    if (auto rt = client_.roundtrip(); !rt) {
        log_overlay.error(rt.get_error());
        return rt.get_error();
    }
    ui_started_ = true;
    return {};
}

unsigned overlay::slot_of(const std::string& output_name) const {
    const unsigned n = client_.output_count();
    for (unsigned i = 0; i < n; ++i)
        if (const lx::wayland::output* o = client_.output_at(i);
            o && std::strcmp(o->info().name, output_name.c_str()) == 0)
            return i;
    return ~0u;
}

lx::result<void> overlay::add_view(int output_index) {
    auto v = std::make_unique<view>();
    v->owner = this;
    v->output = output_index;
    lx::ui::host::surface_options so{};
    so.describe = &overlay_describe;
    if (output_index >= 0) {
        // The output's size: the configure names it (anchored to all edges); the shot's
        // logical rect is the fallback.
        const lx::rect2i& lr = shots_[static_cast<std::size_t>(output_index)].logical;
        so.size = {lr.width, lr.height};
    } else {
        const int rows = std::min<int>(k_list_rows, static_cast<int>(entries_.size()));
        so.size = {k_list_width, k_list_head + rows * k_list_row + k_list_foot};
    }
    so.frame_records = false;
    if (auto made = v->surface.create(ui_, so); !made) {
        log_overlay.error(made.get_error());
        return made.get_error();
    }
    lx::ui::host::layer_role_options lo{};
    lo.layer.level = lx::wayland::layer::overlay;
    lo.layer.name_space = "lumen-portal";
    lo.keyboard = lx::wayland::keyboard_interactivity::exclusive;
    lo.size = so.size;
    if (output_index >= 0) {
        lo.layer.output_slot = slot_of(shots_[static_cast<std::size_t>(output_index)].name);
        lo.anchor = lx::wayland::anchor_top | lx::wayland::anchor_bottom |
                    lx::wayland::anchor_left | lx::wayland::anchor_right;
        lo.exclusive_zone = -1;
    }
    if (auto made = v->role.create(v->surface, lo); !made) {
        log_overlay.error(made.get_error());
        v->surface.destroy();
        return made.get_error();
    }
    v->role.set_closed_handler(
        [](void* user) {
            // An output went (or the compositor dropped the overlay): nothing sensible to
            // finish with.
            static_cast<view*>(user)->owner->finish(
                {.what = overlay_result::kind::failed,
                 .reason = "overlay closed by the compositor"});
        },
        v.get());
    // The identity lives on the (heap-stable) view; the surface's keyboard-focus handler
    // focuses the root when the exclusive keyboard arrives.
    v->surface.set_keyboard_focus_handler(
        [](bool entered, void* user) {
            view& v = *static_cast<view*>(user);
            if (entered)
                v.owner->on_key_focus(v);
        },
        v.get());
    // The pointer's raw positions (surface coordinates): the pick's swatch follows them,
    // the selection's drag measures from them; the tree's hover handles the rest.
    v->surface.set_pointer_observer(
        [](const lx::wayland::pointer_frame& f, void* user) {
            view& v = *static_cast<view*>(user);
            overlay& o = *v.owner;
            using pf = lx::wayland::pointer_frame;
            if (f.mask & (pf::has_enter | pf::has_motion)) {
                o.pointer_view_ = &v;
                if (v.output >= 0 && v.output < static_cast<int>(o.shots_.size())) {
                    const lx::rect2i& r = o.shots_[static_cast<std::size_t>(v.output)].logical;
                    o.gx_ = r.x + f.x;
                    o.gy_ = r.y + f.y;
                } else {
                    o.gx_ = f.x;
                    o.gy_ = f.y;
                }
                o.pointer_known_ = true;
                o.pointer_moved();
            } else if (f.mask & pf::has_leave && &v == o.pointer_view_ && !o.pressed_) {
                o.pointer_view_ = nullptr;
                o.pointer_known_ = false;
                o.mark_all_dirty();
            }
        },
        v.get());
    if (auto shown = v->surface.show(); !shown) {
        log_overlay.error(shown.get_error());
        v->role.destroy();
        v->surface.destroy();
        return shown.get_error();
    }
    views_.push_back(std::move(v));
    return {};
}

lx::result<void> overlay::start_select(std::span<const output_shot> shots) {
    shots_ = shots;
    mode_ = mode::select;
    if (auto r = start_ui(); !r.ok())
        return r;
    for (std::size_t i = 0; i < shots.size(); ++i)
        if (auto r = add_view(static_cast<int>(i)); !r.ok())
            return r;
    return {};
}

lx::result<void> overlay::start_pick(std::span<const output_shot> shots) {
    shots_ = shots;
    mode_ = mode::pick;
    if (auto r = start_ui(); !r.ok())
        return r;
    for (std::size_t i = 0; i < shots.size(); ++i)
        if (auto r = add_view(static_cast<int>(i)); !r.ok())
            return r;
    return {};
}

lx::result<void> overlay::start_choose(std::vector<chooser_entry> entries, std::string heading) {
    if (entries.empty())
        return lx::invalid_argument("nothing to choose from");
    entries_ = std::move(entries);
    heading_ = std::move(heading);
    mode_ = mode::choose;
    if (auto r = start_ui(); !r.ok())
        return r;
    if (auto r = add_view(-1); !r.ok())
        return r;
    return {};
}

void overlay::finish(overlay_result r) {
    if (done())
        return;
    result_ = r;
    log_overlay.debug("overlay result {}", static_cast<int>(r.what));
}

void overlay::mark_all_dirty() {
    for (auto& v : views_)
        v->dirty = true;
}

// ── Input (the tree forwards it; the same state machine as ever) ─────────────

void overlay::on_key_focus(view& v) {
    // The tree's keys are the focused node's: the root takes the keyboard (programmatic —
    // no ring), as the launcher's does.
    if (lx::ui::ui_node* tree = v.surface.valid() ? v.surface.root().tree() : nullptr)
        (void)v.surface.root().focus().focus(*tree, lx::ui::focus_cause::programmatic);
}

void overlay::on_root_pointer(view& v, const lx::ui::pointer_event& e) {
    pointer_view_ = &v;
    // Surface coordinates → layout coordinates.
    if (v.output >= 0 && v.output < static_cast<int>(shots_.size())) {
        const lx::rect2i& r = shots_[static_cast<std::size_t>(v.output)].logical;
        gx_ = r.x + e.at.x;
        gy_ = r.y + e.at.y;
    } else {
        gx_ = e.at.x;
        gy_ = e.at.y;
    }
    pointer_known_ = true;
    if (e.kind == lx::ui::pointer_kind::press || e.kind == lx::ui::pointer_kind::release) {
        button(e.button == lx::ui::mouse_button::left ? k_btn_left : k_btn_right,
               e.kind == lx::ui::pointer_kind::press);
        return;
    }
    if (e.kind == lx::ui::pointer_kind::drag) {
        pointer_moved();
        return;
    }
    if (e.kind == lx::ui::pointer_kind::wheel && mode_ == mode::choose && e.dy != 0.f)
        key(e.dy > 0.f ? k_key_down : k_key_up);
}

void overlay::on_root_key(view& v, const lx::ui::key_event& e) {
    (void)v;
    if (!e.pressed)
        return;
    key(e.keycode - 8); // xkb keycode → evdev
}

void overlay::pointer_moved() {
    if (mode_ == mode::select) {
        if (pressed_) {
            if (!dragging_ && (std::fabs(gx_ - press_x_) >= 3.0 || std::fabs(gy_ - press_y_) >= 3.0))
                dragging_ = true;
            if (dragging_) {
                sel_x0_ = std::min(press_x_, gx_);
                sel_y0_ = std::min(press_y_, gy_);
                sel_x1_ = std::max(press_x_, gx_);
                sel_y1_ = std::max(press_y_, gy_);
                has_sel_ = true;
                mark_all_dirty();
            }
        }
    } else if (mode_ == mode::pick) {
        mark_all_dirty();
    }
}

void overlay::button(unsigned code, bool pressed) {
    if (done())
        return;
    if (code == k_btn_right && pressed && mode_ != mode::choose) {
        finish({.what = overlay_result::kind::cancelled});
        return;
    }
    if (code != k_btn_left)
        return;
    if (mode_ == mode::select) {
        if (pressed) {
            pressed_ = true;
            dragging_ = false;
            press_x_ = gx_;
            press_y_ = gy_;
            return;
        }
        if (!pressed_)
            return;
        pressed_ = false;
        if (dragging_) {
            // Corners rounded to the nearest layout pixel: the area is the distance dragged.
            const int x0 = static_cast<int>(std::lround(sel_x0_)),
                      y0 = static_cast<int>(std::lround(sel_y0_));
            const int x1 = static_cast<int>(std::lround(sel_x1_)),
                      y1 = static_cast<int>(std::lround(sel_y1_));
            if (x1 > x0 && y1 > y0) {
                finish({.what = overlay_result::kind::area, .area = {x0, y0, x1 - x0, y1 - y0}});
                return;
            }
        }
        const int o = shot_at(shots_, gx_, gy_);
        if (o >= 0)
            finish({.what = overlay_result::kind::output, .output = o});
        return;
    }
    if (mode_ == mode::pick) {
        if (!pressed)
            return;
        std::uint32_t c = 0;
        if (colour_at(shots_, gx_, gy_, c))
            finish({.what = overlay_result::kind::colour, .colour = c});
        return;
    }
}

void overlay::key(unsigned code) {
    if (done())
        return;
    if (code == k_key_esc) {
        finish({.what = overlay_result::kind::cancelled});
        return;
    }
    if (mode_ == mode::select && (code == k_key_enter || code == k_key_kpenter)) {
        finish({.what = overlay_result::kind::all});
        return;
    }
    if (mode_ != mode::choose)
        return;
    const int n = static_cast<int>(entries_.size());
    int s = selected_;
    switch (code) {
    case k_key_enter:
    case k_key_kpenter: finish({.what = overlay_result::kind::choice, .choice = selected_}); return;
    case k_key_up: s = s > 0 ? s - 1 : 0; break;
    case k_key_down:
    case k_key_tab: s = s + 1 < n ? s + 1 : n - 1; break;
    case k_key_home: s = 0; break;
    case k_key_end: s = n - 1; break;
    case k_key_pageup: s = std::max(0, s - k_list_rows); break;
    case k_key_pagedown: s = std::min(n - 1, s + k_list_rows); break;
    default: return;
    }
    if (s != selected_) {
        selected_ = s;
        if (selected_ < top_)
            top_ = selected_;
        if (selected_ >= top_ + k_list_rows)
            top_ = selected_ - k_list_rows + 1;
        mark_all_dirty();
    }
}

void overlay::on_row_hover(const row_ref& ref, bool hovered) {
    if (mode_ != mode::choose || !hovered || ref.entry < 0)
        return;
    if (ref.entry >= static_cast<int>(entries_.size()) || ref.entry == selected_)
        return;
    selected_ = ref.entry;
    mark_all_dirty();
}

void overlay::on_row_event(const row_ref& ref, const lx::ui::pointer_event& e) {
    if (mode_ != mode::choose || e.kind != lx::ui::pointer_kind::release)
        return;
    if (ref.entry < 0 || ref.entry >= static_cast<int>(entries_.size()))
        return;
    finish({.what = overlay_result::kind::choice, .choice = ref.entry});
}

// ── The tree ─────────────────────────────────────────────────────────────────

const char* overlay::hint_text() const {
    return mode_ == mode::select
               ? "Drag to select an area  \xC2\xB7  click a screen  \xC2\xB7  Enter: all "
                 "screens  \xC2\xB7  Esc: cancel"
               : "Click to pick a colour  \xC2\xB7  Esc: cancel";
}

lx::gfx::atlas_tile_id overlay::backdrop_tile(view& v) {
    const output_shot& shot = shots_[static_cast<std::size_t>(v.output)];
    const lx::size2i device = v.surface.valid() ? v.surface.buffer_size() : lx::size2i{};
    if (device.width <= 0 || device.height <= 0 || shot.pixels.empty())
        return {};
    lx::gfx::atlas_tile place{};
    if (v.tile.valid() && v.tile_w == device.width && v.tile_h == device.height &&
        v.surface.atlas().lookup(v.tile, place))
        return v.tile; // composed and encoded already, still in the atlas
    // The capture composed once, at the surface's pixel size (it shows pixel for pixel).
    v.composed = compose(shots_, shot.logical,
                         static_cast<double>(device.width) / static_cast<double>(v.surface.logical_size().width));
    if (v.composed.empty()) {
        log_overlay.info("DEBUG tile: the capture composed to nothing");
        return {};
    }
    // The atlas caps an RGBA page at 2048², and a 4K output composes past it. That used to
    // end the overlay — "overlay backdrop" failed, and the whole interactive screenshot with
    // it — though 3840×2160 is the ordinary case on the displays this runs on. The tile is
    // downscaled until it fits and the sprite is stretched over the surface instead: the
    // backdrop is dimmed and sits behind a selection, so it can be softer than the output.
    if (v.composed.width > static_cast<int>(lx::gfx::k_atlas_page_max) ||
        v.composed.height > static_cast<int>(lx::gfx::k_atlas_page_max)) {
        const double fit = static_cast<double>(lx::gfx::k_atlas_page_max) /
                           static_cast<double>(std::max(v.composed.width, v.composed.height));
        const int w = std::max(1, static_cast<int>(std::lround(v.composed.width * fit)));
        const int h = std::max(1, static_cast<int>(std::lround(v.composed.height * fit)));
        const image full = std::move(v.composed);
        v.composed.allocate(w, h);
        // Box filter: each target pixel is the mean of the source pixels it covers, so an
        // edge stays visible rather than being dropped by point sampling.
        for (int y = 0; y < h; ++y) {
            const int sy0 = static_cast<int>(static_cast<long long>(y) * full.height / h);
            const int sy1 =
                std::max(sy0 + 1, static_cast<int>(static_cast<long long>(y + 1) * full.height / h));
            for (int x = 0; x < w; ++x) {
                const int sx0 = static_cast<int>(static_cast<long long>(x) * full.width / w);
                const int sx1 = std::max(
                    sx0 + 1, static_cast<int>(static_cast<long long>(x + 1) * full.width / w));
                std::uint32_t r = 0, g = 0, b = 0, a = 0, count = 0;
                for (int sy = sy0; sy < sy1 && sy < full.height; ++sy)
                    for (int sx = sx0; sx < sx1 && sx < full.width; ++sx) {
                        const std::uint32_t c = full.at(sx, sy);
                        r += (c >> 16) & 0xFFu;
                        g += (c >> 8) & 0xFFu;
                        b += c & 0xFFu;
                        a += (c >> 24) & 0xFFu;
                        ++count;
                    }
                count = count ? count : 1;
                v.composed.pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                  static_cast<std::size_t>(x)] =
                    ((a / count) << 24) | ((r / count) << 16) | ((g / count) << 8) | (b / count);
            }
        }
    }
    v.tile_w = device.width;
    v.tile_h = device.height;
    const std::size_t n = static_cast<std::size_t>(v.composed.width) *
                          static_cast<std::size_t>(v.composed.height);
    v.rgba.resize(n * 4);
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t px = v.composed.pixels[i];
        v.rgba[i * 4 + 0] = static_cast<std::uint8_t>((px >> 16) & 0xFF);
        v.rgba[i * 4 + 1] = static_cast<std::uint8_t>((px >> 8) & 0xFF);
        v.rgba[i * 4 + 2] = static_cast<std::uint8_t>(px & 0xFF);
        v.rgba[i * 4 + 3] = static_cast<std::uint8_t>((px >> 24) & 0xFF);
    }
    auto made = v.surface.atlas().insert(
        lx::gfx::atlas_format::rgba8, static_cast<unsigned>(v.composed.width),
        static_cast<unsigned>(v.composed.height), std::span<const std::uint8_t>{v.rgba},
        static_cast<unsigned>(v.composed.width * 4));
    if (!made) {
        log_overlay.info("DEBUG tile: atlas insert failed: {}", made.error().message);
        return {};
    }
    v.tile = made.value();
    return v.tile;
}

lx::rect2i overlay::hint_box(const view& v) const {
    lx::text::shaped_line line{};
    const int tw = lx::text::shape_line(hint_text(), k_font, line) ? line.width_px : 0;
    const int w = v.surface.valid() ? v.surface.logical_size().width : 0;
    return {(w - (tw + 32)) / 2, 48, tw + 32, 34};
}

bool overlay::swatch_box(const view& v, lx::rect2i& box) const {
    if (mode_ != mode::pick || !pointer_known_ || pointer_view_ != &v || v.output < 0)
        return false;
    // 132×30 logical, right of and below the pointer, flipped at the output's edges.
    const lx::rect2i& lr = shots_[static_cast<std::size_t>(v.output)].logical;
    const int sw = 132, sh = 30;
    const int w = v.surface.valid() ? v.surface.logical_size().width : 0;
    const int h = v.surface.valid() ? v.surface.logical_size().height : 0;
    double x = gx_ - lr.x + 18, y = gy_ - lr.y + 18;
    if (x + sw > w)
        x = gx_ - lr.x - 18 - sw;
    if (y + sh > h)
        y = gy_ - lr.y - 18 - sh;
    box = {static_cast<int>(std::floor(x)), static_cast<int>(std::floor(y)), sw, sh};
    return true;
}

lx::ui::child overlay::build_ui(view& v) {
    const lx::size2i logical = v.surface.valid() ? v.surface.logical_size() : lx::size2i{};
    const lx::rect2i whole{0, 0, logical.width, logical.height};
    const lx::size2i device = v.surface.valid() ? v.surface.buffer_size() : lx::size2i{};
    lx::ui::child kids[10];
    unsigned n = 0;

    if (v.output >= 0) {
        // The frozen capture, dimmed; the selection area shows it undimmed, bordered.
        const lx::gfx::atlas_tile_id tile = backdrop_tile(v);
        if (!tile.valid()) {
            finish({.what = overlay_result::kind::failed, .reason = "overlay backdrop"});
            return nullptr;
        }
        // Stretched over the whole surface rather than drawn 1:1: a downscaled tile (a 4K
        // output, above the atlas's 2048 px page) has to cover the same area as a full-size
        // one, and `composed` is what says which it is.
        kids[n++] = backdrop_image(v.surface, tile, device, 0xA001u);
        kids[n++] = overlay_box(at(whole), fill_quad(k_dim_quad), {}, 0xA002u);

        if (mode_ == mode::select && has_sel_) {
            const lx::rect2i& lr = shots_[static_cast<std::size_t>(v.output)].logical;
            const lx::rect2i sel{
                static_cast<int>(std::lround(sel_x0_)) - lr.x,
                static_cast<int>(std::lround(sel_y0_)) - lr.y,
                static_cast<int>(std::lround(sel_x1_ - sel_x0_)),
                static_cast<int>(std::lround(sel_y1_ - sel_y0_))};
            if (sel.width > 0 && sel.height > 0) {
                // The bright capture inside the selection: the same tile in a clipped box,
                // an inner box at the selection's negated origin carrying the image, so its
                // pixels line up 1:1 with the surface's.
                lx::ui::child img[1] = {backdrop_image(v.surface, tile, device, 0xA003u)};
                lx::shell::shell_box_props inner_box{};
                inner_box.control.layout = at({-sel.x, -sel.y, logical.width, logical.height});
                lx::ui::child inner[1] = {lx::shell::shell_box(inner_box, img, 0xA004u)};
                lx::shell::shell_box_props clip_box{};
                clip_box.control.layout = at(sel).overflow_hidden();
                kids[n++] = lx::shell::shell_box(clip_box, inner, 0xA005u);
                constexpr int b = 2;
                kids[n++] = overlay_box(at({sel.x, sel.y, sel.width, b}), fill_quad(k_border), {}, 0xA006u);
                kids[n++] = overlay_box(at({sel.x, sel.y + sel.height - b, sel.width, b}),
                                        fill_quad(k_border), {}, 0xA007u);
                kids[n++] = overlay_box(at({sel.x, sel.y, b, sel.height}), fill_quad(k_border), {}, 0xA008u);
                kids[n++] = overlay_box(at({sel.x + sel.width - b, sel.y, b, sel.height}),
                                        fill_quad(k_border), {}, 0xA009u);
            }
        }

        const lx::rect2i hint = hint_box(v);
        if (hint.width > 0) {
            lx::ui::child line[1] = {overlay_text(hint_text(), k_text, k_font, 0xA009u)};
            kids[n++] = overlay_box(at(hint).flex_row().items_center().justify_center(),
                                    fill_quad(k_box), line, 0xA00Au);
        }

        if (mode_ == mode::pick) {
            lx::rect2i box{};
            std::uint32_t c = 0;
            if (swatch_box(v, box) && colour_at(shots_, gx_, gy_, c)) {
                char hex[16];
                *std::format_to_n(hex, sizeof(hex) - 1, "#{:02X}{:02X}{:02X}", (c >> 16) & 0xFFu,
                                  (c >> 8) & 0xFFu, c & 0xFFu).out = '\0';
                lx::ui::child parts[2];
                unsigned p = 0;
                parts[p++] = overlay_box(at({4, 4, 22, 22}), fill_quad(0xFF000000u | (c & 0xFFFFFFu)),
                                         {}, 0xA00Bu);
                parts[p++] = overlay_text(hex, k_text, k_font, 0xA00Cu);
                kids[n++] = overlay_box(at(box).flex_row().items_center(), fill_quad(k_box),
                                        {parts, p}, 0xA00Du);
            }
        }
    } else {
        // The chooser.
        lx::ui::child head[1] = {overlay_text(heading_.c_str(), k_text, k_font_bold, 0xA010u)};
        kids[n++] = overlay_box(at({16, 0, logical.width - 32, k_list_head}), {}, head, 0xA011u);
        const int count = static_cast<int>(entries_.size());
        for (int i = top_; i < count && i < top_ + k_list_rows; ++i) {
            const chooser_entry& e = entries_[static_cast<std::size_t>(i)];
            const int y = k_list_head + (i - top_) * k_list_row;
            const bool sel = i == selected_;
            const char* tag = e.type == chooser_entry::kind::monitor  ? "Screen"
                              : e.type == chooser_entry::kind::window ? "Window"
                                                                      : "";
            v.rows[i - top_] = {this, i};
            lx::ui::child parts[3];
            unsigned p = 0;
            parts[p++] = overlay_text(tag, k_text_dim, k_font_small, 0xA012u + static_cast<unsigned>(i) * 4);
            parts[p++] = overlay_text(e.title.c_str(), k_text, k_font, 0xA013u + static_cast<unsigned>(i) * 4);
            if (!e.detail.empty())
                parts[p++] = overlay_text(e.detail.c_str(), k_text_dim, k_font_small,
                                          0xA014u + static_cast<unsigned>(i) * 4,
                                          lx::text::text_align::end);
            lx::shell::shell_box_props row{};
            row.control.layout = at({8, y + 2, logical.width - 16, k_list_row - 4})
                                     .flex_row()
                                     .items_center()
                                     .gap(lx::layout::px(8.f))
                                     .overflow_hidden();
            row.control.interactive = true;
            if (sel)
                row.rest = fill_quad(k_row_selected, 3.f);
            row.notify = [](void* user, bool hovered) {
                const row_ref& r = *static_cast<row_ref*>(user);
                r.self->on_row_hover(r, hovered);
            };
            row.event = [](void* user, const lx::ui::pointer_event& ev) {
                const row_ref& r = *static_cast<row_ref*>(user);
                r.self->on_row_event(r, ev);
            };
            row.user = &v.rows[i - top_];
            kids[n++] = lx::shell::shell_box(row, {parts, p}, 0xA015u + static_cast<unsigned>(i) * 4);
        }
        lx::ui::child foot[1] = {overlay_text(
            "\xE2\x86\x91\xE2\x86\x93 choose  \xC2\xB7  Enter: share  \xC2\xB7  Esc: cancel",
            k_text_dim, k_font_small, 0xA016u)};
        kids[n++] = overlay_box(
            at({16, logical.height - k_list_foot, logical.width - 32, k_list_foot - 6}), {},
            foot, 0xA017u);
    }

    // The root: focusable and interactive (the pointer's fallback), the crosshair over
    // the backdrops riding its cursor().
    overlay_root_props root{};
    root.box.control.layout = lx::ui::style{}.w(lx::layout::percent(100.f)).h(
        lx::layout::percent(100.f));
    root.box.control.focusable = true;
    root.box.control.interactive = true;
    root.self = this;
    root.view_ptr = &v;
    return lx::ui::with_children(
        lx::ui::describe<overlay_root_node, overlay_root_props>(root, 0xA000u),
        {kids, n});
}

// ── Driving ──────────────────────────────────────────────────────────────────

void overlay::update() {
    if (done() || !ui_started_)
        return;
    for (auto& vp : views_) {
        view& v = *vp;
        if (!v.surface.valid())
            continue;
        if (v.dirty) {
            v.surface.root().set_describer(&overlay_describe);
            v.surface.root().add_repaint(
                {0, 0, v.surface.logical_size().width, v.surface.logical_size().height});
            v.dirty = false;
        }
        if (v.surface.frame_due()) {
            describing_guard guard{this, &v};
            v.surface.run_frame();
        }
    }
}

bool overlay::pump(int timeout_ms) {
    // The chooser's drive: both connections in one poll. After every dispatch the views'
    // frames run and their commits flush BEFORE the sleep — a configure answered only by
    // the next loop round would deadlock it (nothing inbound wakes the poll: the
    // compositor waits for our ack, the ack sits in the queue).
    const int raw = desktop_.fd();
    const int ui = ui_fd();
    if (raw < 0)
        return false;
    pollfd fds[2]{{raw, POLLIN, 0}, {ui, POLLIN, 0}};
    const nfds_t n = ui >= 0 ? 2 : 1;
    if (!pump_ui())
        return false;
    update();
    (void)pump_ui();
    if (poll(fds, n, timeout_ms) < 0 && errno != EINTR)
        return false;
    if (n == 2 && (fds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
        if (!pump_ui())
            return false;
        update();
        (void)pump_ui();
    }
    if (fds[0].revents & (POLLIN | POLLHUP | POLLERR))
        return desktop_.dispatch_readable();
    return desktop_.prepare();
}

int overlay::ui_fd() const {
    return ui_started_ ? client_.fd() : -1;
}

bool overlay::pump_ui() {
    if (!ui_started_)
        return true;
    if (auto dispatched = client_.dispatch(0); !dispatched) {
        log_overlay.error(dispatched.get_error());
        finish({.what = overlay_result::kind::failed, .reason = "the ui connection broke"});
        return false;
    }
    return true;
}

overlay::~overlay() {
    views_.clear(); // the surfaces and roles go before their connection
    if (ui_started_)
        ui_.stop();
}

} // namespace lx::portal
