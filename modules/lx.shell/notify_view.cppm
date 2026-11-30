module;

// The notification popups (design-session-and-wm N.3): one wlr-layer-shell surface per
// output in use holding the whole stack — the newest card at the anchor edge, at most
// `max-visible`, a "+n more" line under them — so a new notification is one buffer and one
// commit, never a surface per card (mako's model, not GNOME's banner-per-surface).
//
// The surface sits on the `top` layer (below fullscreen windows, as GNOME and KDE suppress
// banners over fullscreen) and moves to `overlay` while a critical notification is shown;
// exclusive zone 0, so it keeps clear of the panel; no keyboard. Its input region is the
// cards (clicks between them reach what is beneath). Card: 360 logical px wide, a 48 px
// icon, the summary in bold on one line, the body wrapped to four lines (markup: bold,
// italic, underline, links), up to three action buttons (more go into a menu), a close
// button. The pointer over the stack pauses every timer (GNOME, KDE).
//
// The view is an lx.ui tree on an lx.ui.host surface (ADR-010 Phase 5 P5-7): the same
// `layout_notifications` geometry, described into the engine's retained tree with the
// canvas's exact palette (view_ui's literal boxes; the cards' backgrounds and buttons ride
// the engine's hover states). Pointer events arrive through the context's seat router —
// the cards, their close and action buttons are the tree's interactive nodes — with the
// click semantics kept in the view (press and release on one part; the body's links
// hit-tested against the cached wrap, as the canvas did). The body renders as a text_block
// carrying the markup spans as attrs.
//
// The layout is pure (`layout_notifications`, tested); a change re-describes and the
// surface's frame loop draws it. Event driven: nothing runs while nothing changes. Shell
// thread only.

import lx.foundation;
import lx.gfx;
import lx.text;
import lx.ui;
import lx.ui.host;
import lx.wayland.client;

export module lx.shell:notify_view;

import std;

import :notifications;
import lx.shell.shared;

export namespace lx::shell {

inline constexpr int k_card_width = 360;
inline constexpr int k_card_pad = 12;
inline constexpr int k_card_icon = 48;
inline constexpr int k_card_gap = 8;
inline constexpr int k_card_summary_h = 20;
inline constexpr int k_card_button_h = 28;
inline constexpr int k_card_close = 20;
inline constexpr int k_card_more_h = 24;
inline constexpr int k_card_radius = 10;
inline constexpr unsigned k_card_body_lines = 4;
inline constexpr unsigned k_card_buttons = 3;
inline constexpr unsigned k_max_cards = 10;
/// Kept from the output's edge (and from the panel: exclusive zone 0).
inline constexpr int k_notify_margin = 8;

enum class notify_position : unsigned char { top_right, top_center, top_left, bottom_right, bottom_left };

/// Where one card's parts are (surface coordinates, logical).
struct card_layout {
    unsigned id = 0;
    unsigned rev = 0;
    lx::rect2i box{};
    bool has_icon = false;
    lx::rect2i icon{};
    lx::rect2i summary{};
    lx::rect2i body{};
    lx::rect2i close{};
    unsigned buttons = 0;
    lx::rect2i button[k_card_buttons]{};
    /// Index into the notification's actions; -1: "More…" (the rest in a menu).
    int button_action[k_card_buttons]{};
    bool critical = false;
};

struct notify_layout {
    int width = 0;
    int height = 0;
    unsigned count = 0;
    card_layout cards[k_max_cards]{};
    /// Popups waiting beyond the shown ones; their line's rect.
    unsigned more = 0;
    lx::rect2i more_box{};
};

/// The body's height at `width` (logical px; 0 when there is no body).
using notify_body_fn = int (*)(const notification& n, int width, void* user);
/// Lays out `shown` (newest first) for `position`: the newest card at the anchor edge.
/// `has_icon` decides each card's icon column.
void layout_notifications(const notification* const* shown, unsigned n, unsigned waiting,
                          notify_position position, notify_body_fn body_height, void* user,
                          bool (*has_icon)(const notification& n, void* user),
                          notify_layout& out);
/// The actions shown as buttons (not "default"); `out` gets action indices.
unsigned notify_button_actions(const notification& n, int* out, unsigned cap);

struct notify_globals {
    /// The shell's lx.ui.host context (null: the view cannot be created).
    lx::ui::host::context* ui = nullptr;
};

/// A notification's icon at `px`² pixels (premultiplied ARGB; null: none), except
/// image-data, which the view draws itself: image-path, app_icon, the desktop entry's.
using notify_icon_fn = const std::uint32_t* (*)(const notification& n, int px, void* user);

/// What a click on the stack asks for.
struct notify_click {
    enum class kind : unsigned char { none, dismiss, invoke, link, more } what = kind::none;
    unsigned id = 0;
    /// invoke: the action key; link: the URL.
    std::string arg{};
    /// more: the button (surface coordinates), to anchor the menu.
    lx::rect2i anchor{};
};

/// The stack's input, forwarded from the tree's interactive parts (the context's seat
/// router): a completed click (press and release on one part; `serial` is the press's, for
/// activation tokens and menu grabs) and the pointer arriving on or leaving a card (the
/// stack's timers pause while it is over one).
struct notify_input {
    void (*click)(const notify_click& c, unsigned serial, void* user) = nullptr;
    void (*hover)(bool over, void* user) = nullptr;
    void* user = nullptr;
};

/// The notification stack's surface. It exists while cards show and is destroyed when the
/// last goes; a size change is a live layer resize (`set_size` and the configure that
/// answers it), and a critical one shown moves it to the overlay layer (`set_layer`).
class notification_view {
public:
    notification_view() = default;
    ~notification_view();
    notification_view(const notification_view&) = delete;
    notification_view& operator=(const notification_view&) = delete;

    void init(notify_globals g, notify_icon_fn icons, void* user);
    /// The stack's input, as the tree forwards it (`set_input`).
    void set_input(const notify_input& in) { input_ = in; }
    void set_position(notify_position p);
    /// Shows `c`'s popups on output slot `output_slot` (`display::output_at`; another output
    /// moves the stack there; ~0u: the compositor picks), or closes the surface when there
    /// are none. Cheap when nothing changed (its rev).
    void update(const notification_center& c, unsigned output_slot);
    void close();
    [[nodiscard]] bool is_open() const { return surface_.valid(); }
    [[nodiscard]] void* surface() const {
        return surface_.valid() ? surface_.wl().native() : nullptr;
    }
    /// zwlr_layer_surface_v1* (a menu's parent).
    [[nodiscard]] void* layer() const { return role_.valid() ? role_.layer().native() : nullptr; }
    /// The layer role (a menu's xdg_popup parent).
    [[nodiscard]] lx::ui::host::layer_role& popup_parent() { return role_; }
    [[nodiscard]] const notify_layout& layout() const { return layout_; }
    /// Re-describes what changed and runs the surface's frame loop.
    void after_dispatch();
    /// Frames committed since it opened.
    [[nodiscard]] unsigned frames() const {
        return surface_.valid() ? static_cast<unsigned>(surface_.stats().frames) : 0u;
    }

private:
    /// One card's shape beyond the layout: the wrapped body (its height for the layout, its
    /// pieces for the links' hit tests) and the image-data resampled to the drawn size.
    struct card_cache {
        unsigned id = 0;
        unsigned rev = 0;
        int width = 0;
        double scale = 0.0;
        lx::text::wrapped_text body{};
        int body_h = 0;
        /// image-data resampled to the drawn size.
        int image_px = 0;
        std::vector<std::uint32_t> image{};
    };
    /// A part's stable identity for the tree's callbacks (`part_refs_`): card `i`, part 0
    /// the card itself, 1 its close button, 2+b its bth action button.
    struct part_ref {
        notification_view* view = nullptr;
        int card = -1;
        int part = -1;
    };
    /// What is under the pointer: a card, and its part (as `part_ref` spells them, plus
    /// 10+p: the pth piece of the body's wrap — a link).
    struct hit {
        int card = -1;
        int part = -1;
    };

    /// The describing function's guard pattern (the panel's).
    friend lx::ui::child notify_describe(lx::ui::build_context& ctx);
    [[nodiscard]] lx::ui::child build_ui();
    [[nodiscard]] card_cache* cache_for(const notification& n);
    void relayout();
    void request_repaint();
    void apply_size();
    [[nodiscard]] hit hit_at(double x, double y) const;
    void on_part_event(const part_ref& ref, const lx::ui::pointer_event& e);
    void on_part_hover(const part_ref& ref, bool hovered);
    void finish_click(int card, int hit_card, int part, int press_card, int press_part,
                      unsigned button);
    void on_layer_closed();

    notify_globals g_{};
    notify_icon_fn icons_ = nullptr;
    void* user_ = nullptr;
    notify_input input_{};
    notify_position position_ = notify_position::top_right;
    const notification_center* center_ = nullptr;
    lx::ui::host::surface surface_{};
    lx::ui::host::layer_role role_{};
    notify_layout layout_{};
    std::vector<std::unique_ptr<card_cache>> cache_;
    unsigned output_ = ~0u;
    unsigned center_rev_ = 0;
    bool overlay_ = false;
    bool dirty_ = false;
    /// The size asked for (set_size) and the size the tree last described at.
    int want_w_ = 0;
    int want_h_ = 0;
    int drawn_w_ = 0;
    int drawn_h_ = 0;
    double pointer_x_ = -1.0;
    double pointer_y_ = -1.0;
    int hover_card_ = -1;
    int hover_part_ = -1;
    hit pressed_{};
    /// The tree's per-card parts: card i's {card, close, button 0..2} — 5 a card.
    static constexpr unsigned k_parts_per_card = 2 + k_card_buttons;
    part_ref part_refs_[k_max_cards * k_parts_per_card]{};
};

/// The stack's describing function (the surface's frame loop calls it inside `run_frame`).
[[nodiscard]] lx::ui::child notify_describe(lx::ui::build_context& ctx);

} // namespace lx::shell
