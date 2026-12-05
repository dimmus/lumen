module;

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <time.h>

#include <poll.h>
#include <sys/signalfd.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <unistd.h>

#ifdef LUMEN_HAS_XKBCOMMON
#include <sys/mman.h>
#include <xkbcommon/xkbcommon.h>
#endif

#include <wayland-client.h>
#include "cursor-shape-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include "zlm_shell_v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#ifdef LUMEN_PROTOCOL_XDG_ACTIVATION_V1
#include "xdg-activation-v1-client-protocol.h"
#define LUMEN_SHELL_ACTIVATION 1
#endif
#if defined(LUMEN_PROTOCOL_VIEWPORTER) && defined(LUMEN_PROTOCOL_FRACTIONAL_SCALE_V1)
#include "viewporter-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#define LUMEN_SHELL_FRACTIONAL 1
#ifdef LUMEN_PROTOCOL_SINGLE_PIXEL_BUFFER_V1
#include "single-pixel-buffer-v1-client-protocol.h"
#define LUMEN_SHELL_SINGLE_PIXEL 1
#endif
#endif
#ifdef LUMEN_PROTOCOL_EXT_BACKGROUND_EFFECT_V1
#include "ext-background-effect-v1-client-protocol.h"
#define LUMEN_SHELL_BACKGROUND_EFFECT 1
#endif
#if defined(LUMEN_PROTOCOL_EXT_IDLE_NOTIFY_V1) && \
    defined(LUMEN_PROTOCOL_WLR_OUTPUT_POWER_MANAGEMENT_UNSTABLE_V1)
#include "ext-idle-notify-v1-client-protocol.h"
#include "wlr-output-power-management-unstable-v1-client-protocol.h"
#define LUMEN_SHELL_IDLE 1
#endif
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wkeyword-macro"
#define namespace name_space
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#undef namespace
#pragma clang diagnostic pop

import lx.foundation;
import lx.shell.policy;
import lx.trace;
import lx.config;
import lx.runtime;
import lx.text;
import lx.wayland.client;
import lx.ui;
import lx.ui.host;

export module lx.shell;

import std;

export import :task_model;
export import :bridge;
export import lx.shell.shared;
export import :visual_bell;
export import :panel;
export import :app_catalog;
export import :app_launch;
export import :launcher;
export import :idle_policy;
export import :background;
export import :switcher;
export import :notifications;
export import :notify_view;
export import :clock;
export import :calendar_popup;
export import :tray;

namespace {

constexpr lx::trace::category log_config{"config"};
constexpr lx::trace::category log_idle{"shell.idle"};
constexpr lx::trace::category log_lock{"shell.lock"};
constexpr lx::trace::category log_switcher{"shell.switcher"};

} // namespace

export namespace lx::shell {

/// Which `shell_config` settings came from the command line (or LUMEN_BACKGROUND): those
/// override config.toml (sway's and niri's precedence: command line > file > defaults).
enum shell_cli_setting : unsigned {
    cli_idle_policy = 1u << 0,
    cli_blank_after = 1u << 1,
    cli_blank_locked_after = 1u << 2,
    cli_lock_command = 1u << 3,
    cli_lock_on_blank = 1u << 4,
    cli_background = 1u << 5,
    cli_panel = 1u << 6,
};

struct shell_config {
    /// Wayland display (socket) name; null = $WAYLAND_DISPLAY, as libwayland decides.
    const char* display = nullptr;
    /// `shell_cli_setting` bits: what the command line set.
    unsigned cli_set = 0;
    /// When to power the outputs off and when to lock (`--idle-policy`, `--blank-after`,
    /// `--blank-locked-after`, `--lock-command`, `--[no-]lock-on-blank`): see `:idle_policy`.
    idle_policy_config idle{};
    /// The desktop background (`--background`, `LUMEN_BACKGROUND`; `--no-background`):
    /// see `:background`.
    background_spec background{};
    bool background_enabled = true;
    /// The top strip (ADR-014 §1.2): `--no-panel` hands it to lumen-panel — the shell keeps
    /// the launcher, the background, the notifications, the switcher, the idle/lock policy
    /// and the configuration diagnostics (§6 phase 2: the flag is the opt-in; the default
    /// session is unchanged until phase 4).
    bool panel_enabled = true;
};

/// Whether the shell draws the top strip: the flag was not given. The background is a
/// separate decision (`background_enabled`); an output gets one, both or neither.
[[nodiscard]] constexpr bool strip_enabled(const shell_config& c) {
    return c.panel_enabled;
}

/// lumen-shell: a privileged Wayland client of lumen-compositor (architecture §2.2, §5).
///
/// One thread. It binds zlm_shell_v1 (the compositor accepts that only from its configured
/// shell binary), keeps the window list from zlm_policy_bridge_v1, and shows it as a top
/// panel on wlr-layer-shell — one per output, each listing the windows on its output (ADR
/// 008 M13; waybar's default, Plasma's "only tasks from the current screen"). It also launches applications: the panel's Apps button and the
/// Super tap (a zlm_shell_v1 v4 key grab) toggle the launcher, Super+Return starts a
/// terminal, and every launch is its own systemd user service (app_launch). It is also the
/// default idle policy: after `--blank-after` seconds without input (idle inhibitors obeyed;
/// ext_idle_notifier_v1) it powers the outputs off (zwlr_output_power_v1) — input wakes them
/// inside the compositor — and, with a `--lock-command`, the lock policy: Super+L, logind's
/// Lock and before-sleep (zlm_shell_v1 v5 lock_requested) and the blank timeout start the
/// locker, a locker that dies is started again, and the launcher closes when the session
/// locks (the compositor hides the shell and keeps input from it meanwhile). The loop sleeps
/// in ppoll on the display, a signalfd, the catalog's inotify fd, one timerfd (key repeat,
/// notice expiry, catalog debounce, activation-token timeout — only armed while one of them
/// is due) and, once a launch opened it, the user bus. Exit status: 0 on SIGINT/SIGTERM, 1
/// when the compositor refuses or goes away (the systemd unit restarts it).
/// The shell's wl_keyboard state: the compositor's keymap and modifier state. Without
/// LUMEN_HAS_XKBCOMMON every key is ignored (the launcher is then pointer-only).
class xkb_keyboard {
public:
    xkb_keyboard() = default;
    ~xkb_keyboard();
    xkb_keyboard(const xkb_keyboard&) = delete;
    xkb_keyboard& operator=(const xkb_keyboard&) = delete;

    /// wl_keyboard.keymap (XKB_V1). Takes ownership of `fd`.
    bool set_keymap(int fd, std::uint32_t size);
    void update_mods(std::uint32_t depressed, std::uint32_t latched, std::uint32_t locked,
                     std::uint32_t group);
    /// A key press (`code` is the evdev code, as wl_keyboard.key sends it).
    [[nodiscard]] bool press(std::uint32_t code, key_press& out) const;
    [[nodiscard]] bool ctrl() const;
    [[nodiscard]] bool shift() const;
    [[nodiscard]] bool alt() const;
    [[nodiscard]] bool ready() const { return state_ != nullptr; }

private:
    void* ctx_ = nullptr;    // xkb_context*
    void* keymap_ = nullptr; // xkb_keymap*
    void* state_ = nullptr;  // xkb_state*
};

class shell_app {
public:
    explicit shell_app(shell_config config = {});
    ~shell_app();
    shell_app(const shell_app&) = delete;
    shell_app& operator=(const shell_app&) = delete;

    [[nodiscard]] int run();

    [[nodiscard]] policy_registry& policies();
    [[nodiscard]] policy_bridge& bridge() { return bridge_; }

    /// Registry, seat and activation bookkeeping (defined with the listeners).
    struct events;
    /// Seat input for the views the ui host does not host (the launcher, the notification
    /// stack, the switcher and the menus are canvas views on the views' connection): the
    /// context hands the shell every frame whose target is not one of its surfaces, the
    /// keyboard focus entering or leaving one, and the keys pressed while one has the
    /// focus (P5-6 — the raw connection's wl_seat no longer hears any of it).
    struct view_input final : lx::ui::host::unrouted_input_handler {
        shell_app* app = nullptr;
        void on_unrouted_pointer(lx::wayland::seat& s,
                                 const lx::wayland::pointer_frame& f) override;
        void on_unrouted_keyboard_focus(lx::wayland::seat& s, lx::wayland::surface* target,
                                        std::uint32_t serial, bool entered) override;
        void on_unrouted_key(lx::wayland::seat& s, const lx::wayland::key_event& e) override;
    };
    /// The views' connection's globals the shell binds itself: the panels' background-effect
    /// manager, on the very connection the panel surfaces live on — `get_background_effect`
    /// names one of those surfaces, and an object id resolves only on the connection that
    /// owns it (a manager bound on the raw connection would marshal a foreign id and kill
    /// that connection with `unknown object`).
    struct client_globals final : lx::wayland::global_handler {
        shell_app* app = nullptr;
        void on_global(lx::wayland::display& d, std::uint32_t name, const char* interface,
                       std::uint32_t version) override;
    };

private:
    friend struct events;
    friend struct view_input;
    enum timer_slot : unsigned {
        t_notice,
        t_debounce,
        t_token,
        /// A locker that died is started again (at most once per 5 s).
        t_relaunch,
        /// The blank that waits for a lock the blank timeout started: at most 5 s.
        t_lock_blank,
        /// The visual bell's flashes end (120 ms after the bell).
        t_bell,
        /// The window switcher appears (its open delay after the hold began).
        t_switcher,
        /// The next notification expires (design-session-and-wm N.2).
        t_notify,
        /// A tray item's tooltip appears (500 ms of hovering).
        t_tooltip,
        /// The launcher's first frame is painted ahead, once start-up has settled.
        t_prepare,
        t_count
    };
    enum class pointer_target : unsigned char { none, panel, launcher, switcher, notify, menu, calendar };
    /// One bound wl_output: its xdg-output rect, its panel and its power control. Created on
    /// `global`, destroyed on `global_remove` (panel first) — never per frame.
    struct output_record {
        shell_app* app = nullptr;
        void* output = nullptr; // wl_output*
        unsigned name = 0;      // registry name
        void* xdg = nullptr;    // zxdg_output_v1*
        char connector[32]{};
        /// Logical rect (xdg-output; else the mode over the scale at the origin).
        lx::rect2i logical{};
        bool have_xdg = false;
        int mode_w = 0;
        int mode_h = 0;
        int scale = 1;
        /// The first wl_output.done arrived: the state above is complete.
        bool done = false;
        std::unique_ptr<panel> bar{};
        std::unique_ptr<background> bg{};
        void* power = nullptr; // zwlr_output_power_v1*
        /// zwlr_output_power_v1.mode: off.
        bool off = false;
    };
    struct pending_token {
        void* token = nullptr; // xdg_activation_token_v1*
        /// What the token is for: a launch, a notification's action (ActivationToken before
        /// ActionInvoked), a tray item's activation (ProvideXdgActivationToken before
        /// Activate).
        enum class purpose : unsigned char { launch, notify_action, tray_activate };
        purpose what = purpose::launch;
        std::unique_ptr<prepared_launch> launch;
        long long deadline_ns = 0;
        /// notify_action: the notification and the action key; tray_activate: the item's
        /// key, the point, secondary.
        unsigned id = 0;
        std::string key{};
        int x = 0;
        int y = 0;
        bool secondary = false;
    };
    static constexpr unsigned k_max_tokens = 8;

    [[nodiscard]] int fail(const char* what);
    void teardown();

    // ── Launching ──
    void ensure_catalog();
    void toggle_launcher();
    void open_launcher();
    void close_launcher();
    /// `other_gpu`: the launcher menu's choice, the GPU the entry would not get by default.
    void launch_entry(unsigned entry, unsigned serial, bool other_gpu = false);
    /// A launcher row's menu (a right click, the Menu key): with a second GPU, GNOME's
    /// "Launch using Discrete Graphics Card" (or "Integrated", for an entry that prefers
    /// the non-default GPU).
    void open_launcher_menu(unsigned entry, lx::rect2i anchor, unsigned serial);
    /// The launcher menu closed without a launch: the launcher stays if the keyboard came
    /// back to it (Escape, a click outside), else it closes as on any keyboard leave.
    void launcher_menu_closed();
    void launch_terminal(unsigned serial);
    void begin_launch(std::unique_ptr<prepared_launch> p, unsigned serial, void* surface);
    /// An xdg-activation token for the input `serial` on `surface`, handed to `t`'s purpose
    /// when done (or without one after 100 ms). False when there is no activation (the
    /// caller goes on without a token).
    bool request_token(pending_token&& t, unsigned serial, void* surface, const char* app_id);
    void start_launch(const prepared_launch& p, const char* token);
    void token_done(pending_token& t, const char* token);
    void expire_tokens(long long now);
    void report_failure(const char* id, const char* name, launch_failure f, const char* detail,
                        int error_number, const char* unit);
    void show_notice(const char* text);
    void on_outcome(const launch_outcome& o);

    // ── Timers ──
    void set_timer(timer_slot slot, long long deadline_ns);
    void arm_timer();
    void on_timer();
    [[nodiscard]] static long long now_ns();

    // ── Keyboard ──
    void on_key(unsigned serial, unsigned code, bool pressed);

    // ── Outputs ──
    /// The output's first done (or the setup, for outputs bound before it): its panel and
    /// its power control.
    void output_ready(output_record& o);
    /// The output's panel, made at `output_ready` and again when the panel blur changes.
    void create_panel(output_record& o);
    /// The output's global went: its panel and objects go.
    void remove_output(unsigned name);
    void destroy_output(output_record& o);
    [[nodiscard]] output_record* output_of_panel_surface(void* surface);
    /// Where the launcher opens (M13): the active window's output, else the one whose panel
    /// was last pointed at, else the first.
    [[nodiscard]] output_record* launcher_output();
    /// `client_`'s output slot for `o` (connector-name match); ~0u when not there yet (the
    /// layer surface then lets the compositor pick the output).
    [[nodiscard]] unsigned client_slot(const output_record& o) const;
    /// Every panel's task filter after the outputs' rects changed.
    void outputs_moved();
    /// The indicator cells of `o`'s panel: its workspaces in order, active, occupied (a
    /// window of the task model is on it), urgent.
    void fill_workspace_cells(const output_record& o, panel_ws_input& in) const;
    /// The wheel over `o`'s indicator: its next (`dir` 1) or previous workspace.
    void scroll_workspaces(const output_record& o, int dir);
    [[nodiscard]] bool any_panel_drawn() const;
    /// Any other own surface has committed (background shown, launcher, switcher,
    /// notification stack open, a bell flash live): N1's trigger without strips.
    [[nodiscard]] bool any_own_surface_drawn() const;
    void set_apps_all(bool open);
    void set_notice_all(const char* text);

    // ── Idle policy ──
    /// After the binds: the idle notification and the outputs' power controls, as the
    /// policy asks; logs why not otherwise.
    void setup_idle();
    void teardown_idle();
    /// The power control of one output (for one bound after the setup too).
    void add_power(output_record& o);
    /// Powers every output off (zwlr_output_power_v1); false when none was lit, so the
    /// caller logs its reason only when the outputs actually went off.
    [[nodiscard]] bool blank_outputs();

    // ── zlm v6: icons and the bell ──
    /// The panel's icon source: the icon-theme name, the window's own pixel buffers, the
    /// app id as an icon name, its desktop entry's Icon=; null for a letter tile.
    [[nodiscard]] const std::uint32_t* resolve_icon(task_handle h, const task_entry& e, int px);
    /// zlm_policy_bridge_v1.bell: flash the window, or the active output's panel strip.
    void on_bell(task_handle h);

    // ── Lock policy ──
    /// zlm_shell_v1 v5 events.
    void on_lock_state(unsigned state);
    void on_lock_requested(unsigned reason);
    /// Starts `--lock-command` (its own systemd unit, as every launch). `why` is logged.
    void launch_locker(const char* why);
    /// The locked-screen idle notification exists exactly while the policy wants one.
    void update_locked_notification();

    // ── Configuration (zlm_shell_v1 v7, design-session-and-wm C.2, C.5) ──
    /// The effective bytes of a generation: parsed with lx.config, the shell's sections
    /// applied (live once the shell runs; the command line keeps precedence).
    void on_config(std::string_view bytes, unsigned generation);
    /// The compositor's report: one notice per generation with problems (the panel's notice
    /// until notifications exist).
    void on_config_done(unsigned generation, bool applied, unsigned errors, unsigned warnings,
                        std::span<const policy_bridge::config_line> lines);
    /// A shell action from a binding or lumen-ctl (zlm v7 `action`).
    void on_action(const char* action, const char* argument, unsigned serial);

    // ── The window switcher (zlm v7 held actions, design-session-and-wm K.1, K.2) ──
    /// zlm_shell_v1.held_action: a switcher.* binding was pressed; the hold lasts while its
    /// modifier is down.
    void on_hold_begin(const char* action, unsigned input_time_ms);
    /// A key press during the hold (the compositor diverted it from the focused window).
    void on_hold_key(unsigned keysym, unsigned mods, const char* binding);
    /// The switcher's cells, as the view's tree forwards them: hover (from the second cell
    /// on) selects, a press and its release on one cell pick it and end the switch.
    void on_switcher_cell_hover(unsigned entry);
    void on_switcher_cell_pick(unsigned entry, bool pressed);
    /// Ends the switch: the selection activated when `commit`, the hold and the view gone.
    /// `why` is logged.
    void finish_switch(bool commit, const char* why);
    /// The open delay passed with the hold still on: the view appears.
    void open_switcher();
    /// switcher.* from lumen-ctl (no hold): straight to the window the switcher would select.
    void quick_switch(std::string_view action);
    /// [switcher] as the configuration says (defaults before the first `config`).
    [[nodiscard]] switcher_options switcher_settings() const;
    /// Applies idle and background from `c` (the command line's settings stay).
    void apply_config(const lx::config::config_snapshot& c);
    /// Applies the [ui] section (theme, density) live (ADR-013 §4.7).
    void apply_ui();
    /// The idle and lock policy changed while running: notifications and power controls
    /// are made again (the bound globals stay).
    void reconfigure_idle();
    /// Every output's background is made again (its spec changed).
    void rebuild_backgrounds();

    // ── Notifications and the tray (design-session-and-wm Part N; shell_desktop.cpp) ──
    /// Once the first panel frame is on screen: the user bus, org.freedesktop.Notifications,
    /// the StatusNotifierWatcher and host.
    void start_desktop_services();
    void stop_desktop_services();
    /// Every loop iteration after dispatch: expiry, the popups, menus, the panels' widgets.
    void desktop_after_dispatch();
    void refresh_clock(bool damage_panels = true);
    void arm_clock_timer();
    void close_calendar();
    void on_calendar_settings(unsigned serial);
    void open_calendar(const panel_widget_event& e, output_record& o);
    [[nodiscard]] bool clock_visible() const;
    /// [notifications] from the configuration.
    void apply_notify_config(const lx::config::config_snapshot& c);
    /// A click on the popups (`serial`: its press).
    void on_notify_click(const notify_click& c, unsigned serial);
    /// A tray cell or the notification indicator of `o`'s panel.
    void on_widget(const panel_widget_event& e, output_record& o);
    void open_history(output_record& o, const panel_widget_event& e);
    void open_tray_menu(unsigned key, std::vector<menu_entry> items);
    void on_menu_activate(int id);
    void on_menu_closed();
    void show_tooltip();
    /// Do-not-disturb `on` (persisted, as toggle_dnd does), from `why` — the model's rev
    /// moves and the bell's io.lumen.Shell state follow (SetDnd on the link, §5.2).
    void set_dnd(bool on, const char* why);
    void toggle_dnd(const char* why);
    /// A notification from the shell itself (configuration problems): replaces `slot`'s.
    void post_internal(const char* summary, const char* body, notify_urgency urgency,
                       unsigned& slot);
    /// Where the popups go: kept while any shows; else the active window's output.
    output_record* notify_output();
    [[nodiscard]] output_record* output_by_name(unsigned name);
    const std::uint32_t* notification_icon(const notification& n, int px);
    const std::uint32_t* tray_icon(unsigned key, int px);
    /// An icon name, an absolute path or a file:// URI at `px`² (any image format).
    const std::uint32_t* image_icon(std::string_view what, int px);
    void save_state();
    /// The panel of `o` gets the tray and the indicator.
    void attach_widgets(output_record& o);
    [[nodiscard]] bool notifications_owned() const;

    shell_config config_{};
    /// The configuration file as last applied (null before the first `config` event).
    std::unique_ptr<lx::config::config_snapshot> file_config_{};
    /// Storage for a lock command that came from the file (`config_.idle` points into it).
    std::string file_lock_command_{};
    /// The background spec text applied from the file ("" before).
    std::string file_background_{};
    /// The [ui] section as last applied (ADR-013 §4.7): the shell re-themes and re-densifies
    /// live when a reload changes it.
    std::string file_ui_theme_{};
    lx::config::ui_appearance ui_appearance_ = lx::config::ui_appearance::dark;
    lx::config::ui_density_kind ui_density_ = lx::config::ui_density_kind::regular;
    double ui_font_size_ = 16.0;
    /// The shell's own set-up ran: configuration changes apply live from now on.
    bool started_ = false;
    /// The last configuration report shown (generation, its lines).
    unsigned shown_config_generation_ = 0;
    std::string shown_config_report_{};
    policy_bridge bridge_{};
    /// The workspace indicator's model (ext-workspace-v1, design-session-and-wm W.7).
    workspace_client workspaces_{};
    /// One cached formatted clock per current config; revisions trigger panel damage only
    /// on a wall-clock boundary, timezone/config change, or explicit popup refresh.
    lx::config::clock_settings clock_settings_{};
    std::time_t clock_sample_ = 0;
    char clock_text_[96] = "";
    int clock_width_ = 0;
    unsigned clock_rev_ = 0;
    [[nodiscard]] panel_clock clock_state();
    icon_theme icons_{};
    visual_bell bell_{};
    /// A window's own icon pixels resampled to the size the panel draws (per task slot).
    struct icon_cache {
        unsigned gen = 0;
        unsigned rev = 0;
        int px = 0;
        std::vector<std::uint32_t> pixels;
    };
    icon_cache icon_cache_[k_max_tasks]{};
    /// The same at the switcher's size (64 px): the panel's 16 px copies stay.
    icon_cache icon_cache_large_[k_max_tasks]{};
    /// The window switcher: the hold's list and selection, and its view.
    switcher_model switcher_{};
    switcher_view switcher_view_{};
    /// The switcher's cells (the tree's interactive nodes forward them): the pointer's first
    /// landing selects nothing — hovering selects only from the second cell on (GNOME's rule,
    /// a pointer that happens to be where the view appears stays put) — and a press and its
    /// release on one cell pick it.
    bool switcher_hover_seen_ = false;
    int switcher_pressed_ = -1;
    std::vector<std::unique_ptr<output_record>> outputs_{};
    /// The panels exist (after the setup): an output bound later gets its panel at its done.
    bool panels_enabled_ = false;
    /// The panel the pointer is on, and the output whose panel was pointed at last.
    panel* pointer_panel_ = nullptr;
    unsigned last_panel_output_ = 0;
    app_catalog catalog_{};
    launcher launcher_{};
    app_launcher apps_{};
    xkb_keyboard xkb_{};
    /// The views' connection (lx.wayland.client): its own socket, dispatched alongside the
    /// raw one — the launcher, panels, background, switcher and bell draw through it.
    lx::wayland::display client_{};
    /// The UI host context on it (ADR-010 Phase 5 P5-6): one per UI thread, the panel's
    /// surface joins it. Its loop is never run: the shell's own loop drives the panels'
    /// frames through `panel::after_dispatch`.
    lx::runtime::event_loop ui_loop_{};
    lx::ui::host::context ui_host_{};
    void* display_ = nullptr;      // wl_display*
    void* registry_ = nullptr;     // wl_registry*
    void* compositor_ = nullptr;   // wl_compositor*
    void* shm_ = nullptr;          // wl_shm*
    void* seat_ = nullptr;         // wl_seat*
    void* layer_shell_ = nullptr;  // zwlr_layer_shell_v1*
    void* shell_ = nullptr;        // zlm_shell_v1*
    void* cursor_shape_ = nullptr; // wp_cursor_shape_manager_v1*
    void* xdg_output_manager_ = nullptr; // zxdg_output_manager_v1*
    void* activation_ = nullptr;   // xdg_activation_v1*
    void* viewporter_ = nullptr;   // wp_viewporter*
    void* fractional_ = nullptr;   // wp_fractional_scale_manager_v1*
    void* single_pixel_ = nullptr; // wp_single_pixel_buffer_manager_v1*
    /// ext_background_effect_manager_v1* — bound on the views' connection (`client_`):
    /// `get_background_effect` names a panel surface, and an object id resolves only on the
    /// connection that owns it — and whether it offers blur (its capabilities).
    void* background_effect_ = nullptr;
    bool blur_offered_ = false;
    /// config.toml `[panel] blur`: the panels translucent over a blur, where offered.
    bool panel_blur_ = false;
    /// The manager handed to the panels: null unless both of the above.
    [[nodiscard]] void* panel_blur_manager() const {
        return panel_blur_ && blur_offered_ ? background_effect_ : nullptr;
    }
    /// Every panel as `panel_blur_manager` says (the key or the capability changed). The
    /// opaque/translucent buffer choice and the blur effect are made at `panel::create`,
    /// so a change makes the panels again; one that says the same leaves them alone (a
    /// repeat capabilities event, a config reload that keeps blur).
    void rebuild_panels();
    /// Written by a finished background render (`background::after_dispatch` then).
    int bg_notify_fd_ = -1;
    void* idle_notifier_ = nullptr;      // ext_idle_notifier_v1*
    void* idle_notification_ = nullptr;  // ext_idle_notification_v1*
    void* power_manager_ = nullptr;      // zwlr_output_power_manager_v1*
    /// Blanking is set up (the power controls are made per output, also for later ones).
    bool power_enabled_ = false;
    void* locked_notification_ = nullptr; // ext_idle_notification_v1* (while locked)
    idle_policy idle_{};
    void* pointer_ = nullptr;      // wl_pointer*
    void* keyboard_ = nullptr;     // wl_keyboard*
    void* cursor_device_ = nullptr; // wp_cursor_shape_device_v1*
    unsigned compositor_version_ = 0;
    unsigned seat_name_ = 0;
    unsigned seat_version_ = 0;
    int timer_fd_ = -1;
    int clock_timer_fd_ = -1;
    bool clock_timer_failed_ = false;
    long long deadline_[t_count]{};
    calendar_popup calendar_{};
    unsigned calendar_output_ = 0;
    bool calendar_keyboard_ = false;
    pointer_target pointer_target_ = pointer_target::none;
    bool axis_discrete_seen_ = false;
    double axis_accum_ = 0.0;
    unsigned last_key_serial_ = 0;
    view_input view_input_{};
    client_globals client_globals_{};
    /// When the switcher's hold began (its open delay is measured from here).
    long long switcher_hold_ns_ = 0;
    pending_token tokens_[k_max_tokens]{};
    /// (desktop ID, reason) pairs already warned about in this catalog generation.
    std::vector<std::pair<std::string, launch_failure>> warned_{};
    unsigned warned_gen_ = 0;
    bool catalog_scanned_after_frame_ = false;

    // ── Notifications and the tray ──
    void* wm_base_ = nullptr; // xdg_wm_base* (menus, tooltips)
    /// The surface the pointer is on (menus have several) and the last press's serial.
    void* pointer_surface_ = nullptr;
    unsigned last_press_serial_ = 0;
    user_bus bus_{};
    /// The io.lumen.Shell object (ADR-014 §5.2/§5.3): exported on `bus_` when it opens,
    /// so a panel may toggle the launcher, read its state and report the pointer output,
    /// and drive the bell (GetState, SetDnd, ClearHistory, Forget, Invoke; Changed and
    /// the ActivationToken relay are its signals).
    shell_dbus_server dbus_shell_{};
    /// The output the panel last pointed at (SetPointerOutput; a connector name), where
    /// the launcher opens when no window is focused and the shell's own strip tracks
    /// nothing (`--no-panel`).
    char dbus_pointer_output_[k_pointer_output_max]{};
    notification_center notes_{};
    notification_server note_server_{};
    notification_view note_view_{};
    tray_service tray_{};
    menu_popup menu_{};
    tooltip_popup tooltip_{};
    bool desktop_started_ = false;
    /// The output (registry name) the popups are on while any shows.
    unsigned notify_output_ = 0;
    unsigned notes_rev_seen_ = 0;
    unsigned tray_rev_seen_ = 0;
    bool dnd_seen_ = false;
    /// The internal notification about the configuration (replaced, not stacked).
    unsigned config_note_id_ = 0;
    /// The tooltip waiting for its delay: the item, its output and cell.
    unsigned tooltip_key_ = 0;
    unsigned tooltip_output_ = 0;
    lx::rect2i tooltip_cell_{};
    /// What the open menu is for: a tray item's (its key), the history, a notification's
    /// further actions (its id); and on which output's panel.
    enum class menu_kind : unsigned char { none, tray, history, actions, launcher, session };
    menu_kind menu_kind_ = menu_kind::none;
    /// The launcher menu's entry and the catalog generation it belongs to.
    unsigned launcher_menu_entry_ = 0;
    unsigned launcher_menu_gen_ = 0;
    void* launcher_refocus_ = nullptr;
    unsigned menu_key_ = 0;
    unsigned menu_output_ = 0;
    /// A tray menu asked for (its layout on the way): the item, the panel, the cell, the
    /// press's serial.
    unsigned pending_menu_key_ = 0;
    unsigned pending_menu_output_ = 0;
    lx::rect2i pending_menu_cell_{};
    unsigned pending_menu_serial_ = 0;
    /// History and actions menus: entry id → (notification, action index; -1 default,
    /// -2 dismiss).
    std::vector<std::pair<unsigned, int>> menu_actions_{};
    std::string state_path_{};
    shell_state state_{};
    struct tray_icon_entry {
        unsigned key = 0;
        unsigned rev = 0;
        int px = 0;
        std::vector<std::uint32_t> pixels;
    };
    std::vector<tray_icon_entry> tray_icons_{};
    struct image_entry {
        std::string what;
        int px = 0;
        std::vector<std::uint32_t> pixels; // empty: could not be read
        unsigned long long used = 0;
    };
    std::vector<image_entry> images_{};
    unsigned long long image_clock_ = 0;
};

} // namespace lx::shell

module :private;

namespace {

constexpr lx::trace::category log_shell{"shell"};
[[maybe_unused]] constexpr lx::trace::category log_apps{"shell.apps"};

} // namespace

lx::shell::shell_app::shell_app(shell_config config) : config_{config}, idle_{config.idle} {}
lx::shell::shell_app::~shell_app() { teardown(); }

unsigned lx::shell::shell_app::client_slot(const output_record& o) const {
    for (unsigned i = 0; i < client_.output_count(); ++i) {
        const lx::wayland::output* out = client_.output_at(i);
        if (out && std::strcmp(out->info().name, o.connector) == 0)
            return i;
    }
    return ~0u;
}

// ── Keyboard (xkbcommon) ─────────────────────────────────────────────────────

#ifdef LUMEN_HAS_XKBCOMMON

bool lx::shell::xkb_keyboard::set_keymap(int fd, std::uint32_t size) {
    void* map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED)
        return false;
    if (!ctx_)
        ctx_ = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    xkb_keymap* km = ctx_ ? xkb_keymap_new_from_string(static_cast<xkb_context*>(ctx_),
                                                       static_cast<const char*>(map),
                                                       XKB_KEYMAP_FORMAT_TEXT_V1,
                                                       XKB_KEYMAP_COMPILE_NO_FLAGS)
                          : nullptr;
    munmap(map, size);
    if (!km)
        return false;
    xkb_state* st = xkb_state_new(km);
    if (!st) {
        xkb_keymap_unref(km);
        return false;
    }
    if (state_)
        xkb_state_unref(static_cast<xkb_state*>(state_));
    if (keymap_)
        xkb_keymap_unref(static_cast<xkb_keymap*>(keymap_));
    keymap_ = km;
    state_ = st;
    return true;
}

void lx::shell::xkb_keyboard::update_mods(std::uint32_t depressed, std::uint32_t latched,
                                          std::uint32_t locked, std::uint32_t group) {
    if (state_)
        xkb_state_update_mask(static_cast<xkb_state*>(state_), depressed, latched, locked, 0, 0,
                              group);
}

bool lx::shell::xkb_keyboard::press(std::uint32_t code, key_press& out) const {
    if (!state_)
        return false;
    auto* st = static_cast<xkb_state*>(state_);
    const xkb_keycode_t kc = code + 8;
    out.keysym = xkb_state_key_get_one_sym(st, kc);
    out.utf8[0] = '\0';
    (void)xkb_state_key_get_utf8(st, kc, out.utf8, sizeof(out.utf8));
    out.repeats = xkb_keymap_key_repeats(static_cast<xkb_keymap*>(keymap_), kc) != 0;
    return out.keysym != XKB_KEY_NoSymbol;
}

bool lx::shell::xkb_keyboard::ctrl() const {
    return state_ && xkb_state_mod_name_is_active(static_cast<xkb_state*>(state_),
                                                  XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
}
bool lx::shell::xkb_keyboard::shift() const {
    return state_ && xkb_state_mod_name_is_active(static_cast<xkb_state*>(state_),
                                                  XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
}
bool lx::shell::xkb_keyboard::alt() const {
    return state_ && xkb_state_mod_name_is_active(static_cast<xkb_state*>(state_),
                                                  XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0;
}

lx::shell::xkb_keyboard::~xkb_keyboard() {
    if (state_)
        xkb_state_unref(static_cast<xkb_state*>(state_));
    if (keymap_)
        xkb_keymap_unref(static_cast<xkb_keymap*>(keymap_));
    if (ctx_)
        xkb_context_unref(static_cast<xkb_context*>(ctx_));
}

#else

bool lx::shell::xkb_keyboard::set_keymap(int fd, std::uint32_t) {
    if (fd >= 0)
        ::close(fd);
    return false;
}
void lx::shell::xkb_keyboard::update_mods(std::uint32_t, std::uint32_t, std::uint32_t,
                                          std::uint32_t) {}
bool lx::shell::xkb_keyboard::press(std::uint32_t, key_press&) const { return false; }
bool lx::shell::xkb_keyboard::ctrl() const { return false; }
bool lx::shell::xkb_keyboard::shift() const { return false; }
bool lx::shell::xkb_keyboard::alt() const { return false; }
lx::shell::xkb_keyboard::~xkb_keyboard() = default;

#endif
lx::shell::policy_registry& lx::shell::shell_app::policies() {
    return policy_registry::instance();
}

long long lx::shell::shell_app::now_ns() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<long long>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}


namespace {

[[nodiscard]] unsigned min_version(unsigned have, unsigned want) {
    return have < want ? have : want;
}

constexpr unsigned k_super_l = 0xffeb;
constexpr unsigned k_super_r = 0xffec;
constexpr unsigned k_return = 0xff0d;
constexpr unsigned k_key_l = 0x006c;
/// How long a blank waits for the lock the blank timeout started.
constexpr long long k_lock_blank_wait_ns = 5'000'000'000LL;
/// How long a launch waits for its activation token before going without one.
constexpr long long k_token_timeout_ns = 100'000'000LL;
/// A failure notice on the panel stays this long (or until clicked).
constexpr long long k_notice_ns = 6'000'000'000LL;
/// inotify bursts (a package install) settle into one rescan.
constexpr long long k_debounce_ns = 250'000'000LL;
/// After the panel first shows: when the launcher's first frame is painted ahead
/// (`t_prepare`), clear of the background render, the tray and the notifications starting.
constexpr long long k_prepare_ns = 1'000'000'000LL;

} // namespace

struct lx::shell::shell_app::events {
    static shell_app& self(void* data) { return *static_cast<shell_app*>(data); }

    // ── wl_registry ──
    static void global(void* data, wl_registry* reg, uint32_t name, const char* iface,
                       uint32_t version);
    static void global_remove(void* data, wl_registry*, uint32_t name) {
        self(data).remove_output(name);
    }

    // ── wl_output (v4): one record each; the panel at its first done ──
    static output_record& out(void* data) { return *static_cast<output_record*>(data); }
    static void output_geometry(void* data, wl_output*, int32_t x, int32_t y, int32_t, int32_t,
                                int32_t, const char*, const char*, int32_t) {
        auto& o = out(data);
        if (!o.have_xdg) {
            o.logical.x = x;
            o.logical.y = y;
        }
    }
    static void output_mode(void* data, wl_output*, uint32_t flags, int32_t w, int32_t h, int32_t) {
        if (flags & WL_OUTPUT_MODE_CURRENT) {
            out(data).mode_w = w;
            out(data).mode_h = h;
        }
    }
    static void output_done(void* data, wl_output*) {
        auto& o = out(data);
        if (!o.have_xdg && o.mode_w > 0) {
            // No xdg-output: the mode over the integer scale (logical for integer scales).
            const int sc = o.scale > 0 ? o.scale : 1;
            o.logical.width = o.mode_w / sc;
            o.logical.height = o.mode_h / sc;
        }
        const bool first = !o.done;
        o.done = true;
        if (first)
            o.app->output_ready(o);
        else
            o.app->outputs_moved();
    }
    static void output_scale(void* data, wl_output*, int32_t factor) { out(data).scale = factor; }
    static void output_name(void* data, wl_output*, const char* name) {
        *std::format_to_n(out(data).connector, sizeof(out(data).connector) - 1, "{}",
                          name ? name : "").out = '\0';
    }
    static void output_description(void*, wl_output*, const char*) {}

    // ── zxdg_output_v1 (v3: closed by wl_output.done) ──
    static void xdg_position(void* data, zxdg_output_v1*, int32_t x, int32_t y) {
        auto& o = out(data);
        o.have_xdg = true;
        o.logical.x = x;
        o.logical.y = y;
    }
    static void xdg_size(void* data, zxdg_output_v1*, int32_t w, int32_t h) {
        auto& o = out(data);
        o.have_xdg = true;
        o.logical.width = w;
        o.logical.height = h;
    }
    static void xdg_done(void*, zxdg_output_v1*) {}
    static void xdg_name(void*, zxdg_output_v1*, const char*) {}
    static void xdg_description(void*, zxdg_output_v1*, const char*) {}

    // ── wl_seat ──
    static void seat_caps(void* data, wl_seat* seat, uint32_t caps);
    static void seat_name(void*, wl_seat*, const char*) {}

    // ── wl_pointer: routed by surface to the panel or the launcher ──
    static void ptr_enter(void* data, wl_pointer*, uint32_t serial, wl_surface* s, wl_fixed_t x,
                          wl_fixed_t y) {
        auto& a = self(data);
        if (a.cursor_device_)
            wp_cursor_shape_device_v1_set_shape(
                static_cast<wp_cursor_shape_device_v1*>(a.cursor_device_), serial,
                WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
        const double px = wl_fixed_to_double(x), py = wl_fixed_to_double(y);
        a.pointer_surface_ = s;
        if (output_record* o = s ? a.output_of_panel_surface(s) : nullptr) {
            a.pointer_target_ = pointer_target::panel;
            a.pointer_panel_ = o->bar.get();
            a.last_panel_output_ = o->name;
            a.pointer_panel_->pointer_enter(px, py);
        } else {
            a.pointer_target_ = pointer_target::none;
        }
    }
    static void ptr_leave(void* data, wl_pointer*, uint32_t, wl_surface*) {
        auto& a = self(data);
        if (a.pointer_target_ == pointer_target::panel && a.pointer_panel_)
            a.pointer_panel_->pointer_leave();
        a.pointer_surface_ = nullptr;
        a.pointer_panel_ = nullptr;
        a.pointer_target_ = pointer_target::none;
    }
    static void ptr_motion(void* data, wl_pointer*, uint32_t, wl_fixed_t x, wl_fixed_t y) {
        auto& a = self(data);
        const double px = wl_fixed_to_double(x), py = wl_fixed_to_double(y);
        if (a.pointer_target_ == pointer_target::panel && a.pointer_panel_)
            a.pointer_panel_->pointer_motion(px, py);
    }
    static void ptr_button(void* data, wl_pointer*, uint32_t serial, uint32_t, uint32_t button,
                           uint32_t state) {
        auto& a = self(data);
        const bool down = state == WL_POINTER_BUTTON_STATE_PRESSED;
        if (down)
            a.last_press_serial_ = serial;
        if (a.pointer_target_ == pointer_target::panel && a.pointer_panel_)
            a.pointer_panel_->pointer_button(button, down, serial);
    }
    static void ptr_axis(void*, wl_pointer*, uint32_t, uint32_t, wl_fixed_t) {
        // Continuous scroll reached the launcher only (the wheel's discrete notches are the
        // panel's); the launcher scrolls through its ui tree now (P5-7).
    }
    static void ptr_frame(void* data, wl_pointer*) { self(data).axis_discrete_seen_ = false; }
    static void ptr_axis_source(void*, wl_pointer*, uint32_t) {}
    static void ptr_axis_stop(void* data, wl_pointer*, uint32_t, uint32_t) {
        self(data).axis_accum_ = 0.0;
    }
    static void ptr_axis_discrete(void* data, wl_pointer*, uint32_t axis, int32_t discrete) {
        auto& a = self(data);
        if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL)
            return;
        a.axis_discrete_seen_ = true;
        if (a.pointer_target_ == pointer_target::panel && a.pointer_panel_)
            a.pointer_panel_->pointer_scroll(discrete);
    }

    // ── wl_keyboard: the raw seat's keymap only (the menus' canvas views translate on the
    //    views' connection; the launcher's keyboard is its ui host surface's, P5-7) ──
    static void kb_keymap(void* data, wl_keyboard*, uint32_t format, int32_t fd, uint32_t size) {
        auto& a = self(data);
        if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
            close(fd);
            return;
        }
        if (!a.xkb_.set_keymap(fd, size))
            log_shell.warn("keymap not usable");
    }
    static void kb_enter(void*, wl_keyboard*, uint32_t, wl_surface*, wl_array*) {}
    static void kb_leave(void*, wl_keyboard*, uint32_t, wl_surface*) {}
    // The raw seat repeats nothing (the ui host's router repeats into the trees, P5-7); the
    // slot must exist — libwayland aborts on a NULL listener entry.
    static void kb_repeat(void*, wl_keyboard*, int32_t, int32_t) {}
    static void kb_key(void* data, wl_keyboard*, uint32_t serial, uint32_t, uint32_t key,
                       uint32_t state) {
        self(data).on_key(serial, key, state == WL_KEYBOARD_KEY_STATE_PRESSED);
    }
    static void kb_modifiers(void* data, wl_keyboard*, uint32_t, uint32_t dep, uint32_t lat,
                             uint32_t lock, uint32_t group) {
        self(data).xkb_.update_mods(dep, lat, lock, group);
    }

#ifdef LUMEN_SHELL_ACTIVATION
    // ── xdg_activation_token_v1 ──
    static void token_done(void* data, xdg_activation_token_v1* tok, const char* token);
#endif
    // ── xdg_wm_base (menus and tooltips are its popups) ──
    static void wm_ping(void*, xdg_wm_base* base, uint32_t serial) { xdg_wm_base_pong(base, serial); }
#ifdef LUMEN_SHELL_IDLE
    // ── ext_idle_notification_v1, zwlr_output_power_v1 ──
    static void idled(void* data, ext_idle_notification_v1*);
    static void resumed(void* data, ext_idle_notification_v1*);
    static void locked_idled(void* data, ext_idle_notification_v1*);
    static void locked_resumed(void*, ext_idle_notification_v1*) {}
    static void power_mode(void* data, zwlr_output_power_v1*, uint32_t mode);
    static void power_failed(void* data, zwlr_output_power_v1*);
#endif
};

namespace {

const wl_registry_listener k_registry_listener = {
    .global = lx::shell::shell_app::events::global,
    .global_remove = lx::shell::shell_app::events::global_remove,
};
const wl_output_listener k_output_listener = {
    .geometry = lx::shell::shell_app::events::output_geometry,
    .mode = lx::shell::shell_app::events::output_mode,
    .done = lx::shell::shell_app::events::output_done,
    .scale = lx::shell::shell_app::events::output_scale,
    .name = lx::shell::shell_app::events::output_name,
    .description = lx::shell::shell_app::events::output_description,
};
const zxdg_output_v1_listener k_xdg_output_listener = {
    .logical_position = lx::shell::shell_app::events::xdg_position,
    .logical_size = lx::shell::shell_app::events::xdg_size,
    .done = lx::shell::shell_app::events::xdg_done,
    .name = lx::shell::shell_app::events::xdg_name,
    .description = lx::shell::shell_app::events::xdg_description,
};
const wl_seat_listener k_seat_listener = {
    .capabilities = lx::shell::shell_app::events::seat_caps,
    .name = lx::shell::shell_app::events::seat_name,
};
// Bound at wl_seat v5 at most, but every slot is filled: a NULL one aborts libwayland the
// day a compositor sends that event anyway (and the designated initialiser is what caught
// the missing axis_value120).
const wl_pointer_listener k_pointer_listener = {
    .enter = lx::shell::shell_app::events::ptr_enter,
    .leave = lx::shell::shell_app::events::ptr_leave,
    .motion = lx::shell::shell_app::events::ptr_motion,
    .button = lx::shell::shell_app::events::ptr_button,
    .axis = lx::shell::shell_app::events::ptr_axis,
    .frame = lx::shell::shell_app::events::ptr_frame,
    .axis_source = lx::shell::shell_app::events::ptr_axis_source,
    .axis_stop = lx::shell::shell_app::events::ptr_axis_stop,
    .axis_discrete = lx::shell::shell_app::events::ptr_axis_discrete,
    // wl_pointer v8/v9/v10 events. The seat is bound at v5 at most, so a conforming
    // compositor never sends these — but a NULL slot is a hard abort in libwayland if one
    // ever arrives, and the smooth-scroll fallback costs nothing.
    .axis_value120 = [](void* data, wl_pointer*, uint32_t axis, int32_t value120) {
        // The same accumulation the v5 notch takes, in 120ths of a notch.
        lx::shell::shell_app::events::ptr_axis_discrete(data, nullptr, axis, value120 / 120);
    },
    .axis_relative_direction = [](void*, wl_pointer*, uint32_t, uint32_t) {},
    .warp = [](void*, wl_pointer*, wl_fixed_t, wl_fixed_t) {},
};
const xdg_wm_base_listener k_wm_base_listener = {
    .ping = lx::shell::shell_app::events::wm_ping,
};
const wl_keyboard_listener k_keyboard_listener = {
    .keymap = lx::shell::shell_app::events::kb_keymap,
    .enter = lx::shell::shell_app::events::kb_enter,
    .leave = lx::shell::shell_app::events::kb_leave,
    .key = lx::shell::shell_app::events::kb_key,
    .modifiers = lx::shell::shell_app::events::kb_modifiers,
    .repeat_info = lx::shell::shell_app::events::kb_repeat,
};
#ifdef LUMEN_SHELL_ACTIVATION
const xdg_activation_token_v1_listener k_token_listener = {
    .done = lx::shell::shell_app::events::token_done,
};
#endif
#ifdef LUMEN_SHELL_IDLE
const ext_idle_notification_v1_listener k_idle_listener = {
    .idled = lx::shell::shell_app::events::idled,
    .resumed = lx::shell::shell_app::events::resumed,
};
const ext_idle_notification_v1_listener k_locked_idle_listener = {
    .idled = lx::shell::shell_app::events::locked_idled,
    .resumed = lx::shell::shell_app::events::locked_resumed,
};
const zwlr_output_power_v1_listener k_power_listener = {
    .mode = lx::shell::shell_app::events::power_mode,
    .failed = lx::shell::shell_app::events::power_failed,
};
#endif

/// Why the connection ended, in words: the protocol error if there was one. Returns the
/// exit code: 0 when the shell itself asked to log out and the compositor simply went away,
/// which is how a logout ends — not an error.
int describe_connection_error(wl_display* d, const char* when, bool logout_requested = false) {
    const int err = wl_display_get_error(d);
    if (logout_requested && err != EPROTO) {
        log_shell.info("session ended (logged out)");
        return 0;
    }
    if (err == EPROTO) {
        const wl_interface* iface = nullptr;
        uint32_t id = 0;
        const uint32_t code = wl_display_get_protocol_error(d, &iface, &id);
        log_shell.error("{}: protocol error on {}#{}, code {}", when, iface ? iface->name : "?", id,
                        code);
    } else {
        log_shell.error("{}: connection lost ({})", when, std::strerror(err));
    }
    return 1;
}

void release_pointer(void* p) {
    if (!p)
        return;
    if (wl_pointer_get_version(static_cast<wl_pointer*>(p)) >= WL_POINTER_RELEASE_SINCE_VERSION)
        wl_pointer_release(static_cast<wl_pointer*>(p));
    else
        wl_pointer_destroy(static_cast<wl_pointer*>(p));
}

void release_keyboard(void* k) {
    if (!k)
        return;
    if (wl_keyboard_get_version(static_cast<wl_keyboard*>(k)) >= WL_KEYBOARD_RELEASE_SINCE_VERSION)
        wl_keyboard_release(static_cast<wl_keyboard*>(k));
    else
        wl_keyboard_destroy(static_cast<wl_keyboard*>(k));
}

} // namespace

void lx::shell::shell_app::events::global(void* data, wl_registry* reg, uint32_t name,
                                          const char* iface, uint32_t version) {
    auto& a = self(data);
    if (std::strcmp(iface, wl_compositor_interface.name) == 0) {
        a.compositor_version_ = version;
        a.compositor_ = wl_registry_bind(reg, name, &wl_compositor_interface,
                                         min_version(version, 4));
    } else if (std::strcmp(iface, wl_shm_interface.name) == 0) {
        a.shm_ = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (std::strcmp(iface, wl_seat_interface.name) == 0 && !a.seat_) {
        // v5 at most: the pointer and keyboard listeners cover every event up to v5. The
        // listener goes on at once: capabilities follows the bind.
        a.seat_name_ = name;
        a.seat_version_ = version;
        a.seat_ = wl_registry_bind(reg, name, &wl_seat_interface, min_version(version, 5));
        wl_seat_add_listener(static_cast<wl_seat*>(a.seat_), &k_seat_listener, &a);
    } else if (std::strcmp(iface, wl_output_interface.name) == 0) {
        // Every output (v4: its name); a record each, its panel at its first done.
        auto rec = std::make_unique<output_record>();
        rec->app = &a;
        rec->name = name;
        rec->output = wl_registry_bind(reg, name, &wl_output_interface, min_version(version, 4));
        wl_output_add_listener(static_cast<wl_output*>(rec->output), &k_output_listener, rec.get());
        if (a.xdg_output_manager_) {
            rec->xdg = zxdg_output_manager_v1_get_xdg_output(
                static_cast<zxdg_output_manager_v1*>(a.xdg_output_manager_),
                static_cast<wl_output*>(rec->output));
            zxdg_output_v1_add_listener(static_cast<zxdg_output_v1*>(rec->xdg),
                                        &k_xdg_output_listener, rec.get());
        }
        a.outputs_.push_back(std::move(rec));
    } else if (std::strcmp(iface, zxdg_output_manager_v1_interface.name) == 0) {
        // v3: zxdg_output_v1 closed by wl_output.done. Outputs bound before it get theirs now.
        a.xdg_output_manager_ =
            wl_registry_bind(reg, name, &zxdg_output_manager_v1_interface, min_version(version, 3));
        for (auto& rec : a.outputs_) {
            if (rec->xdg)
                continue;
            rec->xdg = zxdg_output_manager_v1_get_xdg_output(
                static_cast<zxdg_output_manager_v1*>(a.xdg_output_manager_),
                static_cast<wl_output*>(rec->output));
            zxdg_output_v1_add_listener(static_cast<zxdg_output_v1*>(rec->xdg),
                                        &k_xdg_output_listener, rec.get());
        }
    } else if (std::strcmp(iface, zwlr_layer_shell_v1_interface.name) == 0) {
        a.layer_shell_ = wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface,
                                          min_version(version, 4));
    } else if (std::strcmp(iface, zlm_shell_v1_interface.name) == 0) {
        // Version 2 brings toplevel_flags (not responding, demands attention); a v1
        // compositor simply never sends them.
        // v4: key grabs; v5: the session lock's state and lock requests. An older
        // compositor is bound at its own version, and the bridge reports what is absent.
        // v6: icons, parents, the bell, capture state, non-inhibitable grabs.
        a.shell_ = wl_registry_bind(reg, name, &zlm_shell_v1_interface, min_version(version, 7));
        // capabilities follows the bind at once; listen before it is dispatched.
        (void)a.bridge_.observe(a.shell_);
    } else if (std::strcmp(iface, "ext_workspace_manager_v1") == 0) {
        // Before the policy bridge (bound after these roundtrips): the compositor names
        // each window's workspace with this client's handles (zlm v7 toplevel_workspace).
        a.workspaces_.bind(reg, name, version);
    } else if (std::strcmp(iface, wp_cursor_shape_manager_v1_interface.name) == 0) {
        a.cursor_shape_ = wl_registry_bind(reg, name, &wp_cursor_shape_manager_v1_interface, 1);
    } else if (std::strcmp(iface, xdg_wm_base_interface.name) == 0 && !a.wm_base_) {
        // Menus and tooltips: xdg_popups of the panel (layer-shell get_popup).
        a.wm_base_ = wl_registry_bind(reg, name, &xdg_wm_base_interface, min_version(version, 3));
        xdg_wm_base_add_listener(static_cast<xdg_wm_base*>(a.wm_base_), &k_wm_base_listener, &a);
#ifdef LUMEN_SHELL_ACTIVATION
    } else if (std::strcmp(iface, xdg_activation_v1_interface.name) == 0) {
        a.activation_ = wl_registry_bind(reg, name, &xdg_activation_v1_interface, 1);
#endif
#ifdef LUMEN_SHELL_FRACTIONAL
    } else if (std::strcmp(iface, wp_viewporter_interface.name) == 0) {
        // With fractional scale: the panel and the launcher render at the output's pixel
        // density and show at their logical size (sharp at 1.25).
        a.viewporter_ = wl_registry_bind(reg, name, &wp_viewporter_interface, 1);
    } else if (std::strcmp(iface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        a.fractional_ = wl_registry_bind(reg, name, &wp_fractional_scale_manager_v1_interface, 1);
#ifdef LUMEN_SHELL_SINGLE_PIXEL
    } else if (std::strcmp(iface, wp_single_pixel_buffer_manager_v1_interface.name) == 0) {
        // A colour background is one pixel the viewport stretches: nothing to render or hold.
        a.single_pixel_ = wl_registry_bind(reg, name, &wp_single_pixel_buffer_manager_v1_interface, 1);
#endif
#endif
#ifdef LUMEN_SHELL_IDLE
    } else if (std::strcmp(iface, ext_idle_notifier_v1_interface.name) == 0) {
        // v1 is enough: get_idle_notification obeys idle inhibitors, which blanking must.
        a.idle_notifier_ = wl_registry_bind(reg, name, &ext_idle_notifier_v1_interface, 1);
    } else if (std::strcmp(iface, zwlr_output_power_manager_v1_interface.name) == 0) {
        a.power_manager_ = wl_registry_bind(reg, name, &zwlr_output_power_manager_v1_interface, 1);
#endif
    }
}

void lx::shell::shell_app::client_globals::on_global(lx::wayland::display& d,
                                                     std::uint32_t name, const char* iface,
                                                     std::uint32_t version) {
#ifdef LUMEN_SHELL_BACKGROUND_EFFECT
    if (std::strcmp(iface, ext_background_effect_manager_v1_interface.name) != 0 ||
        app->background_effect_)
        return;
    // The panels' blur (`[panel] blur`); what it offers comes with the bind. The manager
    // rides the views' connection — the one the panel surfaces belong to.
    auto* manager = static_cast<ext_background_effect_manager_v1*>(
        wl_registry_bind(static_cast<wl_registry*>(d.native_registry()), name,
                         &ext_background_effect_manager_v1_interface, min_version(version, 1)));
    static const ext_background_effect_manager_v1_listener k_effect_listener = {
        .capabilities = [](void* data, ext_background_effect_manager_v1*, uint32_t flags) {
            // May come after the configuration: the panels follow it either way.
            auto& app = *static_cast<shell_app*>(data);
            app.blur_offered_ = (flags & EXT_BACKGROUND_EFFECT_MANAGER_V1_CAPABILITY_BLUR) != 0;
            if (app.panel_blur_ && !app.blur_offered_)
                log_config.info("panel.blur: the compositor offers no blur here; the "
                                "panel stays opaque");
            app.rebuild_panels();
        }};
    app->background_effect_ = manager;
    ext_background_effect_manager_v1_add_listener(manager, &k_effect_listener, app);
#else
    (void)d;
    (void)name;
    (void)iface;
    (void)version;
#endif
}

void lx::shell::shell_app::events::seat_caps(void* data, wl_seat* seat, uint32_t caps) {
    auto& a = self(data);
    const bool has_ptr = (caps & WL_SEAT_CAPABILITY_POINTER) != 0;
    if (has_ptr && !a.pointer_) {
        auto* ptr = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(ptr, &k_pointer_listener, &a);
        a.pointer_ = ptr;
        if (a.cursor_shape_)
            a.cursor_device_ = wp_cursor_shape_manager_v1_get_pointer(
                static_cast<wp_cursor_shape_manager_v1*>(a.cursor_shape_), ptr);
    } else if (!has_ptr && a.pointer_) {
        if (a.cursor_device_)
            wp_cursor_shape_device_v1_destroy(
                static_cast<wp_cursor_shape_device_v1*>(a.cursor_device_));
        a.cursor_device_ = nullptr;
        release_pointer(a.pointer_);
        a.pointer_ = nullptr;
        a.pointer_target_ = pointer_target::none;
    }
    const bool has_kb = (caps & WL_SEAT_CAPABILITY_KEYBOARD) != 0;
    if (has_kb && !a.keyboard_) {
        auto* kb = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(kb, &k_keyboard_listener, &a);
        a.keyboard_ = kb;
    } else if (!has_kb && a.keyboard_) {
        release_keyboard(a.keyboard_);
        a.keyboard_ = nullptr;
    }
}

#ifdef LUMEN_SHELL_ACTIVATION
void lx::shell::shell_app::events::token_done(void* data, xdg_activation_token_v1* tok,
                                              const char* token) {
    auto& a = self(data);
    for (auto& t : a.tokens_)
        if (t.token == tok) {
            a.token_done(t, token);
            return;
        }
    xdg_activation_token_v1_destroy(tok);
}
#endif

// ── Idle policy ──

#ifdef LUMEN_SHELL_IDLE
void lx::shell::shell_app::events::idled(void* data, ext_idle_notification_v1*) {
    auto& a = self(data);
    switch (a.idle_.on_idled()) {
    case idle_action::none:
        return;
    case idle_action::blank:
        if (a.blank_outputs())
            log_idle.info("idle for {} s: powering the outputs off",
                          a.idle_.config().blank_after_s);
        return;
    case idle_action::lock_then_blank:
        // GNOME's order: never dark while unlocked. The outputs go off once `locked` comes
        // (or after 5 s whatever happened, so a broken locker cannot keep them lit).
        a.launch_locker("idle");
        a.set_timer(t_lock_blank, now_ns() + k_lock_blank_wait_ns);
        return;
    }
}

void lx::shell::shell_app::events::locked_idled(void* data, ext_idle_notification_v1*) {
    auto& a = self(data);
    if (!a.idle_.on_locked_idled())
        return;
    if (a.blank_outputs())
        log_idle.info("locked and idle for {} s: powering the outputs off",
                      a.idle_.config().blank_locked_after_s);
}

void lx::shell::shell_app::events::resumed(void* data, ext_idle_notification_v1*) {
    // Nothing to do: input already woke the outputs inside the compositor.
    self(data).idle_.on_resumed();
    if (log_idle.enabled(lx::trace::level::debug))
        log_idle.debug("resumed");
}

void lx::shell::shell_app::events::power_mode(void* data, zwlr_output_power_v1*, uint32_t mode) {
    auto& o = out(data);
    const bool was_off = o.off;
    o.off = mode == ZWLR_OUTPUT_POWER_V1_MODE_OFF;
    if (was_off && !o.off)
        o.app->refresh_clock();
    o.app->arm_clock_timer();
    if (log_idle.enabled(lx::trace::level::debug)) {
        log_idle.debug("output power {} ({})", o.off ? "off" : "on", o.connector);
    }
}

void lx::shell::shell_app::events::power_failed(void* data, zwlr_output_power_v1* p) {
    auto& o = out(data);
    log_idle.warn("output power control failed (output {} went?) — not blanked "
                  "any more",
                  o.connector);
    zwlr_output_power_v1_destroy(p);
    if (o.power == p)
        o.power = nullptr;
}
#endif

bool lx::shell::shell_app::blank_outputs() {
    set_timer(t_lock_blank, 0);
#ifdef LUMEN_SHELL_IDLE
    bool any = false;
    for (auto& o : outputs_)
        any = any || (o->power && !o->off);
    if (!any)
        return false; // already dark (the other timeout, or the lock's blank, came first)
    for (auto& o : outputs_)
        if (o->power && !o->off)
            zwlr_output_power_v1_set_mode(static_cast<zwlr_output_power_v1*>(o->power),
                                          ZWLR_OUTPUT_POWER_V1_MODE_OFF);
    return true;
#else
    return false;
#endif
}

void lx::shell::shell_app::update_locked_notification() {
#ifdef LUMEN_SHELL_IDLE
    const unsigned timeout_ms =
        idle_.locked_timeout_ms(idle_notifier_ != nullptr, power_manager_ != nullptr && power_enabled_);
    if (timeout_ms != 0 && !locked_notification_ && seat_) {
        locked_notification_ = ext_idle_notifier_v1_get_idle_notification(
            static_cast<ext_idle_notifier_v1*>(idle_notifier_), timeout_ms,
            static_cast<wl_seat*>(seat_));
        ext_idle_notification_v1_add_listener(
            static_cast<ext_idle_notification_v1*>(locked_notification_), &k_locked_idle_listener,
            this);
    } else if (timeout_ms == 0 && locked_notification_) {
        ext_idle_notification_v1_destroy(
            static_cast<ext_idle_notification_v1*>(locked_notification_));
        locked_notification_ = nullptr;
    }
#endif
}

void lx::shell::shell_app::setup_idle() {
    if (!config_.idle.enabled) {
        log_idle.info("idle policy none: an external daemon decides (e.g. "
                      "swayidle + wlopm)");
        return;
    }
#ifdef LUMEN_SHELL_IDLE
    const unsigned timeout_ms = idle_.blank_timeout_ms(idle_notifier_ != nullptr,
                                                       power_manager_ != nullptr && !outputs_.empty());
    if (timeout_ms == 0) {
        log_idle.info(
            "no screen blanking:{}{}{}", config_.idle.blank_after_s == 0 ? " --blank-after 0" : "",
            !idle_notifier_ ? " no ext_idle_notifier_v1" : "",
            !power_manager_ || outputs_.empty() ? " no zwlr_output_power_manager_v1" : "");
        return;
    }
    // One power control per output, for outputs that come later too (M13).
    power_enabled_ = true;
    for (auto& o : outputs_)
        add_power(*o);
    if (seat_) {
        idle_notification_ = ext_idle_notifier_v1_get_idle_notification(
            static_cast<ext_idle_notifier_v1*>(idle_notifier_), timeout_ms,
            static_cast<wl_seat*>(seat_));
        ext_idle_notification_v1_add_listener(
            static_cast<ext_idle_notification_v1*>(idle_notification_), &k_idle_listener, this);
    }
    log_idle.info("blanking the outputs after {} s without input", config_.idle.blank_after_s);
#else
    log_idle.info("no screen blanking: built without ext-idle-notify / "
                  "wlr-output-power-management");
#endif
}

void lx::shell::shell_app::teardown_idle() {
#ifdef LUMEN_SHELL_IDLE
    if (locked_notification_)
        ext_idle_notification_v1_destroy(
            static_cast<ext_idle_notification_v1*>(locked_notification_));
    locked_notification_ = nullptr;
    if (idle_notification_)
        ext_idle_notification_v1_destroy(static_cast<ext_idle_notification_v1*>(idle_notification_));
    if (idle_notifier_)
        ext_idle_notifier_v1_destroy(static_cast<ext_idle_notifier_v1*>(idle_notifier_));
    for (auto& o : outputs_) {
        if (o->power)
            zwlr_output_power_v1_destroy(static_cast<zwlr_output_power_v1*>(o->power));
        o->power = nullptr;
    }
    if (power_manager_)
        zwlr_output_power_manager_v1_destroy(
            static_cast<zwlr_output_power_manager_v1*>(power_manager_));
#endif
    power_enabled_ = false;
    idle_notification_ = idle_notifier_ = power_manager_ = nullptr;
}

void lx::shell::shell_app::add_power(output_record& o) {
#ifdef LUMEN_SHELL_IDLE
    if (!power_enabled_ || !power_manager_ || o.power || !o.output)
        return;
    o.power = zwlr_output_power_manager_v1_get_output_power(
        static_cast<zwlr_output_power_manager_v1*>(power_manager_), static_cast<wl_output*>(o.output));
    zwlr_output_power_v1_add_listener(static_cast<zwlr_output_power_v1*>(o.power),
                                      &k_power_listener, &o);
#else
    (void)o;
#endif
}

// ── Outputs ──

lx::shell::shell_app::output_record* lx::shell::shell_app::output_of_panel_surface(void* surface) {
    for (auto& o : outputs_)
        if (o->bar && o->bar->surface() == surface)
            return o.get();
    return nullptr;
}

bool lx::shell::shell_app::any_panel_drawn() const {
    for (const auto& o : outputs_)
        if (o->bar && o->bar->first_frame_committed())
            return true;
    return false;
}

/// The shell's own surfaces other than the strips (ADR-011 N1 as amended by ADR-014: the
/// user bus opens once the shell's first own surface has drawn — strip or not, so a
/// `--no-panel` shell still reaches its notifications, tray and launcher launches).
bool lx::shell::shell_app::any_own_surface_drawn() const {
    for (const auto& o : outputs_)
        if (o->bg && o->bg->shown())
            return true;
    return launcher_.is_open() || switcher_view_.is_open() || note_view_.is_open() ||
           bell_.showing() != 0;
}

void lx::shell::shell_app::set_apps_all(bool open) {
    for (auto& o : outputs_)
        if (o->bar)
            o->bar->set_apps(true, open);
}

void lx::shell::shell_app::set_notice_all(const char* text) {
    for (auto& o : outputs_)
        if (o->bar)
            o->bar->set_notice(text);
}

void lx::shell::shell_app::output_ready(output_record& o) {
    add_power(o);
    if (panels_enabled_ && config_.background_enabled && !o.bg) {
        o.bg = std::make_unique<background>();
        if (auto made = o.bg->create({.display = client_.connected() ? &client_ : nullptr,
                                      .compositor =
                                          client_.native_global(lx::wayland::global_kind::compositor),
                                      .shm = client_.native_global(lx::wayland::global_kind::shm),
                                      .viewporter =
                                          client_.native_global(lx::wayland::global_kind::viewporter),
                                      .fractional = client_.native_global(
                                          lx::wayland::global_kind::fractional_scale),
                                      .single_pixel = client_.native_global(
                                          lx::wayland::global_kind::single_pixel)},
                                     &config_.background, client_slot(o), bg_notify_fd_);
            !made) {
            log_shell.error(made.get_error());
            o.bg.reset();
        }
    }
    if (!panels_enabled_ || o.bar)
        return;
    create_panel(o);
}

/// The output's panel: made at its output's first done, and made again when the panel
/// blur changes (the buffers and the blur effect are picked at create). `--no-panel`
/// makes none (ADR-014 §6 phase 2): the flag gates the strip and nothing else.
void lx::shell::shell_app::create_panel(output_record& o) {
    if (!strip_enabled(config_))
        return;
    o.bar = std::make_unique<panel>();
    o.bar->set_apps(true, launcher_.is_open());
    o.bar->set_action_handler(
        [](panel_action action, int arg, void* user) {
            auto& r = *static_cast<output_record*>(user);
            auto& a = *r.app;
            if (action == panel_action::apps)
                a.toggle_launcher();
            else if (action == panel_action::task && a.launcher_.is_open())
                a.close_launcher();
            else if (action == panel_action::workspace)
                a.workspaces_.activate(arg);
            else if (action == panel_action::workspace_scroll)
                a.scroll_workspaces(r, arg);
        },
        &o);
    o.bar->set_output_name(o.connector);
    // The indicator: this output's workspaces (ext-workspace), a dot on those with windows.
    o.bar->set_workspaces({[](panel_ws_input& in, void* user) {
                               const auto& rec = *static_cast<const output_record*>(user);
                               rec.app->fill_workspace_cells(rec, in);
                           },
                           &o});
    // This output's windows only — the one each overlaps most among the outputs — and of
    // those, the ones on its active workspace (and sticky ones).
    o.bar->set_filter({[](const task_entry& e, void* user) {
                           const auto& rec = *static_cast<const output_record*>(user);
                           const auto& view = rec.app->workspaces_.view();
                           if (!task_on_shown_workspace(
                                   e,
                                   [](const void* ws, void* v) {
                                       return static_cast<const workspace_view*>(v)->is_active(ws);
                                   },
                                   const_cast<workspace_view*>(&view)))
                               return false;
                           const auto& all = rec.app->outputs_;
                           lx::rect2i rects[16];
                           unsigned n = 0;
                           unsigned self = 0;
                           for (const auto& other : all) {
                               if (n == 16 || !other->done)
                                   continue;
                               if (other.get() == &rec)
                                   self = n;
                               rects[n++] = other->logical;
                           }
                           const int at = task_output(e.geometry, rects, n);
                           // A window on no output is listed by the first panel, never lost.
                           return at < 0 ? self == 0 : static_cast<unsigned>(at) == self;
                       },
                       &o});
    o.bar->set_icons({[](task_handle h, const task_entry& e, int px, void* user) {
                          return static_cast<shell_app*>(user)->resolve_icon(h, e, px);
                      },
                      this});
    if (auto created = o.bar->create({.ui = ui_host_.started() ? &ui_host_ : nullptr,
                                      .background_effect = panel_blur_manager()},
                                     bridge_, client_slot(o));
        !created) {
        log_shell.error(created.get_error());
        o.bar.reset();
        return;
    }
    log_shell.info("panel requested on output {} ({}x{}+{}+{})", o.connector, o.logical.width,
                   o.logical.height, o.logical.x, o.logical.y);
    if (desktop_started_)
        attach_widgets(o);
    outputs_moved();
}

void lx::shell::shell_app::rebuild_panels() {
    const bool blur = panel_blur_manager() != nullptr;
    // The popups parented to a panel go with it (the calendar, a tray menu, a tooltip);
    // a press on the going panel is no press.
    close_calendar();
    menu_.close();
    tooltip_.close();
    for (auto& o : outputs_) {
        if (!o->bar || o->bar->blurred() == blur)
            continue;
        if (o->bar.get() == pointer_panel_) {
            pointer_panel_ = nullptr;
            pointer_target_ = pointer_target::none;
        }
        if (pending_menu_output_ == o->name)
            pending_menu_key_ = 0;
        o->bar->destroy();
        o->bar.reset();
        create_panel(*o);
    }
}

lx::shell::panel_clock lx::shell::shell_app::clock_state() {
    panel_clock c{};
    *std::format_to_n(c.text, sizeof(c.text) - 1, "{}", clock_text_).out = '\0';
    c.width = clock_width_;
    c.rev = clock_rev_;
    return c;
}

void lx::shell::shell_app::refresh_clock(bool damage_panels) {
    timespec ts{};
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        const int saved = errno;
        log_shell.error("cannot read realtime clock: errno={}", saved);
        return;
    }
    tzset();
    clock_sample_ = ts.tv_sec;
    const auto formatted = format_clock(clock_sample_, clock_settings_);
    const bool changed = std::strcmp(clock_text_, formatted.panel) != 0;
    *std::format_to_n(clock_text_, sizeof(clock_text_) - 1, "{}", formatted.panel).out = '\0';
    clock_width_ = panel_text_width(clock_text_, 1.f);
    ++clock_rev_;
    if (calendar_.is_open())
        calendar_.update_time(clock_sample_);
    if (damage_panels && (changed || clock_rev_ == 1))
        for (auto& o : outputs_)
            if (o->bar)
                o->bar->clock_changed();
}

bool lx::shell::shell_app::clock_visible() const {
    if (!panels_enabled_ || idle_.lock_state() != shell_lock::unlocked)
        return false;
    for (const auto& o : outputs_)
        if (o->bar && !o->off)
            return true;
    return false;
}

void lx::shell::shell_app::arm_clock_timer() {
    if (clock_timer_fd_ < 0 || clock_timer_failed_)
        return;
    itimerspec its{};
    if (clock_visible()) {
        timespec now{};
        if (clock_gettime(CLOCK_REALTIME, &now) != 0) {
            const int saved = errno;
            log_shell.error("cannot sample realtime clock for timer: errno={}", saved);
            clock_timer_failed_ = true;
            return;
        }
        const long long ns = static_cast<long long>(now.tv_sec) * 1'000'000'000LL + now.tv_nsec;
        const long long next = clock_next_boundary(ns, clock_settings_.show_seconds);
        its.it_value.tv_sec = next / 1'000'000'000LL;
        its.it_value.tv_nsec = next % 1'000'000'000LL;
    }
    if (timerfd_settime(clock_timer_fd_, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET, &its, nullptr) != 0) {
        const int saved = errno;
        log_shell.error("cannot arm realtime clock timer: errno={}", saved);
        clock_timer_failed_ = true;
    }
}

void lx::shell::shell_app::close_calendar() {
    calendar_.close();
    calendar_keyboard_ = false;
    if (output_record* o = output_by_name(calendar_output_); o && o->bar)
        o->bar->set_menu_keyboard(false);
    calendar_output_ = 0;
}

void lx::shell::shell_app::open_calendar(const panel_widget_event& e, output_record& o) {
    if (!o.bar || !o.bar->popup_parent().valid() || !e.serial || e.button != 0x110)
        return;
    pending_menu_key_ = 0;
    if (menu_.is_open())
        menu_.close();
    if (launcher_.is_open())
        close_launcher();
    tooltip_.close();
    set_timer(t_tooltip, 0);
    if (calendar_.is_open() && calendar_output_ == o.name) {
        close_calendar();
        return;
    }
    close_calendar();
    refresh_clock(false);
    calendar_output_ = o.name;
    o.bar->set_menu_keyboard(true);
    calendar_keyboard_ = true;
    const bool opened = calendar_.open(o.bar->popup_parent(), e.cell, e.serial, clock_settings_,
                                       clock_sample_,
                                       [](unsigned serial, void* user) {
                                           static_cast<shell_app*>(user)->on_calendar_settings(serial);
                                       },
                                       this);
    if (!opened)
        close_calendar();
}

void lx::shell::shell_app::on_calendar_settings(unsigned serial) {
    ensure_catalog();
    const desktop_entry* entry = catalog_.find("org.lumen.Settings.desktop");
    if (!entry || !entry->listed()) {
        show_notice("Lumen Settings is not installed");
        return;
    }
    const char* home = std::getenv("HOME");
    auto prepared = std::make_unique<prepared_launch>();
    const launch_failure failure = prepare_entry_launch(*entry, catalog_, home ? home : "/", *prepared);
    if (failure != launch_failure::none) {
        report_failure(entry->id.data(), entry->name.data(), failure, nullptr, 0, nullptr);
        return;
    }
    begin_launch(std::move(prepared), serial, calendar_.host_surface()->wl().native());
    close_calendar();
}

void lx::shell::shell_app::fill_workspace_cells(const output_record& o, panel_ws_input& in) const {
    in.count = 0;
    if (!o.output || !workspaces_.synced())
        return;
    const workspace_view& view = workspaces_.view();
    int ids[k_max_ws_cells];
    const unsigned n = view.of_output(o.output, ids, k_max_ws_cells);
    task_handle tasks[k_max_tasks];
    const unsigned nt = bridge_.model().ordered(tasks, k_max_tasks);
    for (unsigned i = 0; i < n; ++i) {
        const shell_workspace* w = view.get(ids[i]);
        if (!w)
            continue;
        panel_ws_item& item = in.items[in.count++];
        *std::format_to_n(item.name, sizeof(item.name) - 1, "{}", w->name).out = '\0';
        item.id = ids[i];
        item.rev = w->rev;
        item.flags = ((w->state & shell_ws_active) ? ws_cell_active : 0u) |
                     ((w->state & shell_ws_urgent) ? ws_cell_urgent : 0u);
        for (unsigned t = 0; t < nt; ++t)
            if (const task_entry* e = bridge_.model().get(tasks[t]); e && e->workspace == w->proxy) {
                item.flags |= ws_cell_occupied;
                break;
            }
    }
}

void lx::shell::shell_app::scroll_workspaces(const output_record& o, int dir) {
    const workspace_view& view = workspaces_.view();
    int ids[k_max_ws_cells];
    const unsigned n = view.of_output(o.output, ids, k_max_ws_cells);
    for (unsigned i = 0; i < n; ++i) {
        const shell_workspace* w = view.get(ids[i]);
        if (!w || !(w->state & shell_ws_active))
            continue;
        const long long next = static_cast<long long>(i) + (dir > 0 ? 1 : -1);
        if (next >= 0 && next < static_cast<long long>(n))
            workspaces_.activate(ids[next]);
        return;
    }
}

void lx::shell::shell_app::outputs_moved() {
    for (auto& o : outputs_)
        if (o->bar)
            o->bar->filter_changed();
}

void lx::shell::shell_app::destroy_output(output_record& o) {
    if (calendar_output_ == o.name)
        close_calendar();
    if (o.bar.get() == pointer_panel_) {
        pointer_panel_ = nullptr;
        if (pointer_target_ == pointer_target::panel)
            pointer_target_ = pointer_target::none;
    }
    if (o.bar)
        o.bar->destroy();
    o.bar.reset();
    o.bg.reset();
#ifdef LUMEN_SHELL_IDLE
    if (o.power)
        zwlr_output_power_v1_destroy(static_cast<zwlr_output_power_v1*>(o.power));
#endif
    o.power = nullptr;
    if (o.xdg)
        zxdg_output_v1_destroy(static_cast<zxdg_output_v1*>(o.xdg));
    o.xdg = nullptr;
    if (o.output) {
        if (wl_output_get_version(static_cast<wl_output*>(o.output)) >= WL_OUTPUT_RELEASE_SINCE_VERSION)
            wl_output_release(static_cast<wl_output*>(o.output));
        else
            wl_output_destroy(static_cast<wl_output*>(o.output));
    }
    o.output = nullptr;
}

void lx::shell::shell_app::remove_output(unsigned name) {
    if (calendar_output_ == name)
        close_calendar();
    for (auto it = outputs_.begin(); it != outputs_.end(); ++it) {
        if ((*it)->name != name)
            continue;
        log_shell.info("output {} removed: its panel goes", (*it)->connector);
        if (menu_output_ == name)
            menu_.close();
        if (tooltip_output_ == name) {
            tooltip_.close();
            set_timer(t_tooltip, 0);
            tooltip_key_ = 0;
        }
        if (pending_menu_output_ == name)
            pending_menu_key_ = 0;
        if (notify_output_ == name) {
            note_view_.close(); // shown again on another output after this dispatch
            notify_output_ = 0;
        }
        workspaces_.view().forget_output((*it)->output);
        destroy_output(**it);
        outputs_.erase(it);
        outputs_moved();
        return;
    }
}

lx::shell::shell_app::output_record* lx::shell::shell_app::launcher_output() {
    output_record* first = nullptr;
    output_record* pointed = nullptr;
    lx::rect2i rects[16];
    output_record* recs[16];
    unsigned n = 0;
    for (auto& o : outputs_) {
        if (!o->done)
            continue;
        if (!first)
            first = o.get();
        // The strip's own pointer tracking and the panel's report (io.lumen.Shell
        // SetPointerOutput, §5.3) mean the same thing: the output the pointer is over.
        if (o->name == last_panel_output_ ||
            (dbus_pointer_output_[0] && std::strcmp(o->connector, dbus_pointer_output_) == 0))
            pointed = o.get();
        if (n < 16) {
            recs[n] = o.get();
            rects[n++] = o->logical;
        }
    }
    // The active window's output (KRunner's "active screen").
    if (const task_entry* e = bridge_.model().get(bridge_.model().focused())) {
        const int at = task_output(e->geometry, rects, n);
        if (at >= 0)
            return recs[at];
    }
    return pointed ? pointed : first;
}

int lx::shell::shell_app::fail(const char* what) {
    log_shell.error("{}", what);
    return 1;
}

// ── Timers ──

void lx::shell::shell_app::set_timer(timer_slot slot, long long deadline_ns) {
    deadline_[slot] = deadline_ns;
    arm_timer();
}

void lx::shell::shell_app::arm_timer() {
    if (timer_fd_ < 0)
        return;
    long long earliest = 0;
    for (long long d : deadline_)
        if (d && (!earliest || d < earliest))
            earliest = d;
    itimerspec its{};
    if (earliest) {
        its.it_value.tv_sec = earliest / 1000000000LL;
        its.it_value.tv_nsec = earliest % 1000000000LL;
        if (its.it_value.tv_sec == 0 && its.it_value.tv_nsec == 0)
            its.it_value.tv_nsec = 1;
    }
    (void)timerfd_settime(timer_fd_, TFD_TIMER_ABSTIME, &its, nullptr);
}

void lx::shell::shell_app::on_timer() {
    std::uint64_t expirations = 0;
    (void)!read(timer_fd_, &expirations, sizeof(expirations));
    const long long now = now_ns();
    if (deadline_[t_notice] && deadline_[t_notice] <= now) {
        deadline_[t_notice] = 0;
        set_notice_all(nullptr);
        // The panel link's notice shares the strip notice's lifetime (§5.3).
        dbus_shell_.expire_notice(now);
    }
    if (deadline_[t_debounce] && deadline_[t_debounce] <= now) {
        deadline_[t_debounce] = 0;
        if (launcher_.is_open() && catalog_.stale()) {
            catalog_.scan();
            launcher_.catalog_changed();
        }
    }
    if (deadline_[t_token] && deadline_[t_token] <= now) {
        deadline_[t_token] = 0;
        expire_tokens(now);
    }
    if (deadline_[t_relaunch] && deadline_[t_relaunch] <= now) {
        deadline_[t_relaunch] = 0;
        if (idle_.lock_state() == shell_lock::abandoned)
            launch_locker("relaunch after the locker exited");
    }
    if (deadline_[t_bell] && deadline_[t_bell] <= now) {
        bell_.expire(now);
        deadline_[t_bell] = bell_.deadline();
    }
    if (deadline_[t_switcher] && deadline_[t_switcher] <= now) {
        deadline_[t_switcher] = 0;
        open_switcher();
    }
    if (deadline_[t_notify] && deadline_[t_notify] <= now) {
        deadline_[t_notify] = 0;
        (void)notes_.expire(now); // NotificationClosed(1) through the sink
    }
    if (deadline_[t_prepare] && deadline_[t_prepare] <= now) {
        deadline_[t_prepare] = 0;
        // What the first Super press would otherwise do between the key and its frame:
        // shape the entries' names and rasterise their glyphs (the panel's font at another
        // size, the search field's), at the scale of the output it would open on.
        if (!launcher_.is_open()) {
            ensure_catalog();
            output_record* o = launcher_output();
            const int w = o && o->logical.width > 0 ? o->logical.width : 1024;
            const int h = o && o->logical.height > 0 ? o->logical.height : 768;
            launcher_.prepare(w, h, k_panel_height, o && o->bar ? o->bar->scale120() : 120u);
        }
    }
    if (deadline_[t_tooltip] && deadline_[t_tooltip] <= now) {
        deadline_[t_tooltip] = 0;
        show_tooltip();
    }
    if (deadline_[t_lock_blank] && deadline_[t_lock_blank] <= now) {
        deadline_[t_lock_blank] = 0;
        // The lock did not come in time: dark anyway (the compositor keeps it locked if it
        // comes later; nothing of the session shows while it is off).
        if (idle_.idle() && blank_outputs())
            log_idle.info("idle: no lock within 5 s — powering the outputs off anyway");
    }
    arm_timer();
}

// ── zlm v6: icons and the bell ──

const std::uint32_t* lx::shell::shell_app::resolve_icon(task_handle h, const task_entry& e, int px) {
    // 1. The name the window gave (xdg-toplevel-icon-v1), in the icon theme.
    if (e.icon_name[0])
        if (const std::uint32_t* p = icons_.lookup(e.icon_name, px))
            return p;
    // 2. Its own pixel buffers: the one nearest the size, resampled once per revision.
    policy_bridge::icon_image images[policy_bridge::k_icon_images];
    if (const unsigned n = bridge_.icon_images(h, images, policy_bridge::k_icon_images); n > 0) {
        // Two sizes are in use (the panel's and the switcher's): one cache each, so neither
        // resamples again for the other.
        icon_cache& c = px > 32 ? icon_cache_large_[h.index] : icon_cache_[h.index];
        if (c.gen != h.gen || c.rev != e.icon_rev || c.px != px || c.pixels.empty()) {
            // The smallest buffer at least as large as asked, else the largest.
            const policy_bridge::icon_image* best = nullptr;
            for (unsigned i = 0; i < n; ++i) {
                const auto& im = images[i];
                if (!best || (im.size >= px && (best->size < px || im.size < best->size)) ||
                    (best->size < px && im.size > best->size))
                    best = &im;
            }
            c.gen = h.gen;
            c.rev = e.icon_rev;
            c.px = px;
            c.pixels.assign(static_cast<std::size_t>(px) * static_cast<std::size_t>(px), 0u);
            resample_icon(best->pixels, best->size, c.pixels.data(), px);
        }
        return c.pixels.data();
    }
    // 3. The app id as an icon name (foot, org.gtk.Demo4), then its desktop entry's Icon=.
    if (e.app_id[0]) {
        if (const std::uint32_t* p = icons_.lookup(e.app_id, px))
            return p;
        ensure_catalog();
        if (const desktop_entry* d = catalog_.find(e.app_id); d && !d->icon.empty()) {
            char name[256];
            *std::format_to_n(name, sizeof(name) - 1, "{}", d->icon).out = '\0';
            if (const std::uint32_t* p = icons_.lookup(name, px))
                return p;
        }
    }
    return nullptr;
}

void lx::shell::shell_app::on_bell(task_handle h) {
    if (idle_.lock_state() != shell_lock::unlocked || outputs_.empty())
        return;
    const long long now = now_ns();
    lx::rect2i rects[16];
    unsigned n = 0;
    for (const auto& o : outputs_)
        if (n < 16 && o->done)
            rects[n++] = o->logical;
    bool flashed = false;
    if (const task_entry* e = bridge_.model().get(h); e && e->geometry.width > 0) {
        // The window's rect on the output it overlaps most (a flash is a layer surface of
        // one output).
        const int at = task_output(e->geometry, rects, n);
        unsigned i = 0;
        for (const auto& o : outputs_) {
            if (!o->done)
                continue;
            if (static_cast<int>(i++) != at)
                continue;
            const lx::rect2i& L = o->logical;
            const int x0 = e->geometry.x > L.x ? e->geometry.x : L.x;
            const int y0 = e->geometry.y > L.y ? e->geometry.y : L.y;
            const int x1 = e->geometry.x + e->geometry.width < L.x + L.width
                               ? e->geometry.x + e->geometry.width
                               : L.x + L.width;
            const int y1 = e->geometry.y + e->geometry.height < L.y + L.height
                               ? e->geometry.y + e->geometry.height
                               : L.y + L.height;
            flashed = bell_.flash(client_slot(*o), {x0 - L.x, y0 - L.y, x1 - x0, y1 - y0}, now);
        }
    }
    if (!flashed) {
        // No window (or not on screen): the panel strip of the output the user works on.
        if (output_record* o = launcher_output(); o && o->logical.width > 0)
            flashed = bell_.flash(client_slot(*o), {0, 0, o->logical.width, k_panel_height}, now);
    }
    if (flashed)
        set_timer(t_bell, bell_.deadline());
}

// ── Lock policy ──

void lx::shell::shell_app::launch_locker(const char* why) {
    if (!idle_.can_lock())
        return;
    const char* home = std::getenv("HOME");
    desktop_entry e{};
    e.id = "locker"; // unit app-lumen-locker@<random>.service
    e.name = "the screen locker";
    e.exec = idle_.config().lock_command;
    auto p = std::make_unique<prepared_launch>();
    // Resolved through the catalog's PATH, as every launch.
    ensure_catalog();
    const launch_failure f = prepare_entry_launch(e, catalog_, home ? home : "/", *p);
    if (f != launch_failure::none) {
        report_failure("locker", "the screen locker", f, nullptr, 0, nullptr);
        return;
    }
    idle_.note_locker_started(now_ns());
    log_lock.info("lock: starting {} ({})", p->program, why);
    // No activation token: a locker's surfaces take the keyboard as lock surfaces.
    start_launch(*p, nullptr);
}

void lx::shell::shell_app::on_lock_state(unsigned state) {
    const shell_lock s = state <= 3 ? static_cast<shell_lock>(state) : shell_lock::locked;
    const bool blank = idle_.on_lock_state(s);
    if (s != shell_lock::unlocked) {
        close_calendar();
        arm_clock_timer();
        // Nothing of the shell is shown or reachable while locked (the compositor's doing);
        // what it had open is dropped, so the unlocked desktop comes back as it should.
        if (launcher_.is_open())
            close_launcher();
        if (switcher_.active())
            finish_switch(false, "locked");
        menu_.close();
        tooltip_.close();
        set_timer(t_tooltip, 0);
        pointer_target_ = pointer_target::none;
    }
    if (s == shell_lock::abandoned) {
        const long long delay = idle_.relaunch_delay(now_ns());
        if (delay < 0) {
            if (idle_.can_lock())
                log_lock.error(
                    "the locker keeps exiting: not starting it again — the session stays locked "
                    "(loginctl unlock-session unlocks it)");
        } else if (delay == 0) {
            launch_locker("the locker exited");
        } else {
            set_timer(t_relaunch, now_ns() + delay);
        }
    } else {
        set_timer(t_relaunch, 0);
    }
    if (s == shell_lock::unlocked) {
        set_timer(t_lock_blank, 0);
        refresh_clock();
    }
    arm_clock_timer();
    // Notifications arriving while locked wait (their timers too) and show after the unlock
    // (design-session-and-wm N.4); nothing of the shell is shown over the lock anyway.
    notes_.set_locked(s != shell_lock::unlocked, now_ns());
    if (blank && blank_outputs())
        log_idle.info("locked: powering the outputs off");
    update_locked_notification();
}

void lx::shell::shell_app::on_lock_requested(unsigned reason) {
    if (!idle_.on_lock_requested()) {
        if (!idle_.can_lock())
            log_lock.info("lock requested, but no --lock-command is set");
        return;
    }
    launch_locker(reason == 1 ? "before sleep" : "logind Lock");
}

// ── Keyboard ──

void lx::shell::shell_app::on_key(unsigned, unsigned, bool) {
    // Every view's keys arrive through its ui tree (P5-7, P5-8); the raw keyboard routes
    // nothing.
}

// ── The canvas views' seat input (the ui host's unrouted frames; P5-6) ──────────────

void lx::shell::shell_app::view_input::on_unrouted_pointer(lx::wayland::seat& s,
                                                           const lx::wayland::pointer_frame& f) {
    // Every canvas view but nothing else is left: the menus' popups are host surfaces now
    // (P5-8), routed by the context.
    (void)s;
    (void)f;
    (void)app;
}

void lx::shell::shell_app::view_input::on_unrouted_keyboard_focus(
    lx::wayland::seat& s, lx::wayland::surface* target, std::uint32_t serial, bool entered) {
    // The launcher's keyboard focus is its ui host surface's now (P5-7: the surface's own
    // focus handler closes it when the keyboard leaves, unless its menu took it); the
    // unrouted focus is a canvas view's — the menus'.
    (void)s;
    (void)target;
    (void)serial;
    (void)entered;
}

void lx::shell::shell_app::view_input::on_unrouted_key(lx::wayland::seat& s,
                                                       const lx::wayland::key_event& e) {
    // Nothing routes here any more: the menus' popups are host surfaces (P5-8).
    (void)s;
    (void)e;
}

// ── Launching ──

void lx::shell::shell_app::ensure_catalog() {
    if (catalog_.scanned() && !catalog_.stale())
        return;
    catalog_.scan();
    launcher_.catalog_changed();
    set_timer(t_debounce, 0);
}

void lx::shell::shell_app::open_launcher() {
    close_calendar();
    pending_menu_key_ = 0;
    ensure_catalog();
    // On the active window's output, else the one whose panel was pointed at last (M13),
    // sized to its logical rect (xdg-output).
    output_record* o = launcher_output();
    const int w = o && o->logical.width > 0 ? o->logical.width : 1024;
    const int h = o && o->logical.height > 0 ? o->logical.height : 768;
    if (!launcher_.open(w, h, k_panel_height, o ? client_slot(*o) : ~0u)) {
        log_shell.warn("launcher: cannot open");
        return;
    }
    if (o && log_shell.enabled(lx::trace::level::debug)) {
        log_shell.debug("launcher on output {}", o->connector);
    }
    set_apps_all(true);
    // The panel link follows (§5.3's LauncherOpen), like every later toggle.
    dbus_shell_.launcher_open_changed(true);
    // A panel notice belongs to the closed launcher; the launcher has its own status row.
    set_notice_all(nullptr);
    // The timer stays armed: report_failure set its deadline to the panel link notice's
    // too (§5.3), and on_timer's branch is the only thing that ever expires that one —
    // cancelling here would serve a dead failure text on io.lumen.Shell forever.
}

void lx::shell::shell_app::close_launcher() {
    // A menu over the launcher goes first: a popup does not outlive its parent.
    if (menu_kind_ == menu_kind::launcher)
        menu_.close();
    launcher_.close();
    dbus_shell_.launcher_open_changed(false);
    set_apps_all(false);
    set_timer(t_debounce, 0);
}

void lx::shell::shell_app::launcher_menu_closed() {
    if (!launcher_.is_open() || launcher_.keyboard_present() || launcher_refocus_)
        return;
    // The compositor gives the keyboard back to the launcher when the menu goes (Escape, a
    // click outside) unless something else took it (a window activated meanwhile). Its
    // enter, if any, comes before the answer to a round trip sent now.
    static constexpr wl_callback_listener k_refocus = {
        .done =
            [](void* data, wl_callback* cb, uint32_t) {
                auto& a = *static_cast<shell_app*>(data);
                wl_callback_destroy(cb);
                a.launcher_refocus_ = nullptr;
                if (a.launcher_.is_open() && !a.launcher_.keyboard_present() &&
                    a.menu_kind_ == menu_kind::none) {
                    a.close_launcher();
                }
            },
    };
    auto* cb = wl_display_sync(static_cast<wl_display*>(display_));
    if (!cb)
        return;
    wl_callback_add_listener(cb, &k_refocus, this);
    launcher_refocus_ = cb;
}

void lx::shell::shell_app::toggle_launcher() {
    if (launcher_.is_open())
        close_launcher();
    else
        open_launcher();
}

void lx::shell::shell_app::show_notice(const char* text) {
    if (launcher_.is_open()) {
        launcher_.set_notice(text);
        return;
    }
    set_notice_all(text);
    set_timer(t_notice, now_ns() + k_notice_ns);
}

void lx::shell::shell_app::report_failure(const char* id, const char* name, launch_failure f,
                                          const char* detail, int error_number, const char* unit) {
    char reason[160];
    if (f == launch_failure::exec_error || f == launch_failure::spawn_error)
        *std::format_to_n(reason, sizeof(reason) - 1, "{}", std::strerror(error_number)).out = '\0';
    else if (f == launch_failure::systemd_error)
        *std::format_to_n(reason, sizeof(reason) - 1, "systemd error {}",
                          detail ? detail : "").out = '\0';
    else
        *std::format_to_n(reason, sizeof(reason) - 1, "{}", launch_failure_text(f)).out = '\0';
    char text[320];
    *std::format_to_n(text, sizeof(text) - 1, "Could not start {}: {}",
                      name && *name ? name : id, reason).out = '\0';
    show_notice(text);
    // The panel link's transient notice (§5.3), exactly while the strip's own one shows:
    // the launcher's status row covers the failure while the launcher is open.
    if (!launcher_.is_open() && dbus_shell_.attached())
        dbus_shell_.launch_failed(id, name && *name ? name : id, text, now_ns());
    // Once per (desktop ID, reason) per catalog generation: a broken entry clicked ten
    // times is one line.
    if (warned_gen_ != catalog_.generation()) {
        warned_.clear();
        warned_gen_ = catalog_.generation();
    }
    for (const auto& w : warned_)
        if (w.first == id && w.second == f)
            return;
    warned_.emplace_back(id, f);
    if (unit && *unit)
        log_apps.warn("apps: {} ({}): {} ({}; journalctl --user -u '{}')", text, id, reason,
                      detail ? detail : "", unit);
    else
        log_apps.warn("apps: {} ({})", text, id);
}

void lx::shell::shell_app::on_outcome(const launch_outcome& o) {
    if (o.failure != launch_failure::none) {
        report_failure(o.id, o.name, o.failure, o.detail, o.error_number, o.unit);
        return;
    }
    constexpr auto lvl = lx::trace::level::info;
    if (o.forked && o.unit[0])
        log_apps.log(lvl, "apps: launched {} pid={} in {}", o.id, o.pid, o.unit);
    else if (o.forked)
        log_apps.log(lvl, "apps: launched {} pid={} (double fork)", o.id, o.pid);
    else
        log_apps.log(lvl, "apps: launched {} as {}", o.id, o.unit);
}

void lx::shell::shell_app::launch_entry(unsigned entry, unsigned serial, bool other_gpu) {
    const desktop_entry* e = catalog_.entry(entry);
    if (!e)
        return;
    const char* home = std::getenv("HOME");
    auto p = std::make_unique<prepared_launch>();
    const launch_failure f = prepare_entry_launch(*e, catalog_, home ? home : "/", *p);
    if (other_gpu)
        p->non_default_gpu = !p->non_default_gpu;
    if (f != launch_failure::none) {
        char id[128];
        *std::format_to_n(id, sizeof(id) - 1, "{}", e->id).out = '\0';
        report_failure(id, e->name.data(), f, nullptr, 0, nullptr);
        return; // the launcher stays open, showing why
    }
    // The token request names the launcher's surface: it is sent before the surface goes.
    begin_launch(std::move(p), serial, launcher_.surface());
    close_launcher();
}

void lx::shell::shell_app::launch_terminal(unsigned serial) {
    const char* home = std::getenv("HOME");
    ensure_catalog();
    auto p = std::make_unique<prepared_launch>();
    const launch_failure f = prepare_terminal_launch(catalog_, home ? home : "/", *p);
    if (f != launch_failure::none) {
        report_failure("terminal", "a terminal", f, nullptr, 0, nullptr);
        return;
    }
    void* surface = launcher_.is_open() ? launcher_.surface()
                    : pointer_panel_       ? pointer_panel_->surface()
                                           : nullptr;
    for (auto& o : outputs_)
        if (!surface && o->bar)
            surface = o->bar->surface();
    begin_launch(std::move(p), serial, surface);
    if (launcher_.is_open())
        close_launcher();
}

bool lx::shell::shell_app::request_token(pending_token&& req, unsigned serial, void* surface,
                                         const char* app_id) {
#ifdef LUMEN_SHELL_ACTIVATION
    if (activation_ && seat_) {
        for (auto& t : tokens_) {
            if (t.token)
                continue;
            // The triggering input's serial: a key press, a click or a grab activation —
            // each a press delivered to this client, so the compositor finds the token
            // grantable and the window it is handed to may take focus.
            auto* tok = xdg_activation_v1_get_activation_token(
                static_cast<xdg_activation_v1*>(activation_));
            xdg_activation_token_v1_add_listener(tok, &k_token_listener, this);
            if (serial)
                xdg_activation_token_v1_set_serial(tok, serial, static_cast<wl_seat*>(seat_));
            if (app_id && *app_id)
                xdg_activation_token_v1_set_app_id(tok, app_id);
            // No set_surface: the views' surfaces live on the second connection
            // (lx.wayland.client) and this token on the raw one — the surface's object id
            // means nothing there and the compositor rejects the request (P5-6). The
            // surface is advisory (the compositor logs it only); the serial names the input.
            (void)surface;
            xdg_activation_token_v1_commit(tok);
            t = std::move(req);
            t.token = tok;
            t.deadline_ns = now_ns() + k_token_timeout_ns;
            long long earliest = 0;
            for (const auto& o : tokens_)
                if (o.token && (!earliest || o.deadline_ns < earliest))
                    earliest = o.deadline_ns;
            set_timer(t_token, earliest);
            return true;
        }
    }
#else
    (void)req;
    (void)serial;
    (void)surface;
    (void)app_id;
#endif
    return false;
}

void lx::shell::shell_app::begin_launch(std::unique_ptr<prepared_launch> p, unsigned serial,
                                        void* surface) {
    pending_token t{};
    t.what = pending_token::purpose::launch;
    const std::string id = p->id;
    t.launch = std::move(p);
    if (request_token(std::move(t), serial, surface, id.c_str()))
        return;
    // No activation (or eight tokens in flight): at once, without one.
    if (t.launch)
        start_launch(*t.launch, nullptr);
}

void lx::shell::shell_app::token_done(pending_token& t, const char* token) {
#ifdef LUMEN_SHELL_ACTIVATION
    xdg_activation_token_v1_destroy(static_cast<xdg_activation_token_v1*>(t.token));
#endif
    t.token = nullptr;
    t.deadline_ns = 0;
    switch (t.what) {
    case pending_token::purpose::launch: {
        std::unique_ptr<prepared_launch> p = std::move(t.launch);
        if (p)
            start_launch(*p, token);
        break;
    }
    case pending_token::purpose::notify_action:
        note_server_.action_invoked(t.id, t.key.c_str(), token, now_ns());
        break;
    case pending_token::purpose::tray_activate:
        tray_.activate(t.id, t.x, t.y, token, t.secondary);
        break;
    }
    t.launch.reset();
    t.key.clear();
}

void lx::shell::shell_app::expire_tokens(long long now) {
    long long earliest = 0;
    for (auto& t : tokens_) {
        if (!t.token)
            continue;
        if (t.deadline_ns <= now) {
            if (log_apps.enabled(lx::trace::level::debug))
                log_apps.debug("apps: no activation token within 100 ms: going on without one");
            token_done(t, nullptr);
        } else if (!earliest || t.deadline_ns < earliest) {
            earliest = t.deadline_ns;
        }
    }
    deadline_[t_token] = earliest;
}

void lx::shell::shell_app::start_launch(const prepared_launch& p, const char* token) {
    const char* display = config_.display;
    if (!display || !*display)
        display = std::getenv("WAYLAND_DISPLAY");
    if (!display || !*display)
        display = "wayland-0";
    if (log_apps.enabled(lx::trace::level::debug)) {
        log_apps.debug("apps: starting {} ({}) token={}", p.id, p.program, token ? "yes" : "no");
    }
    apps_.start(p, token ? token : "", display);
}

// ── Main loop ──

int lx::shell::shell_app::run() {
    // This loop (and the lx.wayland.client connection and the panels it drives) runs on the
    // shell's one UI thread: the main thread, marked as such as in lx.app and the compositor
    // (lx.wayland.client asserts the dispatching affinity at its entry points).
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    // The panel's faces from the last run's fontconfig answers: its first paint does not wait
    // for fontconfig to start.
    lx::text::face_cache::shared().persist_matches();
    // Signals arrive as readable data on an fd the loop already polls: the handler cannot
    // interrupt a libwayland call halfway, and shutdown is an ordinary loop exit.
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &mask, nullptr) != 0)
        return fail("sigprocmask failed");
    const int sfd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
    if (sfd < 0)
        return fail("signalfd failed");
    timer_fd_ = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    clock_timer_fd_ = timerfd_create(CLOCK_REALTIME, TFD_CLOEXEC | TFD_NONBLOCK);
    if (clock_timer_fd_ < 0) {
        const int saved = errno;
        log_shell.error("cannot create realtime clock timerfd: errno={}", saved);
        close(sfd);
        teardown();
        return 1;
    }
    calendar_.init(ui_host_);
    bg_notify_fd_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    // zlm_shell_v1 v5: lock_state is sent right after the bind, before attach returns.
    bridge_.set_lock_handlers(
        [](unsigned state, void* user) { static_cast<shell_app*>(user)->on_lock_state(state); },
        [](unsigned reason, void* user) {
            static_cast<shell_app*>(user)->on_lock_requested(reason);
        },
        this);
    // zlm_shell_v1 v7: the configuration arrives right after the bind (before the panels and
    // the idle policy are set up, which then start from it), the actions whenever bound keys
    // are pressed.
    bridge_.set_config_handlers(
        [](std::string_view bytes, unsigned generation, void* user) {
            static_cast<shell_app*>(user)->on_config(bytes, generation);
        },
        [](unsigned generation, bool applied, unsigned errors, unsigned warnings,
           std::span<const policy_bridge::config_line> lines, void* user) {
            static_cast<shell_app*>(user)->on_config_done(generation, applied, errors, warnings,
                                                          lines);
        },
        [](const char* action, const char* argument, unsigned serial, unsigned, void* user) {
            (void)argument;
            static_cast<shell_app*>(user)->on_action(action, argument, serial);
        },
        this);

    // zlm_shell_v1 v7 held actions: the window switcher (Alt+Tab).
    bridge_.set_hold_handlers(
        {.begin = [](const char* action, const char*, unsigned, unsigned time_ms, void* user) {
             static_cast<shell_app*>(user)->on_hold_begin(action, time_ms);
         },
         .key = [](unsigned keysym, unsigned mods, const char* binding, unsigned, unsigned,
                   void* user) { static_cast<shell_app*>(user)->on_hold_key(keysym, mods, binding); },
         .released = [](unsigned, unsigned, void* user) {
             static_cast<shell_app*>(user)->finish_switch(true, "released");
         },
         .cancelled = [](void* user) {
             static_cast<shell_app*>(user)->finish_switch(false, "cancelled by the compositor");
         },
         .user = this});
    // A workspace handle that goes: no window names it any more (its proxy is destroyed).
    workspaces_.set_removed_handler(
        [](void* proxy, void* user) {
            static_cast<shell_app*>(user)->bridge_.model().forget_workspace(proxy);
        },
        this);
    auto* d = wl_display_connect(config_.display);
    if (!d) {
        close(sfd);
        log_shell.error("cannot connect to the Wayland display {}",
                        config_.display ? config_.display : "($WAYLAND_DISPLAY)");
        return 1;
    }
    display_ = d;
    // The views (launcher, panels, background, switcher, bell) draw through their own
    // lx.wayland.client connection; the raw one keeps zlm_shell_v1 and the seat. The
    // handler set before the connect hears its globals as they are announced (the
    // panels' background-effect manager is bound there, on the panels' own connection).
    client_globals_.app = this;
    client_.set_global_handler(&client_globals_);
    if (auto connected = client_.connect({.name = config_.display}); !connected) {
        log_shell.error(connected.get_error());
        close(sfd);
        return fail("lx.wayland.client connection failed");
    }
    // The UI host context on it: the panel is an lx.ui tree on a layer surface there
    // (ADR-010 Phase 5 P5-6). Its loop is never run — the shell's own loop drives the
    // panels' frames; the theme loads at start (a panel paints with whatever is active).
    if (auto started = ui_host_.start(client_, ui_loop_, {.watch_theme = 0, .async_icons = false});
        !started) {
        log_shell.error(started.get_error());
        close(sfd);
        return fail("lx.ui.host context failed to start");
    }
    // The canvas views' input: every frame the context does not route to a ui tree of its
    // own comes here (the launcher, the notification stack, the switcher, the menus).
    view_input_.app = this;
    ui_host_.set_unrouted_input_handler(&view_input_);
    auto* reg = wl_display_get_registry(d);
    registry_ = reg;
    wl_registry_add_listener(reg, &k_registry_listener, this);
    // First roundtrip: the globals, bound as announced. Second: the binds themselves —
    // a compositor that does not take this process for its shell answers zlm_shell_v1
    // with a protocol error here, before anything is drawn.
    if (wl_display_roundtrip(d) < 0 || wl_display_roundtrip(d) < 0) {
        describe_connection_error(d, "zlm_shell_v1 bind rejected (is this the compositor's "
                                     "configured shell binary? see its 'privileged global' "
                                     "warning)");
        close(sfd);
        return 1;
    }
    if (!compositor_ || compositor_version_ < 4 || !shm_ || !layer_shell_ || !shell_) {
        close(sfd);
        log_shell.error("missing globals:{}{}{}{}", !compositor_ || compositor_version_ < 4
                             ? " wl_compositor(v4+)" : "",
                         !shm_ ? " wl_shm" : "", !layer_shell_ ? " zwlr_layer_shell_v1" : "",
                         !shell_ ? " zlm_shell_v1" : "");
        return 1;
    }
    if (!seat_)
        log_shell.warn("no wl_seat: the panel takes no input");
    if (!activation_)
        log_apps.info("apps: no xdg_activation_v1: launched windows get no activation token");

    if (auto attached = bridge_.attach(shell_); !attached) {
        log_shell.error(attached.get_error());
        close(sfd);
        return 1;
    }
    // One panel per output (M13): those known now get theirs here, later ones at their
    // first wl_output.done.
    panels_enabled_ = true;
    for (auto& o : outputs_)
        if (o->done)
            output_ready(*o);
    catalog_.configure(catalog_config::from_env());
    apps_.configure_from_env();
    apps_.set_outcome_handler(
        [](const launch_outcome& o, void* user) { static_cast<shell_app*>(user)->on_outcome(o); },
        this);
    launcher_.init({.ui = ui_host_.started() ? &ui_host_ : nullptr,
                    .icons = [](const char* name, int px, void* user) {
                        return static_cast<shell_app*>(user)->icons_.lookup(name, px);
                    },
                    .icons_user = this},
                   catalog_,
                   [](unsigned entry, unsigned serial, void* user) {
                       static_cast<shell_app*>(user)->launch_entry(entry, serial);
                   },
                   [](void* user) {
                       auto& a = *static_cast<shell_app*>(user);
                       if (a.menu_kind_ == menu_kind::launcher)
                           a.menu_.close();
                       a.set_apps_all(false);
                   },
                   this);
    launcher_.set_menu_handler([](unsigned entry, lx::rect2i anchor, unsigned serial, void* user) {
        static_cast<shell_app*>(user)->open_launcher_menu(entry, anchor, serial);
    });
    // The keyboard's leaving the launcher must not close it while its own menu has it (the
    // popup grabs, and returns the keyboard when it is done).
    launcher_.set_keyboard_stay([](void* user) {
        auto& a = *static_cast<shell_app*>(user);
        return a.menu_kind_ == menu_kind::launcher && a.menu_.is_open();
    });
    // The visual bell (zlm v6) flashes over windows through overlay layer surfaces.
    bell_.init({.display = client_.connected() ? &client_ : nullptr,
                .compositor = client_.native_global(lx::wayland::global_kind::compositor),
                .shm = client_.native_global(lx::wayland::global_kind::shm),
                .viewporter = client_.native_global(lx::wayland::global_kind::viewporter)});
    bridge_.set_bell_handler(
        [](task_handle h, void* user) { static_cast<shell_app*>(user)->on_bell(h); }, this);
    switcher_view_.init({.ui = ui_host_.started() ? &ui_host_ : nullptr},
                        [](task_handle h, const task_entry& e, int px, void* user) {
                            return static_cast<shell_app*>(user)->resolve_icon(h, e, px);
                        },
                        this);
    // The switcher's cells forward their pointer input (the ui host's seat router): hover
    // selects from the second cell on, a press and release on one pick it.
    switcher_view_.set_input({.hover = [](unsigned entry, void* user) {
                                  static_cast<shell_app*>(user)->on_switcher_cell_hover(entry);
                              },
                              .pick = [](unsigned entry, bool pressed, void* user) {
                                  static_cast<shell_app*>(user)->on_switcher_cell_pick(entry,
                                                                                       pressed);
                              },
                              .user = this});
    // Shell keybindings. With zlm v7 the compositor matches them (config.toml [bindings]) and
    // sends actions; the shell grabs nothing — except Super+L for a lock command given on
    // the command line that the configuration does not know (the compositor binds shell.lock
    // only when idle.lock-command is set).
    if (bridge_.has_v7()) {
        const bool file_lock = file_config_ && file_config_->idle.lock_command[0];
        if (idle_.can_lock() && !file_lock) {
            const auto on_lock = [](unsigned, unsigned, void* user) {
                auto& a = *static_cast<shell_app*>(user);
                if (a.idle_.on_lock_requested())
                    a.launch_locker("Super+L");
            };
            (void)bridge_.grab_key(k_key_l, policy_bridge::k_mod_super,
                                   policy_bridge::k_grab_not_inhibitable, on_lock, this);
        }
        log_shell.info("key bindings: the compositor's (zlm v7 actions)");
    } else if (bridge_.can_grab_keys()) {
        // zlm_shell_v1 v4..v6: the shell's own grabs. The Super tap is observed — the key still
        // reaches the focused window — and fires only when Super was pressed and released
        // alone.
        const auto on_super = [](unsigned, unsigned, void* user) {
            static_cast<shell_app*>(user)->toggle_launcher();
        };
        const auto on_terminal = [](unsigned serial, unsigned, void* user) {
            static_cast<shell_app*>(user)->launch_terminal(serial);
        };
        (void)bridge_.grab_key(k_super_l, 0, policy_bridge::k_grab_tap, on_super, this);
        (void)bridge_.grab_key(k_super_r, 0, policy_bridge::k_grab_tap, on_super, this);
        (void)bridge_.grab_key(k_return, policy_bridge::k_mod_super, 0, on_terminal, this);
        // Super+L locks, when there is a locker to start (Lumen ships none).
        if (idle_.can_lock()) {
            const auto on_lock = [](unsigned, unsigned, void* user) {
                auto& a = *static_cast<shell_app*>(user);
                if (a.idle_.on_lock_requested())
                    a.launch_locker("Super+L");
            };
            // Not inhibitable (v6): a VM viewer that takes the desktop's shortcuts must not
            // take away the user's lock key.
            (void)bridge_.grab_key(k_key_l, policy_bridge::k_mod_super,
                                   bridge_.has_v6() ? policy_bridge::k_grab_not_inhibitable : 0u,
                                   on_lock, this);
        }
    } else {
        (void)bridge_.grab_key(0, 0, 0, nullptr, nullptr); // logs the absence once
        log_shell.info("launcher only from the panel (no key grabs)");
    }
    setup_idle();
    if (!bridge_.has_lock_state()) {
        log_lock.info("compositor below zlm_shell_v1 v5: no session-lock "
                      "integration");
    } else if (idle_.can_lock()) {
        log_lock.info(
            "lock command: {} (Super+L, logind Lock, before sleep{})", idle_.config().lock_command,
            idle_.config().lock_on_blank && idle_.config().enabled && idle_.config().blank_after_s
                ? ", before blanking"
                : "");
    }
    update_locked_notification(); // started behind a lock (a restart while locked)
    started_ = true;
    {
        // The strip's request is create_panel's gate (ADR-014 §6 phase 2): under
        // --no-panel the shell requests none — the strip is lumen-panel's process.
        if (strip_enabled(config_))
            log_shell.info("connected to {}; panel requested",
                           config_.display ? config_.display : "$WAYLAND_DISPLAY");
        else
            log_shell.info("connected to {}; no panel requested (--no-panel)",
                           config_.display ? config_.display : "$WAYLAND_DISPLAY");
    }

    int code = 0;
    // Display, signals, catalog, shared timer, background, bus, views, realtime clock.
    constexpr unsigned k_fixed = 8;
    pollfd fds[k_fixed + app_launcher::k_max_poll];
    for (;;) {
        // The canonical libwayland client loop: dispatch what is queued, flush, then
        // sleep until the socket or a signal has something.
        while (wl_display_prepare_read(d) != 0) {
            if (wl_display_dispatch_pending(d) < 0) {
                code = describe_connection_error(d, "dispatch failed", bridge_.logout_requested());
                break;
            }
        }
        if (code)
            break;
        // Notifications and the tray first: what they changed (the panels' widgets) is drawn
        // by the panels below in this same iteration.
        desktop_after_dispatch();
        {
            // The model's changes are taken once and handed to every panel. A snapshot in
            // progress keeps them until it is done.
            task_model& model = bridge_.model();
            const unsigned changes = model.in_snapshot() ? 0u : model.take_changes();
            // An ext-workspace `done` with changes: the indicators and which windows each
            // panel lists (the active workspace's) follow.
            const bool ws_changed = workspaces_.view().take_changed();
            // A window that went during a switch leaves its list (an empty list ends it).
            if (switcher_.active() && (changes & task_change_list) && switcher_.prune(model) &&
                switcher_.count() == 0)
                finish_switch(false, "no windows left");
            for (auto& o : outputs_)
                if (o->bar) {
                    if (ws_changed) {
                        o->bar->workspaces_changed();
                        o->bar->filter_changed();
                    }
                    o->bar->after_dispatch(changes);
                }
        }
        launcher_.after_dispatch();
        switcher_view_.after_dispatch(switcher_, bridge_.model());
        for (auto& o : outputs_) {
            if (!o->bg)
                continue;
            o->bg->after_dispatch();
            if (o->bg->closed())
                o->bg.reset(); // its output went
        }
        for (auto& o : outputs_) {
            if (!o->bar || !o->bar->closed())
                continue;
            if (calendar_output_ == o->name)
                close_calendar();
            if (pending_menu_output_ == o->name)
                pending_menu_key_ = 0;
            // The compositor closed it (its output went), or a buffer could not be made:
            // that output goes without a panel; the others stay.
            log_shell.warn("panel on output {} closed", o->connector);
            if (o->bar.get() == pointer_panel_) {
                pointer_panel_ = nullptr;
                pointer_target_ = pointer_target::none;
            }
            o->bar->destroy();
            o->bar.reset();
        }
        // The catalog is read once a panel is on screen: it never delays the panel. With
        // --no-panel the shell's first other own surface is the same trigger (N1 as
        // amended: the bus opens once the shell's first own surface has drawn). With
        // neither strip nor background (--no-panel --no-background) no own surface exists
        // until the first interaction — the launcher, the switcher, the notification
        // stack are all interaction- or bus-driven — so the bus opens at once instead, or
        // notifications and the tray would wait in silence for a surface never drawn.
        if (!catalog_scanned_after_frame_ &&
            (any_panel_drawn() || any_own_surface_drawn() ||
             (!strip_enabled(config_) && !config_.background_enabled))) {
            catalog_scanned_after_frame_ = true;
            if (!catalog_.scanned())
                catalog_.scan();
            // The user bus too (notifications, the tray): never before the panel shows.
            start_desktop_services();
            desktop_after_dispatch();
            set_timer(t_prepare, now_ns() + k_prepare_ns);
        }
        fds[0] = {wl_display_get_fd(d), POLLIN, 0};
        if (wl_display_flush(d) < 0) {
            if (errno == EAGAIN) {
                fds[0].events |= POLLOUT;
            } else {
                wl_display_cancel_read(d);
                code = describe_connection_error(d, "flush failed", bridge_.logout_requested());
                break;
            }
        }
        fds[1] = {sfd, POLLIN, 0};
        fds[2] = {catalog_.watch_fd(), POLLIN, 0};
        fds[3] = {timer_fd_, POLLIN, 0};
        fds[4] = {bg_notify_fd_, POLLIN, 0};
        // The user bus (once open): asleep unless a message comes or a call's reply is due.
        fds[5] = {bus_.fd(), bus_.events(), 0};
        // The views' connection: a pointer frame over a panel must wake the loop, not wait
        // for the next event on the raw one.
        fds[6] = {client_.connected() ? client_.fd() : -1, POLLIN, 0};
        fds[7] = {clock_timer_fd_, POLLIN, 0};
        if (client_.connected()) {
            // Flush what the views drew this iteration before sleeping: a surface's first
            // commit would otherwise sit in the queue until unrelated input wakes the loop
            // (the compositor cannot answer it, so nothing is readable) — the switcher and
            // a notification's fresh stack took seconds to appear (P5-6).
            if (auto flushed = client_.flush(); !flushed) {
                log_shell.error(flushed.get_error());
                code = fail("client connection lost");
                break;
            } else if (*flushed == lx::wayland::display::flush_status::again) {
                fds[6].events |= POLLOUT;
            }
        }
        int timeout_ms = bus_.timeout_ms();
        const unsigned na = apps_.poll_fds(fds + k_fixed, app_launcher::k_max_poll, timeout_ms);
        timespec ts{};
        if (timeout_ms >= 0) {
            ts.tv_sec = timeout_ms / 1000;
            ts.tv_nsec = static_cast<long>(timeout_ms % 1000) * 1000000L;
        }
        const int n = ppoll(fds, k_fixed + na, timeout_ms >= 0 ? &ts : nullptr, nullptr);
        if (n < 0 && errno != EINTR) {
            wl_display_cancel_read(d);
            code = fail("ppoll failed");
            break;
        }
        if (n > 0 && (fds[0].revents & (POLLIN | POLLERR | POLLHUP))) {
            if (wl_display_read_events(d) < 0) {
                code = describe_connection_error(d, "compositor gone", bridge_.logout_requested());
                break;
            }
        } else {
            wl_display_cancel_read(d);
        }
        if (wl_display_dispatch_pending(d) < 0) {
            code = describe_connection_error(d, "dispatch failed", bridge_.logout_requested());
            break;
        }
        if (client_.connected()) {
            // The views' connection: one non-blocking dispatch iteration.
            if (auto dispatched = client_.dispatch(0); !dispatched) {
                log_shell.error(dispatched.get_error());
                code = fail("client connection lost");
                break;
            }
        }
        const short clock_revents = fds[7].revents;
        if (clock_revents & (POLLIN | POLLERR | POLLHUP)) {
            std::uint64_t ticks = 0;
            if (read(clock_timer_fd_, &ticks, sizeof(ticks)) < 0 && errno != EAGAIN && errno != ECANCELED) {
                const int saved = errno;
                log_shell.error("realtime clock timer read failed: errno={}", saved);
                clock_timer_failed_ = true;
            }
            refresh_clock();
            arm_clock_timer();
        }
        if (n > 0 && (fds[1].revents & POLLIN)) {
            signalfd_siginfo si{};
            if (read(sfd, &si, sizeof(si)) == static_cast<ssize_t>(sizeof(si))) {
                log_shell.info("signal {}: exiting", si.ssi_signo);
                break;
            }
        }
        if (n > 0 && fds[2].fd >= 0 && (fds[2].revents & POLLIN)) {
            (void)catalog_.on_watch_readable();
            // Rescanned when the launcher next opens; while it is open, once the burst
            // settles.
            if (launcher_.is_open() && catalog_.stale())
                set_timer(t_debounce, now_ns() + k_debounce_ns);
        }
        if (n > 0 && fds[3].fd >= 0 && (fds[3].revents & POLLIN))
            on_timer();
        if (n > 0 && fds[4].fd >= 0 && (fds[4].revents & POLLIN)) {
            // A background render finished; it is shown at the top of the next iteration.
            std::uint64_t count = 0;
            (void)read(bg_notify_fd_, &count, sizeof(count));
        }
        // The bus is processed every time it is open (its timeouts are due without fd
        // activity); pipes only with events.
        if (na > 0)
            apps_.dispatch({fds + k_fixed, na});
        bus_.process();
    }
    close(sfd);
    teardown();
    if (bg_notify_fd_ >= 0)
        close(bg_notify_fd_);
    bg_notify_fd_ = -1;
    return code;
}

void lx::shell::shell_app::teardown() {
    close_calendar();
    auto* d = static_cast<wl_display*>(display_);
    if (!d)
        return;
    for (auto& t : tokens_) {
#ifdef LUMEN_SHELL_ACTIVATION
        if (t.token)
            xdg_activation_token_v1_destroy(static_cast<xdg_activation_token_v1*>(t.token));
#endif
        t.token = nullptr;
        t.launch.reset();
    }
    stop_desktop_services();
    if (launcher_refocus_)
        wl_callback_destroy(static_cast<wl_callback*>(launcher_refocus_));
    launcher_refocus_ = nullptr;
    launcher_.close();
    switcher_view_.close();
    bell_.destroy_all();
    pointer_panel_ = nullptr;
    for (auto& o : outputs_) {
        if (o->bar)
            o->bar->destroy();
        o->bg.reset();
    }
    bridge_.detach();
    workspaces_.destroy();
    teardown_idle();
    if (cursor_device_)
        wp_cursor_shape_device_v1_destroy(static_cast<wp_cursor_shape_device_v1*>(cursor_device_));
    release_pointer(pointer_);
    release_keyboard(keyboard_);
#ifdef LUMEN_SHELL_ACTIVATION
    if (activation_)
        xdg_activation_v1_destroy(static_cast<xdg_activation_v1*>(activation_));
#endif
#ifdef LUMEN_SHELL_FRACTIONAL
    if (viewporter_)
        wp_viewporter_destroy(static_cast<wp_viewporter*>(viewporter_));
    if (fractional_)
        wp_fractional_scale_manager_v1_destroy(
            static_cast<wp_fractional_scale_manager_v1*>(fractional_));
#endif
    if (cursor_shape_)
        wp_cursor_shape_manager_v1_destroy(static_cast<wp_cursor_shape_manager_v1*>(cursor_shape_));
#ifdef LUMEN_SHELL_BACKGROUND_EFFECT
    // The panels' effect objects stay valid without it (they go with the panels). The
    // manager rides `client_`'s connection: when client_.connect() failed after the
    // manager was bound (a roundtrip error mid-connect), its failure path already
    // disconnected — the proxy went with the display and must not be destroyed again.
    if (background_effect_ && client_.connected())
        ext_background_effect_manager_v1_destroy(
            static_cast<ext_background_effect_manager_v1*>(background_effect_));
    background_effect_ = nullptr;
#endif
    if (wm_base_)
        xdg_wm_base_destroy(static_cast<xdg_wm_base*>(wm_base_));
    wm_base_ = nullptr;
    if (shell_)
        zlm_shell_v1_destroy(static_cast<zlm_shell_v1*>(shell_));
    if (layer_shell_)
        zwlr_layer_shell_v1_destroy(static_cast<zwlr_layer_shell_v1*>(layer_shell_));
    for (auto& o : outputs_)
        destroy_output(*o);
    outputs_.clear();
    if (xdg_output_manager_)
        zxdg_output_manager_v1_destroy(static_cast<zxdg_output_manager_v1*>(xdg_output_manager_));
    if (seat_) {
        if (wl_seat_get_version(static_cast<wl_seat*>(seat_)) >= WL_SEAT_RELEASE_SINCE_VERSION)
            wl_seat_release(static_cast<wl_seat*>(seat_));
        else
            wl_seat_destroy(static_cast<wl_seat*>(seat_));
    }
    if (shm_)
        wl_shm_destroy(static_cast<wl_shm*>(shm_));
    if (compositor_)
        wl_compositor_destroy(static_cast<wl_compositor*>(compositor_));
    if (registry_)
        wl_registry_destroy(static_cast<wl_registry*>(registry_));
    (void)wl_display_flush(d);
    wl_display_disconnect(d);
    ui_host_.stop();
    client_.disconnect();
    display_ = registry_ = compositor_ = shm_ = seat_ = layer_shell_ = shell_ = cursor_shape_ =
        xdg_output_manager_ = activation_ = pointer_ = keyboard_ = cursor_device_ = viewporter_ =
            fractional_ = nullptr;
    if (timer_fd_ >= 0)
        close(timer_fd_);
    timer_fd_ = -1;
    if (clock_timer_fd_ >= 0)
        close(clock_timer_fd_);
    clock_timer_fd_ = -1;
}

// ── Configuration (zlm_shell_v1 v7) ──

namespace {

/// The command's program is an absolute path that exists, or found in PATH.
[[nodiscard]] bool command_found(const char* command) {
    std::string_view s{command ? command : ""};
    while (!s.empty() && s.front() == ' ')
        s.remove_prefix(1);
    const std::string_view prog = s.substr(0, s.find(' '));
    if (prog.empty())
        return false;
    const std::string p{prog};
    if (p.find('/') != std::string::npos)
        return ::access(p.c_str(), X_OK) == 0;
    const char* path = std::getenv("PATH");
    std::string_view dirs{path ? path : "/usr/local/bin:/usr/bin:/bin"};
    while (!dirs.empty()) {
        const std::size_t colon = dirs.find(':');
        const std::string dir{dirs.substr(0, colon)};
        dirs = colon == std::string_view::npos ? std::string_view{} : dirs.substr(colon + 1);
        if (dir.empty())
            continue;
        if (::access((dir + "/" + p).c_str(), X_OK) == 0)
            return true;
    }
    return false;
}

} // namespace

void lx::shell::shell_app::on_config(std::string_view bytes, unsigned generation) {
    // The compositor validated these bytes; the shell parses them the same way and takes its
    // sections. Its diagnostics are the compositor's (config_diagnostic), not repeated here.
    auto next = std::make_unique<lx::config::config_snapshot>(lx::config::default_config());
    lx::config::diagnostics diag{};
    if (!lx::config::parse_config(lx::config::split_layers(bytes), *next, diag,
                                  file_config_.get())) {
        log_shell.warn("configuration generation {} does not parse here; "
                       "keeping the one in use",
                       generation);
        return;
    }
    apply_config(*next);
    apply_notify_config(*next);
    // Focus that follows the mouse passes over windows: those it only passed are not
    // "recently used" (niri's 750 ms debounce); with click to focus every focus counts.
    bridge_.model().set_focus_debounce(next->focus.mode == lx::config::focus_mode::sloppy
                                           ? 750'000'000LL
                                           : 0);
    file_config_ = std::move(next);
}

void lx::shell::shell_app::apply_config(const lx::config::config_snapshot& c) {
    const bool clock_changed = clock_settings_.format != c.clock.format ||
                               clock_settings_.show_seconds != c.clock.show_seconds ||
                               clock_settings_.show_date != c.clock.show_date ||
                               clock_settings_.show_weekday != c.clock.show_weekday ||
                               clock_settings_.first_day != c.clock.first_day ||
                               clock_settings_.week_numbers != c.clock.week_numbers;
    if (clock_changed) {
        clock_settings_ = c.clock;
        refresh_clock();
        if (calendar_.is_open())
            calendar_.configure(clock_settings_, clock_sample_);
        arm_clock_timer();
    }
    const unsigned cli = config_.cli_set;
    // ── idle and lock ──
    idle_policy_config want = config_.idle;
    if (!(cli & cli_idle_policy))
        want.enabled = c.idle.policy == lx::config::idle_policy_kind::shell;
    if (!(cli & cli_blank_after))
        want.blank_after_s = static_cast<unsigned>(c.idle.blank_after);
    if (!(cli & cli_blank_locked_after))
        want.blank_locked_after_s = static_cast<unsigned>(c.idle.blank_locked_after);
    if (!(cli & cli_lock_on_blank))
        want.lock_on_blank = c.idle.lock_on_blank;
    if (!(cli & cli_lock_command)) {
        file_lock_command_ = c.idle.lock_command;
        want.lock_command = file_lock_command_.empty() ? nullptr : file_lock_command_.c_str();
        if (!file_lock_command_.empty() && !command_found(file_lock_command_.c_str()))
            log_config.warn("idle.lock-command: \"{}\" is not found in PATH; "
                            "locking will fail",
                            file_lock_command_);
    }
    const auto same_str = [](const char* a, const char* b) {
        return std::strcmp(a ? a : "", b ? b : "") == 0;
    };
    const bool idle_changed = want.enabled != config_.idle.enabled ||
                              want.blank_after_s != config_.idle.blank_after_s ||
                              want.blank_locked_after_s != config_.idle.blank_locked_after_s ||
                              want.lock_on_blank != config_.idle.lock_on_blank ||
                              !same_str(want.lock_command, config_.idle.lock_command);
    config_.idle = want;
    // The policy always takes the new copy (the lock command's storage may have moved).
    if (idle_changed && started_)
        reconfigure_idle();
    else
        idle_.configure(want);
    if (idle_changed)
        log_config.info(
            "idle: policy {} blank-after {} s blank-locked-after {} s lock-command \"{}\"{}",
            want.enabled ? "shell" : "none", want.blank_after_s, want.blank_locked_after_s,
            want.lock_command ? want.lock_command : "",
            (cli & ~cli_background) ? " (some set on the command line)" : "");
    // ── background ──
    if (!(cli & cli_background) && file_background_ != c.background.spec) {
        const std::string_view spec{c.background.spec};
        bool ok = true;
        if (spec == "none") {
            config_.background_enabled = false;
        } else if (auto parsed = parse_background(spec)) {
            config_.background = *parsed;
            config_.background_enabled = true;
        } else {
            ok = false;
            log_config.warn("background.spec: \"{}\" is not a background "
                            "(lumen, #RRGGBB, gradient:…, image:PATH, none); "
                            "keeping the one shown",
                            spec);
        }
        if (ok) {
            file_background_ = c.background.spec;
            if (started_)
                rebuild_backgrounds();
        }
    }
    // ── panel ──
    if (c.panel.blur != panel_blur_) {
        panel_blur_ = c.panel.blur;
        rebuild_panels();
    }
    // ── [ui]: the interface look, live for the shell ──
    // Reload even an unchanged custom path: its compiled bytes may have changed.
    {
        file_ui_theme_ = c.ui.theme;
        ui_appearance_ = c.ui.appearance;
        ui_density_ = c.ui.density;
        ui_font_size_ = c.ui.ui_font_size;
        apply_ui();
    }
}

void lx::shell::shell_app::apply_ui() {
    // The theme: "one-dark" / "one-light" (the built-ins), a `.lxtheme` path or file name
    // (load_theme_file resolves the theme directories), empty: the appearance's built-in.
    std::string name = file_ui_theme_;
    if (name.empty())
        name = ui_appearance_ == lx::config::ui_appearance::light ? "one-light" : "one-dark";
    if (name == "one-dark") {
        set_active_builtin_theme(lx::ui::appearance::dark);
    } else if (name == "one-light") {
        set_active_builtin_theme(lx::ui::appearance::light);
    } else if (auto loaded = lx::ui::load_theme_file(name.c_str())) {
        set_active_theme(std::move(loaded).value());
    } else {
        log_config.warn("ui.theme: \"{}\" does not load ({}) — keeping the theme shown",
                        name, loaded.get_error().message);
    }
    switch (ui_density_) {
    case lx::config::ui_density_kind::compact: set_ui_density(lx::ui::density::compact); break;
    case lx::config::ui_density_kind::comfortable:
        set_ui_density(lx::ui::density::comfortable);
        break;
    case lx::config::ui_density_kind::regular:
    default: set_ui_density(lx::ui::density::standard); break;
    }
    for (auto& output : outputs_)
        if (output->bar)
            output->bar->theme_changed();
    // ui_font_size needs the engine's live font settings (a theme reload carries them);
    // until then it applies to applications at their start (LUMEN_THEME's rule).
    log_config.info("ui: theme \"{}\" density {} font-size {:.0f} px", name,
                    ui_density_ == lx::config::ui_density_kind::compact    ? "compact"
                    : ui_density_ == lx::config::ui_density_kind::comfortable ? "comfortable"
                                                                              : "default",
                    ui_font_size_);
}

void lx::shell::shell_app::reconfigure_idle() {
#ifdef LUMEN_SHELL_IDLE
    if (locked_notification_)
        ext_idle_notification_v1_destroy(
            static_cast<ext_idle_notification_v1*>(locked_notification_));
    locked_notification_ = nullptr;
    if (idle_notification_)
        ext_idle_notification_v1_destroy(static_cast<ext_idle_notification_v1*>(idle_notification_));
    idle_notification_ = nullptr;
    for (auto& o : outputs_) {
        if (o->power)
            zwlr_output_power_v1_destroy(static_cast<zwlr_output_power_v1*>(o->power));
        o->power = nullptr;
    }
#endif
    power_enabled_ = false;
    idle_.configure(config_.idle);
    idle_.on_resumed();
    setup_idle();
    update_locked_notification();
}

void lx::shell::shell_app::rebuild_backgrounds() {
    for (auto& o : outputs_) {
        o->bg.reset();
        if (o->done)
            output_ready(*o);
    }
}

void lx::shell::shell_app::on_config_done(unsigned generation, bool applied, unsigned errors,
                                          unsigned warnings,
                                          std::span<const policy_bridge::config_line> lines) {
    if (errors == 0 && warnings == 0) {
        shown_config_report_.clear();
        // The file is fine again: the notification about its problems goes.
        if (config_note_id_) {
            (void)notes_.close(config_note_id_, close_reason::closed, now_ns());
            config_note_id_ = 0;
        }
        return;
    }
    // One notice per generation with problems, and none again for the same report (a file
    // saved twice unchanged, a shell restarted).
    std::string report;
    for (const auto& l : lines) {
        report += l.file;
        report += ':';
        report += std::to_string(l.line);
        report += l.text;
        report += '\n';
    }
    if (generation == shown_config_generation_ || report == shown_config_report_)
        return;
    shown_config_generation_ = generation;
    shown_config_report_ = report;
    char text[320];
    const char* first = lines.empty() ? "" : lines.front().text.c_str();
    char where[96] = "";
    if (!lines.empty()) {
        const std::string& f = lines.front().file;
        const std::size_t slash = f.rfind('/');
        const std::string name = slash == std::string::npos ? f : f.substr(slash + 1);
        if (!name.empty() && lines.front().line)
            *std::format_to_n(where, sizeof(where) - 1, "{}:{}: ", name,
                              lines.front().line).out = '\0';
        else if (!name.empty())
            *std::format_to_n(where, sizeof(where) - 1, "{}: ", name).out = '\0';
    }
    *std::format_to_n(text, sizeof(text) - 1,
                      "Lumen configuration{}: {} error{}, {} warning{} — {}{}",
                      applied ? "" : " not used", errors, errors == 1 ? "" : "s", warnings,
                      warnings == 1 ? "" : "s", where, first).out = '\0';
    log_config.info("notice: {}", text);
    // A notification once the server runs (replacing the previous one about the
    // configuration); the panel's notice before that.
    if (notifications_owned()) {
        char summary[96];
        *std::format_to_n(summary, sizeof(summary) - 1, "Lumen configuration{}",
                          applied ? "" : " not used").out = '\0';
        char body[400];
        *std::format_to_n(body, sizeof(body) - 1, "{} error{}, {} warning{} — {}{}", errors,
                          errors == 1 ? "" : "s", warnings, warnings == 1 ? "" : "s", where,
                          first).out = '\0';
        post_internal(summary, body, errors > 0 ? notify_urgency::critical : notify_urgency::normal,
                      config_note_id_);
        return;
    }
    show_notice(text);
}

void lx::shell::shell_app::on_action(const char* action, const char* argument, unsigned serial) {
    (void)argument;
    const std::string_view a{action ? action : ""};
    if (a == "shell.launcher") {
        toggle_launcher();
    } else if (a == "shell.terminal") {
        launch_terminal(serial);
    } else if (a == "shell.lock") {
        if (idle_.on_lock_requested())
            launch_locker("shell.lock");
    } else if (a.starts_with("switcher.")) {
        // Not held (lumen-ctl action): the window the switcher would select, at once.
        quick_switch(a);
    } else if (a == "notifications.toggle-dnd") {
        toggle_dnd("notifications.toggle-dnd");
    } else if (a == "notifications.dismiss") {
        (void)notes_.dismiss_newest(now_ns());
    } else if (a == "notifications.dismiss-all") {
        (void)notes_.dismiss_all(now_ns());
    } else if (log_shell.enabled(lx::trace::level::debug)) {
        log_shell.debug("action {}: not a shell action this version knows", a);
    }
}

// ── The window switcher (design-session-and-wm K.1, K.2) ──

lx::shell::switcher_options lx::shell::shell_app::switcher_settings() const {
    switcher_options o{};
    if (file_config_) {
        o.all = file_config_->switcher.scope == lx::config::switcher_scope::all;
        o.include_minimized = file_config_->switcher.include_minimized;
        o.open_delay_ns = static_cast<long long>(file_config_->switcher.open_delay) * 1'000'000LL;
    }
    return o;
}

namespace {

/// Scope "workspace": the windows the panels list (the active workspace of their output,
/// sticky ones, and any whose workspace is not known).
bool switcher_shown(const lx::shell::task_entry& e, void* user) {
    const auto* view = static_cast<const lx::shell::workspace_view*>(user);
    return lx::shell::task_on_shown_workspace(
        e,
        [](const void* ws, void* v) {
            return static_cast<const lx::shell::workspace_view*>(v)->is_active(ws);
        },
        const_cast<lx::shell::workspace_view*>(view));
}

} // namespace

void lx::shell::shell_app::on_hold_begin(const char* action, unsigned input_time_ms) {
    const std::string_view a{action ? action : ""};
    const bool forward = a == "switcher.next" || a == "switcher.next-app";
    const bool same_app = a == "switcher.next-app" || a == "switcher.previous-app";
    if (!forward && a != "switcher.previous" && a != "switcher.previous-app") {
        bridge_.end_hold(); // not a hold this shell knows: the keys go back at once
        return;
    }
    if (switcher_.active())
        finish_switch(false, "a new hold");
    if (launcher_.is_open())
        close_launcher();
    const long long hold_ns = now_ns();
    const unsigned n = switcher_.begin(bridge_.model(), forward, same_app, switcher_settings(),
                                       &switcher_shown, &workspaces_.view(), hold_ns);
    if (n == 0) {
        (void)switcher_.finish(false);
        bridge_.end_hold();
        log_switcher.info("switcher: {}: no window to switch to", a);
        return;
    }
    switcher_hold_ns_ = hold_ns;
    switcher_hover_seen_ = false;
    switcher_pressed_ = -1;
    set_timer(t_switcher, switcher_.open_at());
    if (log_switcher.enabled(lx::trace::level::debug)) {
        const task_entry* e = bridge_.model().get(switcher_.selected());
        // input_time_ms is the compositor's input timestamp: the dispatch latency of the
        // shell's loop (0-ish; hundreds of ms means it was busy elsewhere) on top of the
        // view's own open delay logged at the open.
        log_switcher.debug(
            "switcher: hold {} windows={} selection={} \"{}\" dispatch_latency={} ms", a, n,
            switcher_.selection(), e ? e->title : "",
            (now_ns() - static_cast<long long>(input_time_ms) * 1000000LL) / 1000000LL);
    }
}

void lx::shell::shell_app::on_switcher_cell_hover(unsigned entry) {
    if (!switcher_.active())
        return;
    // The pointer's first landing (the cell it happened to appear over) selects nothing;
    // a hover on a second cell means it really moved (GNOME's rule).
    if (!switcher_hover_seen_) {
        switcher_hover_seen_ = true;
        return;
    }
    switcher_.select(entry);
}

void lx::shell::shell_app::on_switcher_cell_pick(unsigned entry, bool pressed) {
    if (!switcher_.active())
        return;
    if (pressed) {
        switcher_pressed_ = static_cast<int>(entry);
        return;
    }
    if (switcher_pressed_ != static_cast<int>(entry))
        return; // the press began elsewhere: no pick
    switcher_pressed_ = -1;
    switcher_.select(entry);
    finish_switch(true, "click");
}

void lx::shell::shell_app::on_hold_key(unsigned keysym, unsigned mods, const char* binding) {
    switch (switcher_.key(keysym, mods, binding ? binding : "")) {
    case switcher_key_result::none:
    case switcher_key_result::changed: return;
    case switcher_key_result::commit: finish_switch(true, "return"); return;
    case switcher_key_result::cancel: finish_switch(false, "escape"); return;
    }
}

void lx::shell::shell_app::open_switcher() {
    if (!switcher_.active() || switcher_.opened())
        return;
    close_calendar();
    pending_menu_key_ = 0;
    switcher_.mark_opened();
    // On the active window's output (else the one pointed at last, else the first).
    output_record* o = launcher_output();
    const long long open_ns = now_ns();
    if (!switcher_view_.open(o ? client_slot(*o) : ~0u, o ? o->logical.width : 0,
                             o ? o->logical.height : 0, switcher_))
        return;
    // Debug: how far past the open delay the view got (the frame the compositor maps is
    // what a screenshot at the open delay + margin must find).
    if (log_switcher.enabled(lx::trace::level::debug))
        log_switcher.debug("switcher: view open delay={} ms", (open_ns - switcher_hold_ns_) / 1000000LL);
    switcher_.set_columns(switcher_view_.layout().columns);
}

void lx::shell::shell_app::finish_switch(bool commit, const char* why) {
    if (!switcher_.active())
        return;
    const bool shown = switcher_view_.is_open();
    const task_handle h = switcher_.finish(commit);
    set_timer(t_switcher, 0);
    bridge_.end_hold(); // nothing when the compositor already ended it
    switcher_view_.close();
    const task_entry* e = bridge_.model().get(h);
    if (e) {
        // Chosen explicitly: it is the most recent window however briefly it stays focused.
        bridge_.model().note_explicit_focus(h);
        bridge_.request_activate(h);
    }
    log_switcher.info("switcher: {} ({}{}){}{}{}", e ? "activate" : "nothing", why ? why : "-",
                      shown ? ", shown" : ", never shown", e ? " \"" : "", e ? e->title : "",
                      e ? "\"" : "");
}

void lx::shell::shell_app::quick_switch(std::string_view action) {
    const bool forward = action == "switcher.next" || action == "switcher.next-app";
    const bool same_app = action == "switcher.next-app" || action == "switcher.previous-app";
    if (switcher_.active())
        return;
    if (switcher_.begin(bridge_.model(), forward, same_app, switcher_settings(), &switcher_shown,
                        &workspaces_.view(), now_ns()) == 0) {
        (void)switcher_.finish(false);
        return;
    }
    finish_switch(true, action.data());
}

