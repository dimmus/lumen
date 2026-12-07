module;

// lx.shell.panel:calendar_popup — the clock item's calendar, as lx.shell:calendar_popup is:
// a native xdg_popup of the strip's layer role, one fixed geometry, input-triggered teardown
// drained by after_dispatch(). Its popups take the keyboard (§3.4): open/close tell the
// strip through the keyboard_flip callback, which counts open key-taking popups and flips
// the layer role between none and on_demand (ADR-011 N6).

#include <time.h>

import lx.foundation;
import lx.config;
import lx.ui;
import lx.ui.host;

export module lx.shell.panel:calendar_popup;

import std;
import :clock;

export namespace lx::panel {

inline constexpr int k_calendar_width = 336;
inline constexpr int k_calendar_height = 376;
inline constexpr lx::rect2i k_calendar_prev_year{8, 8, 32, 32};
inline constexpr lx::rect2i k_calendar_prev_month{44, 8, 32, 32};
inline constexpr lx::rect2i k_calendar_next_month{260, 8, 32, 32};
inline constexpr lx::rect2i k_calendar_next_year{296, 8, 32, 32};
inline constexpr lx::rect2i k_calendar_today{16, 332, 144, 32};
inline constexpr lx::rect2i k_calendar_settings{232, 336, 88, 32};
inline constexpr int k_calendar_grid_x = 16;
inline constexpr int k_calendar_grid_y = 132;
inline constexpr int k_calendar_cell_w = 40;
inline constexpr int k_calendar_cell_h = 32;
inline constexpr int k_calendar_week_gutter = 24;

/// UI-affinity native popup. Input-triggered teardown is drained by after_dispatch().
class calendar_popup {
public:
    using settings_fn = void (*)(unsigned serial, void* user);
    /// The strip's keyboard flip (§3.4): called with true once the popup grabbed, and with
    /// false when it is fully gone (not during input delivery). Null: none (tests).
    using keyboard_flip_fn = void (*)(bool on, void* user);

    calendar_popup() = default;
    ~calendar_popup();
    calendar_popup(const calendar_popup&) = delete;
    calendar_popup& operator=(const calendar_popup&) = delete;

    void init(lx::ui::host::context& ui) { ui_ = &ui; }
    void set_keyboard_flip(keyboard_flip_fn fn, void* user) {
        keyboard_flip_ = fn;
        keyboard_user_ = user;
    }
    [[nodiscard]] bool open(lx::ui::host::layer_role& layer, lx::rect2i anchor, unsigned serial,
                            const lx::config::clock_settings& settings, std::time_t now,
                            settings_fn on_settings, void* user);
    void close();
    /// The handler `open` was given (the panel pin's readback of the wiring; null until
    /// an open stored one).
    [[nodiscard]] settings_fn on_settings_handler() const { return on_settings_; }
    [[nodiscard]] bool is_open() const { return surface_.valid(); }
    [[nodiscard]] bool needs_dispatch() const {
        return surface_.valid() && (close_pending_ || surface_.frame_due());
    }
    void configure(const lx::config::clock_settings& settings, std::time_t now);
    void update_time(std::time_t now);
    void after_dispatch();
    void activate(unsigned id, unsigned serial);
    void on_key(const lx::ui::key_event& event);

    [[nodiscard]] const calendar_model& model() const { return model_; }
    [[nodiscard]] lx::ui::host::surface* host_surface() { return &surface_; }
    [[nodiscard]] const lx::ui::host::popup_role& popup_parent() const { return role_; }

private:
    friend lx::ui::child calendar_describe(lx::ui::build_context&);
    [[nodiscard]] lx::ui::child build_ui();
    void request_draw();
    void focus_root();
    void focus_selected_date();

    lx::ui::host::context* ui_ = nullptr;
    lx::ui::host::surface surface_{};
    lx::ui::host::popup_role role_{};
    calendar_model model_{};
    lx::config::clock_settings settings_{};
    clock_text text_{};
    // Descriptors refer to these buffers until reconciliation copies their text.
    char title_[96]{};
    char days_[42][4]{};
    char weeks_[6][4]{};
    char date_names_[42][48]{};
    settings_fn on_settings_ = nullptr;
    void* user_ = nullptr;
    keyboard_flip_fn keyboard_flip_ = nullptr;
    void* keyboard_user_ = nullptr;
    bool flip_armed_ = false;
    bool close_pending_ = false;
    bool keyboard_entered_ = false;
};

[[nodiscard]] lx::ui::child calendar_describe(lx::ui::build_context& ctx);

} // namespace lx::panel
