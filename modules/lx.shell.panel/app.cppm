module;

// lx.shell.panel:app — the panel process's driver (ADR-014 §1.1, §2.1–§2.2, §4.1, §5.3–§5.5):
// lumen-panel is an ordinary unprivileged layer-shell client. One UI thread: the
// lx.wayland.client connection, ONE lx.ui.host context for the process (§3.5), one strip
// per output, the window table (:toplevels: zwlr_foreign_toplevel_management_v1 +
// zlm_panel_v1), the workspaces (lx.shell.shared's ext-workspace client), the configuration
// from the compositor's memfd (the same bytes the shell parses; [panel] and [clock] live),
// the shell link (:shell_link), and the calendar popup. hold_exclusive_zones() registers
// the process as a zone-hold owner once the session state is whole (§5.4); logout() asks
// the compositor to end the session. No lock state: everything under the lock layer is
// hidden and the lock dismisses popups (§5.5) — the strip keeps none.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <poll.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>

#include <wayland-client.h>
#ifdef LUMEN_PROTOCOL_ZLM_PANEL_V1
#include "zlm_panel_v1-client-protocol.h"
#define LUMEN_PANEL_ZLM 1
#endif
// The strip's blur ([panel] blur): ext_background_effect_manager_v1 binds on THIS — the
// panels' — connection, because get_background_effect names a strip surface and an
// object id resolves only on the connection that owns it (a manager bound elsewhere
// marshals a foreign id and the server kills that connection — the recorded
// lumen-panel-blur-fix crash loop).
#ifdef LUMEN_PROTOCOL_EXT_BACKGROUND_EFFECT_V1
#include "ext-background-effect-v1-client-protocol.h"
#define LUMEN_PANEL_BACKGROUND_EFFECT 1
#endif
// The history action's activation token (§3.4/§5.2): minted on the panel's own
// connection — an activation token must come from the process that received the click.
#include "xdg-activation-v1-client-protocol.h"

import lx.foundation;
import lx.config;
import lx.runtime;
import lx.text;
import lx.trace;
import lx.ui;
import lx.ui.host;
import lx.wayland.client;
import lx.shell.shared;

export module lx.shell.panel:app;

import std;

import :clock;
import :calendar_popup;
import :item;
import :items;
import :layout;
import :shell_link;
import :toplevels;
import :tray;

export namespace lx::panel {

inline constexpr lx::trace::category log_app{"panel"};

/// The panel process's settings (the command line; config.toml arrives over the wire).
struct panel_config {
    /// Wayland display (socket) name; null = $WAYLAND_DISPLAY.
    const char* display = nullptr;
};

/// lumen-panel: the unprivileged top-strip process (ADR-014 §1.1). One thread. It binds no
/// privileged global; zlm_shell_v1 refuses it like any other binary.
struct bus_source;
class panel_app final : public lx::wayland::global_handler {
public:
    panel_app() = default;
    ~panel_app() override;
    panel_app(const panel_app&) = delete;
    panel_app& operator=(const panel_app&) = delete;

    /// Connects, binds, draws the strips; runs until a signal, the session's end, or the
    /// compositor closing the strips. The process exit code.
    [[nodiscard]] int run(panel_config config);

    /// The tick source's work: the strips' after_dispatch, once per loop iteration that
    /// had work (the sinks poke it; the frame sources draw what it relaid out).
    void after_tick();
    void poke_tick() { tick_pending_ = true; }

    /// Registry, toplevel and bus bookkeeping (defined below).
    void on_global(lx::wayland::display& d, std::uint32_t name, const char* interface,
                   std::uint32_t version) override;
    void on_global_remove(lx::wayland::display& d, std::uint32_t name) override;
    void on_output_added(lx::wayland::display& d, unsigned slot) override;

private:
    friend struct blur_seam;
    friend struct config_reader;
    friend struct globals;
    friend struct invoke_seam;
    friend struct settings_seam;
    friend struct tray_seam;
    friend struct tick_source;
    friend struct clock_source;
    friend struct bus_source;
    friend struct tooltip_source;
    /// One bound output: its strip. Created when its first wl_output.done arrives, torn
    /// down when its global goes.
    struct output_record {
        panel_app* app = nullptr;
        unsigned slot = ~0u; // the display's output slot
        std::uint32_t global_name = 0;
        panel_strip strip{};
        bool strip_created = false;
    };

    [[nodiscard]] int fail(const char* what);
    void teardown();

    /// run()'s connect path, and the startup wire pin's subject (globals::connect drives
    /// this member): the global handler is registered BEFORE the connect — the connect's
    /// two roundtrips dispatch the registry's globals into on_global, and the toplevels'
    /// pair and the workspace manager bind right there. Registered after the connect,
    /// the toplevel globals' on_global never runs and neither bind ever happens
    /// (lx.shell.cppm sets its handler before the connect for the same reason).
    [[nodiscard]] lx::result<void> connect_to_display(const char* socket_name);

    /// The strips (one per output known to the display).
    void create_strip(unsigned output_slot);
    void destroy_strip(unsigned output_slot);
    [[nodiscard]] const char* connector_of(unsigned output_slot) const;

    /// The blur manager to create a strip with ([panel] blur and the compositor offering
    /// blur — its capabilities event); null: the strip is opaque. Read at create, with
    /// the buffers — a change is a create again (`rebuild_strips_for_blur`).
    [[nodiscard]] void* strip_background_effect() const;
    /// Re-creates every strip whose `blurred()` differs from
    /// `strip_background_effect()`: the opaque/translucent buffers and the blur effect
    /// are made at create (the shell's rebuild_panels shape — a `[panel] blur` config or
    /// a capabilities flip lands here, once per strip and only when it differs).
    void rebuild_strips_for_blur();

    /// The strips' action handler (strip_action; `user` is the strip's output record).
    static void on_action(strip_action action, int arg, void* user);
    /// §2.2's two requests (hold_exclusive_zones, logout).
    void hold_zones();
    void request_logout();

    /// zlm_panel_v1's session facts.
    void on_capture(bool active);
    void on_config(int fd, unsigned size, unsigned generation);
    void on_config_diagnostic(unsigned generation, unsigned severity, const char* file,
                              unsigned line, const char* key, const char* text);
    void on_config_done(unsigned generation, bool applied, unsigned errors, unsigned warnings);
    void on_synced();
    /// Applies [panel] and [clock] of a parsed configuration live (§4.1–§4.2).
    void apply_config(const lx::config::config_snapshot& c);
    void show_notice_all(const char* text);

    /// The tasks item's facts (the strips' sources; `user` is the output record).
    static bool task_listed(unsigned slot, void* user);
    static unsigned task_flags(unsigned slot, void* user);
    static unsigned focused_slot(void* user);
    static const std::uint32_t* task_icon(unsigned slot, int px, void* user);
    static void fill_workspaces(panel_ws_input& out, void* user);
    static void scroll_workspaces(int dir, void* user);
    static void fill_clock(panel_clock& out, void* user);
    static void clock_popup(const lx::rect2i& cell, unsigned serial, void* user);
    static void pointer_entered(void* user);
    /// The strip's pointer transition dirtied it (the hover commit's wake: the tick
    /// source is what runs after_dispatch; hover produces no other loop event).
    static void request_tick(void* user);
    /// The calendar opens on the strip whose clock was clicked (§3.4: the popup is a
    /// popup_role of that strip's layer role; it takes the keyboard while open).
    void open_calendar(output_record& o, const lx::rect2i& cell, unsigned serial);
    /// The calendar's Settings button (ADR-013): the shell opens the settings
    /// application through its launcher (io.lumen.Shell's LaunchSettings), the click's
    /// serial passed through — advisory across the link (the token's triggering input).
    /// The handler the popup holds; a dead link reports here and the next click
    /// re-discovers.
    static void on_calendar_settings(unsigned serial, void* user);

    /// The clock's wall boundary passed: its text changed, the calendar's time too.
    void on_clock_tick();
    void arm_clock_timer();

    /// The user bus came up (after the first strip drew; N1 as amended): the shell link
    /// discovers the shell on it.
    void open_session_bus();

    /// The shell link (the sources' and run()'s accessors).
    [[nodiscard]] shell_link& get_link() { return link_; }

    [[nodiscard]] static long long now_realtime_ns();

    // ── the bell (§5.2): the indicator's facts, its click, its history menu ──
    /// The strips' bell source: the link's last GetState (shown while the shell serves
    /// org.freedesktop.Notifications, the effective dnd, the unread count).
    static void fill_bell(panel_bell& out, void* user);
    /// The strips' bell click: the button decides — a middle click toggles do-not-disturb
    /// (SetDnd, KDE's gesture, ADR-011 N4), any other click the history menu.
    static void bell_clicked(const lx::rect2i& cell, unsigned serial, unsigned button, void* user);
    void on_bell_click(output_record& o, const lx::rect2i& cell, unsigned serial, unsigned button);
    /// The bell's history menu (N4 as amended — the panel's): a popup_role of the
    /// strip's layer role, taking the keyboard while open (§3.4, the strip flips it).
    void open_history(output_record& o, const lx::rect2i& cell, unsigned serial);
    void close_history_menu();
    static void menu_activate(int id, void* user);
    static void menu_closed(void* user);
    /// One history action's invoke awaiting its activation token (§3.4: the token is
    /// the panel's, minted on its own connection for the click's serial). Fixed table;
    /// overflow (four in flight — no click path reaches that) goes on without a token.
    /// A tray click's Activate token shares the table: `tray_key` non-zero marks it and
    /// carries the Activate's arguments (§5.1: ProvideXdgActivationToken then Activate).
    struct pending_invoke {
        void* token = nullptr; // xdg_activation_token_v1*
        long long deadline_ns = 0;
        unsigned note_id = 0;
        char key[32]{};
        unsigned tray_key = 0; // non-zero: a tray Activate, not a history Invoke
        int x = 0;
        int y = 0;
        bool secondary = false;
    };
    static constexpr unsigned k_max_pending_invokes = 4;
    /// The shell's own token bound (lx.shell.cppm's k_token_timeout_ns).
    static constexpr long long k_invoke_token_timeout_ns = 100'000'000LL;
    void request_history_invoke(unsigned note_id, const char* key, unsigned serial);
    /// The token arrived (or its deadline passed): Invoke with it ("" none — the shell
    /// then sends no ActivationToken, only ActionInvoked).
    void finish_history_invoke(pending_invoke& t, const char* token);
    /// A tray click's token arrived (or expired): Activate with it (ProvideXdgActivationToken
    /// first when there is one, then Activate at the click's screen coordinates).
    void finish_tray_activate(pending_invoke& t, const char* token);
    [[nodiscard]] bool invokes_pending() const;
    void expire_invokes();

    // ── the tray (§5.1): the watcher and host, the strip's tray cells, their menus
    // (com.canonical.dbusmenu over the service) and tooltips ──
    /// The strips' tray source: the service's visible items (key + rev each).
    static void fill_tray(panel_tray_input& out, void* user);
    /// The strips' icon resolver: the item's pixels at `px`² (theme name, an
    /// IconThemePath file, or the item's pixmap; overlay composited over).
    static const std::uint32_t* tray_icon_src(unsigned key, int px, void* user);
    [[nodiscard]] const std::uint32_t* tray_icon(unsigned key, int px);
    /// The strips' letter-tile glyph (the title's, else the id's, first character).
    static char tray_letter_src(unsigned key, void* user);
    /// A tray cell was clicked: right, or left on a menu-only item, fetches the
    /// dbusmenu and opens it as a grabbing popup (§3.4); a plain left click mints the
    /// activation token and Activates; the wheel is Scroll (KDE's 120-per-notch units).
    static void tray_clicked(const lx::rect2i& cell, unsigned serial, unsigned button, unsigned key,
                             void* user);
    void on_tray_click(output_record& o, const lx::rect2i& cell, unsigned serial, unsigned button,
                       unsigned key);
    /// The pointer moved onto another tray cell: the tooltip timer follows it (500 ms;
    /// `key` 0 disarms).
    static void tray_hovered(unsigned key, const lx::rect2i& cell, void* user);
    static void tray_scrolled(unsigned key, int delta, void* user);
    /// The dbusmenu's GetLayout answered: the menu opens anchored at the click (the
    /// pending discipline: a newer click replaces the wait, a menu for an item that
    /// went is dropped).
    void open_tray_menu(unsigned key, std::vector<lx::shell::menu_entry> items);
    /// A tray click's activation token, minted like a history invoke's but ending in
    /// tray_.activate (ProvideXdgActivationToken first, then Activate).
    void request_tray_activate(unsigned key, int x, int y, unsigned serial, bool secondary,
                               const char* app_id);
    /// The tooltip: the hovered item's title and text, 500 ms after the hover began.
    void show_tooltip();
    void arm_tooltip(long long delay_ns);
    void close_tooltip();
    /// The tray menu's strip (its keyboard flip uncounts through menu_closed), its
    /// dbusmenu key (0: the open menu is the history's), and the click a menu fetch
    /// answers (key 0: none pending).
    output_record* menu_strip_ = nullptr;
    unsigned menu_key_ = 0;
    output_record* menu_pending_strip_ = nullptr;
    unsigned menu_pending_key_ = 0;
    lx::rect2i menu_pending_cell_{};
    unsigned menu_pending_serial_ = 0;

public:
    /// The token listener's entry (the file-local k_invoke_token_listener's done; the
    /// shell's `events` pattern): the minted token string, or null when none came.
    struct events {
        static void invoke_token_done(void* data, xdg_activation_token_v1* token, const char* s);
    };

private:
    lx::wayland::display client_{};
    lx::runtime::event_loop loop_{};
    /// One context for the process (§3.5); every strip and the calendar surface join it.
    lx::ui::host::context ui_host_{};
    toplevel_client toplevels_{};
    lx::shell::workspace_client workspaces_{};
    lx::shell::icon_theme icons_{};
    lx::shell::user_bus bus_{};
    shell_link link_{};
    tray_service tray_{};
    /// The tray's items' rev as last drawn (the strips redraw on a change).
    unsigned tray_rev_seen_ = 1;
    calendar_popup calendar_{};
    lx::shell::menu_popup menu_{};
    lx::shell::tooltip_popup tooltip_{};
    /// The hovered tray cell (its tooltip; key 0: none).
    unsigned tooltip_key_ = 0;
    output_record* tooltip_strip_ = nullptr;
    lx::rect2i tooltip_cell_{};
    /// One tray icon per item, re-encoded when its rev moves (the shell's cache, the
    /// tray's own table: key → (rev, px) → premultiplied pixels).
    struct tray_icon_entry {
        unsigned key = 0;
        unsigned rev = 0;
        int px = 0;
        std::vector<std::uint32_t> pixels;
    };
    std::vector<tray_icon_entry> tray_icons_{};
    /// The open history menu's rows → actions (built by build_history_menu at open).
    history_menu_actions history_actions_{};
    pending_invoke invokes_[k_max_pending_invokes]{};
    item_registry items_{};
    strip_items want_{};
    lx::config::clock_settings clock_settings_{};
    /// The configuration file as last applied (null before the first `config` event).
    std::unique_ptr<lx::config::config_snapshot> file_config_{};
    output_record outputs_[lx::wayland::k_max_outputs]{};
    int clock_fd_ = -1;
    /// The tooltip's 500 ms delay (one-shot timerfd on CLOCK_REALTIME; -1: none).
    int tooltip_fd_ = -1;
    /// The clock text revision (bumped at each boundary and live reload).
    unsigned clock_rev_ = 0;
    /// The registry names of the two globals the toplevels bind (0: not seen yet).
    std::uint32_t zlm_name_ = 0;
    std::uint32_t zlm_version_ = 0;
    std::uint32_t wlr_name_ = 0;
    std::uint32_t wlr_version_ = 0;
    /// ext_background_effect_manager_v1* — bound on this, the strips' connection: the
    /// blur request names a strip surface, and an object id resolves only on the
    /// connection that owns it (a manager on another connection marshals a foreign id
    /// and the server kills that connection — the lumen-panel-blur-fix crash loop).
    void* background_effect_ = nullptr;
    /// The manager's capabilities said blur (sent once, at bind; may arrive after the
    /// strips exist — they follow it either way, `rebuild_strips_for_blur`).
    bool blur_offered_ = false;
    /// config.toml `[panel] enable` (live): false skips strip creation and exits cleanly
    /// (exit 0 through `loop_.quit(0)` — systemd's Restart=on-failure leaves a clean exit
    /// stopped, freeing the panel's memory until re-enabled).
    bool panel_enabled_ = true;
    /// config.toml `[panel] blur` (the compositor's live config; a flip re-creates).
    bool panel_blur_ = false;
    /// hold_exclusive_zones was sent (once; repeat requests enter the same PID again).
    bool zones_held_ = false;
    /// The compositor is ending the session (logout asked): the connection loss then is
    /// not an error.
    bool session_ending_ = false;
    /// The output the pointer was last on (§5.3's PointerOutput).
    unsigned pointer_output_ = ~0u;
    /// The strips' after_dispatch is due (the sinks poke it).
    bool tick_pending_ = false;
    /// A workspace view change was consumed in needs_tick() and awaits after_tick().
    bool workspaces_pending_ = false;
    /// A strip has an armed repaint whose frame has not run (needs one more wake).
    [[nodiscard]] bool strips_frame_due() {
        if (!panel_enabled_)
            return false;
        for (auto& o : outputs_)
            if (o.strip_created && o.strip.frame_due())
                return true;
        return false;
    }
    /// True when any strip/table/workspace/calendar/menu/invoke work awaits after_tick().
    [[nodiscard]] bool needs_tick() {
        if (!panel_enabled_)
            return false;
        if (workspaces_.bound() && workspaces_.view().take_changed())
            workspaces_pending_ = true;
        return tick_pending_ || workspaces_pending_ ||
               toplevels_.table().pending_changes() != table_none || calendar_.needs_dispatch() ||
               menu_.needs_dispatch() || invokes_pending();
    }
    /// The user bus opens once a strip has drawn (N1 as amended); the link attaches then.
    bool bus_open_ = false;
    bool any_strip_drawn_ = false;
    /// The bus source, added to the loop only when the bus opens: the loop arms
    /// `poll_fd()` once at add_source, and the fd exists then — added earlier (run()'s
    /// source sweep, the bus still closed), the fd never enters the epoll set and no
    /// signal ever wakes the link (the shell's own ppoll loop re-reads the fd every
    /// iteration; the panel's loop does not).
    bus_source* bus_tick_ = nullptr;
    /// zlm_panel_v1.capture: the privacy indicator follows it.
    bool capture_active_ = false;
    /// The configuration report of the last generation with problems ("" none).
    std::string notice_{};
};

/// The startup pin's seam (tests/test_panel_shell_link.cpp; panel_app is its friend):
/// run()'s registration-then-connect order — and its inversion — replayed without
/// running the whole loop (strips, themes, the user bus). The production order drives
/// panel_app::connect_to_display itself, run()'s own member, so an ordering broken
/// there fails the pin; `handler_first = false` replays the inversion the ordering
/// exists to prevent.
struct globals final {
    /// Connects `app`, registering it as its connection's global handler before the
    /// connect when `handler_first` (the production path), after it otherwise. True when
    /// the connect succeeded.
    static bool connect(panel_app& app, const char* socket_name, bool handler_first) {
        if (handler_first)
            return app.connect_to_display(socket_name).ok();
        const bool ok = app.client_.connect({.name = socket_name}).ok();
        app.client_.set_global_handler(&app);
        return ok;
    }
    /// on_global's binds: the toplevels' pair and the ext-workspace manager.
    [[nodiscard]] static bool toplevels_bound(const panel_app& app) {
        return app.toplevels_.bound();
    }
    [[nodiscard]] static bool workspaces_bound(const panel_app& app) {
        return app.workspaces_.bound();
    }
    /// The window table's row count (the wire pin's positive check after a real
    /// toplevel lands).
    [[nodiscard]] static unsigned toplevels_count(const panel_app& app) {
        return app.toplevels_.table().count();
    }
    /// Dispatches the app's connection once (the pin's pump: run()'s loop is what
    /// dispatches in production).
    static void pump(panel_app& app) { (void)app.client_.dispatch(0).ok(); }
    /// The registry names of the bound toplevel globals (0: not seen/bound). They stay
    /// set after the bind — on_global_remove's teardown guard matches them.
    [[nodiscard]] static std::uint32_t zlm_name(const panel_app& app) { return app.zlm_name_; }
    [[nodiscard]] static std::uint32_t wlr_name(const panel_app& app) { return app.wlr_name_; }
    /// Drives the removal pin through the connection's own registry-entry dispatch:
    /// `display::on_global_remove` is the function the wire's registry listener calls
    /// (its seat/output/singleton classification first, then the fallthrough into the
    /// global handler — panel_app::on_global_remove). Only libwayland's demarshal of
    /// the event stays unexercised: no production path withdraws the toplevels'
    /// globals (they are permanent), so a compositor-issued removal for one is not
    /// reachable from a pin.
    static void global_removed(panel_app& app, std::uint32_t name) {
        app.client_.on_global_remove(name);
    }
};

/// The config-read and live-apply seam (tests/test_panel_shell_link.cpp; panel_app is its
/// friend): read_config_fd lives in this file's anonymous namespace, and on_config /
/// apply_config are private members — the pins drive the production reader and apply path
/// through this struct, not copies.
struct config_reader final {
    /// read_config_fd's verdict: 0, or the failing errno.
    [[nodiscard]] static int read(int fd, std::string& out, std::size_t size);
    /// Production `on_config` (reads the memfd, splits layers, parses, calls `apply_config`).
    /// Takes ownership of `fd` (closes it), as the wire listener does.
    static void deliver(panel_app& app, int fd, unsigned size, unsigned generation) {
        app.on_config(fd, size, generation);
    }
    /// Production `apply_config` on a parsed snapshot directly.
    static void apply(panel_app& app, const lx::config::config_snapshot& c) { app.apply_config(c); }
    /// `[panel] enable` as last applied (`true` by default).
    [[nodiscard]] static bool enabled(const panel_app& app) { return app.panel_enabled_; }
    /// Number of currently created strips across all outputs.
    [[nodiscard]] static unsigned strip_count(const panel_app& app) {
        unsigned n = 0;
        for (const auto& o : app.outputs_)
            if (o.strip_created)
                ++n;
        return n;
    }
    /// Runs `app`'s event loop with a safety deadline (`timeout_ms`, quitting with code `2`)
    /// and an optional one-shot callback at `step_ms` (when `step_ms >= 0`): proves
    /// `apply_config(enable=false)` quits cleanly with exit 0 both before `run()` and while
    /// running, while `enable=true` does not quit.
    template <typename F>
    [[nodiscard]] static int run_bounded(panel_app& app, int timeout_ms, int step_ms, F&& step);
};

/// The timer-arm seam (tests/test_panel_shell_link.cpp): arm_fd_timer lives in this file's
/// anonymous namespace — the one checked timerfd_settime the clock's and the tooltip's arm
/// sites share — and the pin drives that production helper through this struct, not a
/// copy. No friendship: the helper is a free function.
struct timer_arm_seam final {
    /// arm_fd_timer's verdict: true when the timer took the setting; false — and one warn
    /// on the file's category — when the kernel refused.
    [[nodiscard]] static bool arm(int fd, const itimerspec& its, const char* timer);
};

/// The bell invoke's seam (tests/test_panel_bell.cpp): request_history_invoke's token
/// branches — no activation available, the fixed table's overflow, the expiry drain —
/// driven without a click. The produced Invoke is read on the app's own link (the test
/// attaches it to the harness's shell); the token table's state is read and set here.
struct invoke_seam final {
    /// The production member the click calls (serial 0: no click serial to bind).
    static void request(panel_app& app, unsigned note_id, const char* key) {
        app.request_history_invoke(note_id, key, 0);
    }
    /// Marks the first `n` slots occupied without a token proxy — overflow's
    /// precondition (a real proxy needs the wire). The marker is never destroyed on the
    /// paths the pin drives, and teardown leaves the table alone. False when `n` exceeds
    /// the table.
    static bool stuff(panel_app& app, unsigned n) {
        if (n > panel_app::k_max_pending_invokes)
            return false;
        for (unsigned i = 0; i < n; ++i) {
            app.invokes_[i] = {};
            app.invokes_[i].token = &app; // any non-null; this pin never destroys it
            app.invokes_[i].deadline_ns = panel_app::now_realtime_ns() + 1'000'000'000LL;
            app.invokes_[i].note_id = 100 + i;
        }
        return true;
    }
    /// Forces every occupied slot expired (the wall clock is not the subject).
    static void expire_all(panel_app& app) {
        const long long past = panel_app::now_realtime_ns() - 1;
        for (panel_app::pending_invoke& t : app.invokes_)
            if (t.token)
                t.deadline_ns = past;
    }
    /// after_tick's expiry drain.
    static void drain_expired(panel_app& app) { app.expire_invokes(); }
    /// Occupied slots (a drained slot's token is null again).
    [[nodiscard]] static unsigned waiting(panel_app& app) {
        unsigned n = 0;
        for (const panel_app::pending_invoke& t : app.invokes_)
            if (t.token)
                ++n;
        return n;
    }
    /// invokes_pending(): the tick gate's term (a waiting-but-unexpired token must cost
    /// no wake).
    [[nodiscard]] static bool gate_pending(panel_app& app) { return app.invokes_pending(); }
    /// The app's own link (the Invoke a branch produced is read on the wire).
    static lx::panel::shell_link& link(panel_app& app) { return app.link_; }
};

/// The strip blur's seam (tests/test_panel_blur.cpp; panel_app is its friend): the
/// `[panel] blur` decision — the config key, the manager's capabilities and the bound
/// manager together deciding what create_strip passes — driven without a live manager.
/// The wire-level half of the pin (the strip actually requesting the effect) runs
/// against the in-process compositor on a real manager.
struct blur_seam final {
    /// apply_config, the member the compositor's config event calls: the [panel] keys of
    /// a parsed configuration applied live (the production reader, not a copy).
    static void apply(panel_app& app, const lx::config::config_snapshot& c) { app.apply_config(c); }
    /// The manager's capabilities event, replayed (the listener's body is this line).
    static void offered(panel_app& app, bool blur) { app.blur_offered_ = blur; }
    /// The manager as the registry bind left it (a sentinel stands in for the proxy).
    static void manager(panel_app& app, void* m) { app.background_effect_ = m; }
    /// The bound manager as on_global left it (0: none seen yet).
    [[nodiscard]] static void* bound(const panel_app& app) { return app.background_effect_; }
    /// The capabilities flag (the offered half of the decision).
    [[nodiscard]] static bool blur_offered(const panel_app& app) { return app.blur_offered_; }
    /// The config half of the decision ([panel] blur as apply_config left it).
    [[nodiscard]] static bool config_blur(const panel_app& app) { return app.panel_blur_; }
    /// The decision itself: what create_strip passes (null: opaque).
    [[nodiscard]] static void* for_strip(const panel_app& app) {
        return app.strip_background_effect();
    }
    /// The app's connection is alive (the wire pin's health check across the flips).
    [[nodiscard]] static bool connected(const panel_app& app) { return app.client_.connected(); }
    /// The live flip: the strips re-created whose blurred() differs.
    static void rebuild(panel_app& app) { app.rebuild_strips_for_blur(); }
};

/// The calendar's Settings button seam (panel_app is its friend): the wiring —
/// open_calendar's handler as the popup holds it — and the launch it forwards, driven
/// at their production members. `fire` runs headless in test_panel_bell.cpp (the
/// produced LaunchSettings read on the wire against the harness's shell); the wiring
/// readback runs open_calendar on the in-process compositor in test_panel_blur.cpp
/// (the popup needs a live parent, a seat and a serial — the click path itself is the
/// calendar popup test's subject).
struct settings_seam final {
    /// open_calendar, the member the strip's clock click source calls (`serial` is the
    /// click's — the popup's grab cites it; the grab's serial validation is the
    /// compositor's and only sharpens the grab, not the wiring).
    static void open_calendar(panel_app& app, panel_app::output_record& o, const lx::rect2i& cell,
                              unsigned serial) {
        app.open_calendar(o, cell, serial);
    }
    /// The handler the calendar holds after open_calendar ran (null: nothing wired —
    /// the pre-fix nullptr).
    [[nodiscard]] static void* calendar_handler(panel_app& app) {
        return reinterpret_cast<void*>(app.calendar_.on_settings_handler());
    }
    /// The handler open_calendar passes (the wiring's expected identity).
    [[nodiscard]] static void* wired_handler() {
        return reinterpret_cast<void*>(&panel_app::on_calendar_settings);
    }
    /// Closes the calendar (the toggle's other way).
    static void close_calendar(panel_app& app) { app.calendar_.close(); }
    /// The production handler itself, driven directly: forwards the click's serial to
    /// the shell link (the LaunchSettings the harness's server reads).
    static void fire(panel_app& app, unsigned serial) {
        panel_app::on_calendar_settings(serial, &app);
    }
    /// The app's own link (the produced LaunchSettings is read on the wire).
    static lx::panel::shell_link& link(panel_app& app) { return app.link_; }
};

/// The strips' tick source: after the display's dispatch (registration order: the loop
/// dispatches sources in order), before the surface frame sources added later — the
/// relayout and repaint requests of one iteration land, then the frames draw them.
struct tick_source final : public lx::runtime::event_source {
    explicit tick_source(panel_app& a) : app{a} {}
    bool prepare(lx::runtime::clock_time& timeout) override {
        if (const bool due = app.needs_tick()) {
            timeout = 0;
            return true;
        }
        // An armed strip repaint needs one more wake a frame later: after_dispatch laid
        // it out and asked for the frame, and without this the loop sleeps until an
        // unrelated event — the clock's wall boundary held a task entry's highlight for
        // a wall minute (diag ticket-20261207013107: click 01:34:17.15, draw 01:35:00.008).
        timeout = app.strips_frame_due() ? 16'000'000 : -1; // one refresh
        return false;
    }
    bool check() override { return app.needs_tick() || app.strips_frame_due(); }
    bool dispatch() override {
        app.tick_pending_ = false;
        app.after_tick();
        return true;
    }
    panel_app& app;
};

template <typename F>
int config_reader::run_bounded(panel_app& app, int timeout_ms, int step_ms, F&& step) {
    tick_source tick{app};
    app.loop_.add_source(&tick);
    lx::runtime::event_loop& loop = app.loop_;
    lx::runtime::timer_source limit{0, lx::runtime::task{[&] { loop.quit(2); }}, false};
    limit.schedule_at(loop.now() + static_cast<long long>(timeout_ms) * 1'000'000);
    loop.add_source(&limit);
    lx::runtime::timer_source trigger{0, lx::runtime::task{[&] { step(); }}, false};
    if (step_ms >= 0) {
        trigger.schedule_at(loop.now() + static_cast<long long>(step_ms) * 1'000'000);
        loop.add_source(&trigger);
    }
    const int code = loop.run();
    if (step_ms >= 0)
        loop.remove_source(&trigger);
    loop.remove_source(&limit);
    loop.remove_source(&tick);
    return code;
}

/// The clock's wall boundary (a timerfd on CLOCK_REALTIME, armed at the next boundary).
struct clock_source final : public lx::runtime::event_source {
    explicit clock_source(panel_app& a, int fd) : app{a}, fd{fd} {}
    bool prepare(lx::runtime::clock_time& timeout) override {
        (void)timeout;
        return false;
    }
    bool check() override { return ready_; }
    bool dispatch() override {
        ready_ = false;
        std::uint64_t expirations = 0;
        while (::read(fd, &expirations, sizeof(expirations)) ==
               static_cast<ssize_t>(sizeof(expirations))) {
        }
        app.on_clock_tick();
        return true;
    }
    [[nodiscard]] int poll_fd() const override { return fd; }
    void on_readable() override { ready_ = true; }
    panel_app& app;
    int fd;
    bool ready_ = false;
};

/// The tray tooltip's delay (a one-shot timerfd on CLOCK_REALTIME; disarmed = 0 wait,
/// which never fires a readable — timerfd's zero interval disarms it).
struct tooltip_source final : public lx::runtime::event_source {
    explicit tooltip_source(panel_app& a, int fd) : app{a}, fd{fd} {}
    bool prepare(lx::runtime::clock_time& timeout) override {
        (void)timeout;
        return false;
    }
    bool check() override { return ready_; }
    bool dispatch() override {
        ready_ = false;
        std::uint64_t expirations = 0;
        while (::read(fd, &expirations, sizeof(expirations)) ==
               static_cast<ssize_t>(sizeof(expirations))) {
        }
        app.show_tooltip();
        return true;
    }
    [[nodiscard]] int poll_fd() const override { return fd; }
    void on_readable() override { ready_ = true; }
    panel_app& app;
    int fd;
    bool ready_ = false;
};

/// The user bus (its fd is one more entry of the poll set; an idle desktop leaves it
/// asleep). The shell link's signals run inside `process()`.
struct bus_source final : public lx::runtime::event_source {
    explicit bus_source(panel_app& a, lx::shell::user_bus& b) : app{a}, bus{b} {}
    bool prepare(lx::runtime::clock_time& timeout) override {
        if (!app.panel_enabled_ || !bus.is_open()) {
            timeout = -1;
            return false;
        }
        timeout = bus.timeout_ms();
        // A deadline sd-bus already counts as passed comes through here as a 0
        // timeout and ends the loop's wait now — the fd never turns readable for
        // it. The loop reads only the timeout out of prepare and discards its
        // return (dispatch is check()'s call alone), so there is nothing to
        // report ready from here. The 0-timeout wake without check()'s deadline
        // term spun the loop at ~830k prepare/s: the panel burned one core at
        // idle on the notebook, M4's 10 s window measured ~10 s of CPU.
        return false;
    }
    bool check() override {
        // A deadline sd-bus already counts as passed is work due NOW — the fd
        // never turns readable for it, so readiness alone would never dispatch
        // it (the prepare()'s 0-timeout alone spun the loop at ~830k wake/s:
        // the panel burned one core at idle, M4's 10 s window measured ~10 s
        // of CPU on the notebook).
        return app.panel_enabled_ && (ready_ || (bus.is_open() && bus.timeout_ms() == 0));
    }
    bool dispatch() override {
        ready_ = false;
        bus.process();
        app.get_link().process();
        app.poke_tick();
        return true;
    }
    [[nodiscard]] int poll_fd() const override { return bus.is_open() ? bus.fd() : -1; }
    void on_readable() override { ready_ = true; }
    panel_app& app;
    lx::shell::user_bus& bus;
    bool ready_ = false;
};

/// The tray's menu and tooltip seam (tests/test_panel_bell.cpp; panel_app is its
/// friend): the tray menu's guard (open_tray_menu refuses while a menu is up) and the
/// hover-out tooltip close, driven at their production members on an app whose start is
/// replicated member by member in run()'s order (calendar init, the registration-then-
/// connect order of connect_to_display, the ui host, the menu's and tooltip's init, the
/// strips' sweep) — the loop's timer and signal sources stay run()'s, so the pins'
/// settle() borrows the loop the way the startup pin borrows the pump. State readers
/// beside the drivers; no behavior is added or changed anywhere else.
struct tray_seam final {
    /// run()'s init minus the loop: what the pins need before they drive members. The
    /// render node's dev_t pins the client tier the way test_ui_host pins it (the
    /// in-process compositor names no main device). False when any step failed.
    [[nodiscard]] static bool start(panel_app& app, const char* socket_name, std::uint64_t device) {
        app.calendar_.init(app.ui_host_);
        if (auto connected = app.connect_to_display(socket_name); !connected) {
            log_app.error(connected.get_error());
            return false;
        }
        lx::ui::host::context_options ho{};
        ho.device_override = device;
        if (auto started = app.ui_host_.start(app.client_, app.loop_, ho); !started) {
            log_app.error(started.get_error());
            return false;
        }
        app.menu_.init(
            {.ui = &app.ui_host_},
            [](const char* name, int px, void* user) {
                return static_cast<panel_app*>(user)->icons_.lookup(name ? name : "", px);
            },
            &app);
        app.tooltip_.init({.ui = &app.ui_host_});
        return true;
    }
    /// run()'s sweep: the strips for the outputs that are already up.
    static void strips(panel_app& app) {
        for (unsigned slot = 0; slot < app.client_.output_capacity(); ++slot)
            if (app.client_.output_at(slot))
                app.create_strip(slot);
    }
    /// The output record of `slot` (the pins' `user`; null past the capacity).
    [[nodiscard]] static panel_app::output_record* output(panel_app& app, unsigned slot) {
        return slot < std::size(app.outputs_) ? &app.outputs_[slot] : nullptr;
    }
    /// The strip was configured and drew (a popup's parent is usable — the bar
    /// test_shell_menu's lifecycle drive waits for).
    [[nodiscard]] static bool strip_drawn(const panel_app& app, unsigned slot) {
        return slot < std::size(app.outputs_) && app.outputs_[slot].strip_created &&
               app.outputs_[slot].strip.first_frame_committed();
    }
    /// A bounded window of run()'s loop (the wayland source, the strips' tick, a poll
    /// timer of the caller's `pred`, a deadline): the frames draw, the connection
    /// dispatches. False when `ms` passed without `pred`.
    template <typename F>
    static bool settle(panel_app& app, F&& pred, int ms) {
        if (pred())
            return true;
        lx::wayland::display_source wayland{app.client_, app.loop_, lx::runtime::task{[] {}}};
        wayland.attach();
        tick_source tick{app};
        app.loop_.add_source(&tick);
        lx::runtime::event_loop& loop = app.loop_;
        lx::runtime::timer_source poll{1'000'000, lx::runtime::task{[&] {
                                           if (pred())
                                               loop.quit(0);
                                       }}};
        lx::runtime::timer_source limit{0, lx::runtime::task{[&] { loop.quit(1); }}, false};
        limit.schedule_at(loop.now() + static_cast<long long>(ms) * 1'000'000);
        loop.add_source(&poll);
        loop.add_source(&limit);
        (void)loop.run();
        loop.remove_source(&limit);
        loop.remove_source(&poll);
        loop.remove_source(&tick);
        return pred();
    }
    /// The app's tray service joins `bus` (the pin rig's; production joins the session's
    /// user bus at open_session_bus). Names requested as in production.
    [[nodiscard]] static bool tray_attach(panel_app& app, lx::shell::user_bus& bus) {
        return app.tray_.attach(bus, true);
    }
    /// The service's after_dispatch (the rig pumps its end and the bus; the results
    /// drain here, as every bus's work does).
    static void tray_after_dispatch(panel_app& app) { app.tray_.after_dispatch(); }
    /// The once-only session-bus open stays shut: after_tick's gate (`bus_open_`) would
    /// otherwise attach the link AND re-attach the tray service to the real user bus —
    /// the rig's bus stands in for it here, and the fixes under pin carry no session-bus
    /// behavior of their own.
    static void hold_session_bus_closed(panel_app& app) { app.bus_open_ = true; }
    /// The service owns org.kde.StatusNotifierWatcher (the rig's driver answers primary).
    [[nodiscard]] static bool tray_watcher_owned(const panel_app& app) {
        return app.tray_.watcher_owned();
    }
    /// The rig's first item is whole (registered, its properties fetched).
    [[nodiscard]] static bool tray_item_ready(const panel_app& app) {
        return app.tray_.count() == 1 && app.tray_.item(0) && app.tray_.item(0)->fetched;
    }
    /// The rig's first item's key (0: none).
    [[nodiscard]] static unsigned tray_item_key(const panel_app& app) {
        return app.tray_.count() == 1 && app.tray_.item(0) ? app.tray_.item(0)->key : 0;
    }
    /// Stages the click a tray menu fetch answers (on_tray_click's pending discipline;
    /// the fetch itself rides the wire paths the tray pins cover).
    static void stage_menu(panel_app& app, unsigned key, panel_app::output_record& o,
                           const lx::rect2i& cell, unsigned serial) {
        app.menu_pending_key_ = key;
        app.menu_pending_strip_ = &o;
        app.menu_pending_cell_ = cell;
        app.menu_pending_serial_ = serial;
    }
    /// The fetch's reply path (the guard's subject).
    static void open_tray_menu(panel_app& app, unsigned key,
                               std::vector<lx::shell::menu_entry> items) {
        app.open_tray_menu(key, std::move(items));
    }
    /// The history menu's open (the bell's click path; the link's rows stay empty here,
    /// so the menu is the two switches, the separator and the header).
    static void open_history(panel_app& app, panel_app::output_record& o, const lx::rect2i& cell,
                             unsigned serial) {
        app.open_history(o, cell, serial);
    }
    /// The second bell click's close (menu_.close() — the replaced menu's on_closed runs).
    static void close_menu(panel_app& app) { app.menu_.close(); }
    /// The strip's hover transition (the tooltip close's subject).
    static void hover(panel_app& app, unsigned key, panel_app::output_record& o,
                      const lx::rect2i& cell) {
        panel_app::tray_hovered(key, cell, &o);
    }
    /// The tooltip timer's work — show_tooltip (the popup's production open).
    static void show_tooltip(panel_app& app) { app.show_tooltip(); }
    // ── readers (the pins' assertions) ──
    [[nodiscard]] static bool menu_open(const panel_app& app) { return app.menu_.is_open(); }
    [[nodiscard]] static unsigned menu_key(const panel_app& app) { return app.menu_key_; }
    /// The open menu belongs to `o`'s strip (the history open's wiring).
    [[nodiscard]] static bool menu_strip_is(const panel_app& app,
                                            const panel_app::output_record& o) {
        return app.menu_strip_ == &o;
    }
    /// The tooltip popup is mapped (close_tooltip's observable: it closes the popup).
    [[nodiscard]] static bool tooltip_open(const panel_app& app) { return app.tooltip_.is_open(); }
    [[nodiscard]] static unsigned tooltip_key(const panel_app& app) { return app.tooltip_key_; }
};

} // namespace lx::panel

// ── the process proper ───────────────────────────────────────────────────────

namespace {

/// The most bytes a wire config may claim (`zlm_panel_v1.config`'s size is the peer's
/// integer): bounded by lx.config's own `k_max_config_report_bytes`, derived from the
/// largest report it can assemble — lx.shell's bridge.cppm bounds its zlm_shell_v1.config
/// listener by the same one, so the readers and the assembly cannot drift apart.
constexpr std::size_t k_max_config_bytes = lx::config::k_max_config_report_bytes;

/// Reads `size` bytes of `fd` (the compositor's sealed memfd) into `out`. 0 on success,
/// the failing errno otherwise — the warn names it. E2BIG when `size` is past
/// k_max_config_bytes: nothing is read and `out` stays empty, never grown (the bound sits
/// here, so no caller can skip it). EIO on hitting EOF short. The read is by offset
/// (::pread, as lx.shell's bridge.cppm reads the same kind of fd): the compositor's
/// build_config_report writes the memfd with a ::write loop, which leaves the open file
/// description's offset at EOF, and the received fd shares that description — an
/// offset-ful ::read would start there and return 0 bytes (the seat probe's synthetic
/// EIO=5 on every non-empty config). A closed fd would fail with EBADF=9 instead.
[[nodiscard]] int read_config_fd(int fd, std::string& out, std::size_t size) {
    out.clear();
    if (size > k_max_config_bytes)
        return E2BIG;
    out.resize(size);
    std::size_t got = 0;
    while (got < size) {
        const ssize_t n = ::pread(fd, out.data() + got, size - got, static_cast<off_t>(got));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return errno;
        }
        if (n == 0)
            return EIO;
        got += static_cast<std::size_t>(n);
    }
    return 0;
}

/// The panel's two timers — the clock's wall boundary and the tooltip's delay — arm through
/// this one checked call (a zeroed `its` disarms, as arm_tooltip(0) does), so no arm site
/// can forget the verdict: a refused timerfd_settime is logged here, once, at the boundary,
/// instead of leaving the timer silently as it was (a tooltip that then never shows, a
/// clock that stops). `timer` names it in the line. True when the timer took the setting.
[[nodiscard]] bool arm_fd_timer(int fd, const itimerspec& its, const char* timer) {
    if (::timerfd_settime(fd, 0, &its, nullptr) == 0)
        return true;
    const int saved = errno;
    lx::panel::log_app.warn("cannot set the {} timer: errno={}", timer, saved);
    return false;
}

constexpr lx::trace::category log_wire{"panel.wire"};

/// wl_pointer's middle button — the bell's do-not-disturb gesture (the strip's codes).
constexpr unsigned k_bell_dnd_button = 0x112;

/// wl_pointer button codes (the strip's state machine speaks them).
constexpr unsigned k_tray_left = 0x110, k_tray_right = 0x111, k_tray_middle = 0x112;

/// A tray item's tooltip appears after this much hovering (GNOME, KDE) — the shell's
/// k_tooltip_delay_ns.
constexpr long long k_tooltip_delay_ns = 500'000'000LL;

/// Percent-decoding of a file:// URI's path (the shell's uri_path; an SNI icon name may
/// name a file URI).
[[nodiscard]] std::string tray_uri_path(std::string_view uri) {
    std::string_view p = uri.substr(7); // after file://
    if (const std::size_t slash = p.find('/'); slash != 0 && slash != std::string_view::npos)
        p = p.substr(slash); // file://host/path
    std::string out;
    for (std::size_t i = 0; i < p.size(); ++i) {
        if (p[i] == '%' && i + 2 < p.size() + 0 &&
            std::isxdigit(static_cast<unsigned char>(p[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(p[i + 2]))) {
            out += static_cast<char>(std::stoi(std::string{p.substr(i + 1, 2)}, nullptr, 16));
            i += 2;
            continue;
        }
        out += p[i];
    }
    return out;
}

/// The file an IconThemePath directory holds for `name` (the shell's find_in_theme_path:
/// direct, or a hicolor-like tree; the nearest size at least px, scalable accepted).
[[nodiscard]] std::string tray_theme_path_file(const std::string& dir, const std::string& name,
                                               int px) {
    if (dir.empty() || name.empty() || name.find('/') != std::string::npos)
        return {};
    std::error_code ec;
    for (const char* ext : {".png", ".svg"}) {
        const std::string direct = dir + "/" + name + ext;
        if (std::filesystem::is_regular_file(direct, ec))
            return direct;
    }
    std::string best;
    int best_size = 0;
    for (const char* theme : {"/hicolor", ""}) {
        const std::filesystem::path root = dir + theme;
        if (!std::filesystem::is_directory(root, ec))
            continue;
        unsigned seen = 0;
        for (const auto& size_dir : std::filesystem::directory_iterator(root, ec)) {
            if (++seen > 64)
                break;
            const std::string sz = size_dir.path().filename().string();
            int s = 0;
            if (sz == "scalable")
                s = 100000;
            else if (std::sscanf(sz.c_str(), "%dx%*d", &s) != 1)
                continue;
            for (const auto& ctx : std::filesystem::directory_iterator(size_dir.path(), ec)) {
                const std::string file =
                    ctx.path().string() + "/" + name + (s == 100000 ? ".svg" : ".png");
                if (!std::filesystem::is_regular_file(file, ec))
                    continue;
                const bool better = best.empty() ||
                                    (s >= px && (best_size < px || s < best_size)) ||
                                    (best_size < px && s > best_size);
                if (better) {
                    best = file;
                    best_size = s;
                }
            }
        }
        if (!best.empty())
            break;
    }
    return best;
}

/// The history invoke's activation token (§3.4): one listener, the panel's tokens only.
const xdg_activation_token_v1_listener k_invoke_token_listener = {
    lx::panel::panel_app::events::invoke_token_done,
};

} // namespace

int lx::panel::config_reader::read(int fd, std::string& out, std::size_t size) {
    return read_config_fd(fd, out, size);
}

bool lx::panel::timer_arm_seam::arm(int fd, const itimerspec& its, const char* timer) {
    return arm_fd_timer(fd, its, timer);
}

long long lx::panel::panel_app::now_realtime_ns() {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<long long>(ts.tv_sec) * 1'000'000'000ll + ts.tv_nsec;
}

lx::panel::panel_app::~panel_app() {
    teardown();
}

int lx::panel::panel_app::fail(const char* what) {
    log_app.error("panel: {}: errno={}", what, errno);
    teardown();
    return 1;
}

void lx::panel::panel_app::teardown() {
    calendar_.close();
    menu_.close();
    tooltip_.close();
    tray_.detach();
    link_.detach();
    bus_.close();
    // The handler (set before the connect, 4562cb8) binds the toplevels' pair and the
    // workspace manager during connect's dispatch; a client_.connect() that fails after
    // that — a roundtrip error or a required global missing mid-connect — has already
    // disconnected (display::fail), the proxies went with the freed wl_display and
    // destroying them again is the recorded lumen-panel-blur-fix UAF (lx.shell guards its
    // background-effect manager the same way). Without the connection they are dropped
    // unbound; with it, the protocol goodbyes still run.
    if (client_.connected()) {
        toplevels_.destroy();
        workspaces_.destroy();
    } else {
        toplevels_.forget();
        workspaces_.forget();
    }
    for (output_record& o : outputs_)
        if (o.strip_created) {
            o.strip.destroy();
            o.strip_created = false;
        }
#ifdef LUMEN_PANEL_BACKGROUND_EFFECT
    // The manager's goodbye, with the same connected() guard as the proxies above (a
    // connect that failed mid-dispatch already freed the wl_display).
    if (background_effect_ && client_.connected())
        ext_background_effect_manager_v1_destroy(
            static_cast<ext_background_effect_manager_v1*>(background_effect_));
#endif
    background_effect_ = nullptr;
    ui_host_.stop();
    if (clock_fd_ >= 0) {
        ::close(clock_fd_);
        clock_fd_ = -1;
    }
    if (tooltip_fd_ >= 0) {
        ::close(tooltip_fd_);
        tooltip_fd_ = -1;
    }
    client_.disconnect();
}

const char* lx::panel::panel_app::connector_of(unsigned output_slot) const {
    const lx::wayland::output* o = client_.output_at(output_slot);
    return o && o->info().name[0] ? o->info().name : "";
}

void lx::panel::panel_app::create_strip(unsigned output_slot) {
    if (!panel_enabled_)
        return;
    if (output_slot >= std::size(outputs_))
        return;
    // The host takes no surface before its start: an output whose first wl_output.done
    // arrived inside connect()'s roundtrips gets its strip from run()'s sweep after the
    // start (one announcing later finds the host up and goes straight through).
    if (!ui_host_.started())
        return;
    output_record& o = outputs_[output_slot];
    if (o.strip_created)
        return;
    o.app = this;
    o.slot = output_slot;
    const lx::wayland::output* out = client_.output_at(output_slot);
    o.global_name = out ? out->info().global_name : 0;
    panel_strip::sources src{};
    src.toplevels = &toplevels_.table();
    src.user = &o;
    src.task_listed = &panel_app::task_listed;
    src.task_flags = &panel_app::task_flags;
    src.task_icon = &panel_app::task_icon;
    src.focused_slot = &panel_app::focused_slot;
    src.fill_workspaces = &panel_app::fill_workspaces;
    src.scroll_workspaces = &panel_app::scroll_workspaces;
    src.fill_clock = &panel_app::fill_clock;
    src.fill_bell = &panel_app::fill_bell;
    src.fill_tray = &panel_app::fill_tray;
    src.tray_icon = &panel_app::tray_icon_src;
    src.tray_letter = &panel_app::tray_letter_src;
    src.clock_popup = &panel_app::clock_popup;
    src.bell_click = &panel_app::bell_clicked;
    src.tray_click = &panel_app::tray_clicked;
    src.tray_hover = &panel_app::tray_hovered;
    src.tray_scroll = &panel_app::tray_scrolled;
    src.pointer_entered = &panel_app::pointer_entered;
    src.request_tick = &panel_app::request_tick;
    if (auto made = o.strip.create(ui_host_, items_, want_, src, &panel_app::on_action, &o,
                                   output_slot, strip_background_effect());
        !made) {
        log_app.error(made.get_error());
        return;
    }
    o.strip_created = true;
    o.strip.set_capturing(capture_active_);
    log_app.info("panel requested on output {} ({})", connector_of(output_slot),
                 toplevels_.table().synced() ? "session state whole" : "waiting for done");
    // The bus opens once a strip has drawn (N1 as amended): the first frame's describe
    // runs in the surface's frame source; the link attaches at the first tick after.
    tick_pending_ = true;
}

void lx::panel::panel_app::destroy_strip(unsigned output_slot) {
    if (output_slot >= std::size(outputs_) || !outputs_[output_slot].strip_created)
        return;
    output_record& o = outputs_[output_slot];
    if (pointer_output_ == output_slot)
        pointer_output_ = ~0u;
    o.strip.destroy();
    o.strip_created = false;
}

void* lx::panel::panel_app::strip_background_effect() const {
#ifdef LUMEN_PANEL_BACKGROUND_EFFECT
    return panel_blur_ && blur_offered_ ? background_effect_ : nullptr;
#else
    return nullptr;
#endif
}

void lx::panel::panel_app::rebuild_strips_for_blur() {
    const bool want = strip_background_effect() != nullptr;
    bool any = false;
    for (unsigned i = 0; i < std::size(outputs_); ++i) {
        if (!outputs_[i].strip_created || outputs_[i].strip.blurred() == want)
            continue;
        destroy_strip(i);
        create_strip(i);
        any = true;
    }
    if (any)
        tick_pending_ = true;
}

void lx::panel::panel_app::on_global(lx::wayland::display& d, std::uint32_t name,
                                     const char* interface, std::uint32_t version) {
    if (std::strcmp(interface, "zwlr_foreign_toplevel_manager_v1") == 0) {
        wlr_name_ = name;
        wlr_version_ = version < 3 ? version : 3;
    } else if (std::strcmp(interface, "zlm_panel_v1") == 0) {
        zlm_name_ = name;
        zlm_version_ = version < 1 ? version : 1;
    } else if (std::strcmp(interface, "ext_workspace_manager_v1") == 0) {
        if (!workspaces_.bound())
            workspaces_.bind(d.native_registry(), name, version < 1 ? version : 1);
    }
#ifdef LUMEN_PANEL_BACKGROUND_EFFECT
    else if (std::strcmp(interface, "ext_background_effect_manager_v1") == 0) {
        if (background_effect_)
            return;
        // The strips' blur ([panel] blur); what it offers comes with the bind. The
        // manager rides this — the strips' — connection: get_background_effect names a
        // strip surface, and an object id resolves only on the connection that owns it.
        auto* manager = static_cast<ext_background_effect_manager_v1*>(wl_registry_bind(
            static_cast<wl_registry*>(d.native_registry()), name,
            &ext_background_effect_manager_v1_interface, version < 1 ? version : 1));
        static const ext_background_effect_manager_v1_listener k_effect_listener = {
            .capabilities =
                [](void* data, ext_background_effect_manager_v1*, std::uint32_t flags) {
                    // May come after the strips: they follow it either way (re-created
                    // when the decision differs from what they were created with).
                    auto& a = *static_cast<panel_app*>(data);
                    a.blur_offered_ =
                        (flags & EXT_BACKGROUND_EFFECT_MANAGER_V1_CAPABILITY_BLUR) != 0;
                    if (a.panel_blur_ && !a.blur_offered_)
                        log_app.info("panel.blur: the compositor offers no blur here; the "
                                     "strip stays opaque");
                    a.rebuild_strips_for_blur();
                },
        };
        background_effect_ = manager;
        ext_background_effect_manager_v1_add_listener(manager, &k_effect_listener, this);
    }
#endif
    // Both toplevel globals present: one bind, the zlm dump with the next dispatch.
    if (zlm_name_ && wlr_name_ && !toplevels_.bound()) {
        panel_session_sink sink{};
        sink.capture = [](bool active, void* user) {
            static_cast<panel_app*>(user)->on_capture(active);
        };
        sink.config = [](int fd, unsigned size, unsigned generation, void* user) {
            static_cast<panel_app*>(user)->on_config(fd, size, generation);
        };
        sink.config_diagnostic = [](unsigned generation, unsigned severity, const char* file,
                                    unsigned line, const char* key, const char* text, void* user) {
            static_cast<panel_app*>(user)->on_config_diagnostic(generation, severity, file, line,
                                                                key, text);
        };
        sink.config_done = [](unsigned generation, bool applied, unsigned errors, unsigned warnings,
                              void* user) {
            static_cast<panel_app*>(user)->on_config_done(generation, applied, errors, warnings);
        };
        sink.synced = [](void* user) { static_cast<panel_app*>(user)->on_synced(); };
        sink.user = this;
        if (toplevels_.bind(d, d.native_registry(), zlm_name_, zlm_version_, wlr_name_,
                            wlr_version_, sink)) {
            // The names stay set: on_global_remove matches them for the teardown (the
            // bind guard above — !toplevels_.bound() — already keeps this from
            // rebinding on anything but a fresh announcement).
            log_wire.info("toplevels bound");
        } else {
            log_app.error("cannot bind the panel's toplevel globals; exiting");
            loop_.quit(1);
        }
    }
}

void lx::panel::panel_app::on_global_remove(lx::wayland::display& d, std::uint32_t name) {
    for (unsigned i = 0; i < std::size(outputs_); ++i)
        if (outputs_[i].strip_created && outputs_[i].global_name == name) {
            log_app.info("output {} gone: its strip closes", connector_of(i));
            destroy_strip(i);
        }
    if (name == zlm_name_ || name == wlr_name_) {
        // A toplevel global went: the session's window facts are gone — the strips draw
        // nothing until a rebind re-syncs (a compositor restart reconnects everything).
        toplevels_.destroy();
        zlm_name_ = wlr_name_ = 0;
        zlm_version_ = wlr_version_ = 0;
    }
    (void)d;
}

void lx::panel::panel_app::on_output_added(lx::wayland::display&, unsigned slot) {
    create_strip(slot);
}

void lx::panel::panel_app::on_capture(bool active) {
    capture_active_ = active;
    for (auto& o : outputs_)
        if (o.strip_created)
            o.strip.set_capturing(active);
    tick_pending_ = true;
}

void lx::panel::panel_app::on_config(int fd, unsigned size, unsigned generation) {
    std::string bytes;
    const int read_err = read_config_fd(fd, bytes, size);
    ::close(fd);
    if (read_err != 0) {
        log_app.warn("config generation {}: the memfd could not be read ({} bytes, errno={})",
                     generation, size, read_err);
        return;
    }
    lx::config::config_text text = lx::config::split_layers(bytes);
    lx::config::diagnostics diag{};
    auto parsed = std::make_unique<lx::config::config_snapshot>();
    if (!lx::config::parse_config(text, *parsed, diag, file_config_.get())) {
        // The compositor never sends a rejected generation's config; this path guards a
        // future wire change: keep the previous configuration in use.
        log_app.warn("config generation {}: the compositor's bytes do not parse", generation);
        return;
    }
    apply_config(*parsed);
    file_config_ = std::move(parsed);
    if (!panel_enabled_)
        return;
    // The report: one notice per generation with problems (as the shell shows one).
    if (!diag.items().empty()) {
        const lx::config::diagnostic& first = diag.items().front();
        notice_ = std::format("{}: {}", first.key[0] ? first.key : "config", first.message);
        show_notice_all(notice_.c_str());
    }
    tick_pending_ = true;
}

void lx::panel::panel_app::on_config_diagnostic(unsigned generation, unsigned severity,
                                                const char* file, unsigned line, const char* key,
                                                const char* text) {
    // The line-by-line report goes to the log; the strip notice holds the first entry
    // (set when the generation's config was applied above).
    log_app.warn("config gen={} sev={} {}:{} key=\"{}\": {}", generation, severity,
                 file && file[0] ? file : "-", line, key ? key : "-", text ? text : "");
}

void lx::panel::panel_app::on_config_done(unsigned generation, bool applied, unsigned errors,
                                          unsigned warnings) {
    (void)generation;
    (void)warnings;
    if (applied && errors == 0 && !notice_.empty()) {
        notice_.clear();
        show_notice_all(nullptr); // a clean reload clears the report
        tick_pending_ = true;
    }
}

void lx::panel::panel_app::apply_config(const lx::config::config_snapshot& c) {
    // [panel] enable (ADR-014 4.2 addendum): false skips strip creation and exits cleanly
    // (exit 0 through the event loop — systemd's Restart=on-failure leaves a clean exit
    // dead, freeing the panel's memory until re-enabled).
    panel_enabled_ = c.panel.enable;
    if (!panel_enabled_) {
        calendar_.close();
        menu_.close();
        close_tooltip();
        for (unsigned i = 0; i < std::size(outputs_); ++i)
            destroy_strip(i);
        if (clock_fd_ >= 0) {
            itimerspec disarm{};
            (void)::timerfd_settime(clock_fd_, 0, &disarm, nullptr);
        }
        tick_pending_ = false;
        workspaces_pending_ = false;
        log_app.info("panel disabled by configuration; exiting");
        loop_.quit(0);
        return;
    }
    // [panel]: the item keys, live (§4.2). The capture indicator and the notice are not
    // user items. The bell landed with phase 3; the tray's cells serve §5.1's moved
    // tray_service (its [panel].tray key was always in the schema).
    strip_items want{};
    want.apps = c.panel.apps;
    want.workspaces = c.panel.workspaces;
    want.tasks = c.panel.tasks;
    want.clock = c.panel.clock;
    want.logout = c.panel.logout;
    want.tray = c.panel.tray;
    want.bell = c.panel.bell;
    want_ = want;
    for (auto& o : outputs_)
        if (o.strip_created)
            o.strip.set_items(want);
    // [panel] blur (live): the strips' translucent/opaque buffers and the blur effect
    // are picked at create — a flip re-creates the strips whose blurred() differs
    // (rebuild_backgrounds' rule, the shell's rebuild_panels shape).
    if (panel_blur_ != c.panel.blur) {
        panel_blur_ = c.panel.blur;
        rebuild_strips_for_blur();
    }
    // [clock]: live (§4.1). The calendar re-configures at once; a later open reads it.
    clock_settings_ = c.clock;
    ++clock_rev_;
    arm_clock_timer();
    calendar_.configure(clock_settings_, time(nullptr));
    for (auto& o : outputs_)
        if (o.strip_created)
            o.strip.clock_changed();
}

void lx::panel::panel_app::show_notice_all(const char* text) {
    for (auto& o : outputs_)
        if (o.strip_created)
            o.strip.set_notice(text);
}

void lx::panel::panel_app::on_synced() {
    if (!panel_enabled_)
        return;
    hold_zones();
    // The strips drew nothing so far (the barrier): their first describe happens on the
    // next frame (the repaint request arms it).
    for (auto& o : outputs_)
        if (o.strip_created)
            o.strip.theme_changed();
    tick_pending_ = true;
}

void lx::panel::panel_app::hold_zones() {
    // §5.4: the process becomes a zone-hold owner, so its restart does not bounce every
    // maximized window (the hold survives a destroyed strip for the hold's bound). A
    // logout clears every owner.
    if (zones_held_)
        return;
#ifdef LUMEN_PANEL_ZLM
    if (void* z = toplevels_.zlm()) {
        zlm_panel_v1_hold_exclusive_zones(static_cast<zlm_panel_v1*>(z));
        zones_held_ = true;
        log_app.info("exclusive zones held");
    }
#endif
}

void lx::panel::panel_app::request_logout() {
#ifdef LUMEN_PANEL_ZLM
    if (void* z = toplevels_.zlm()) {
        zlm_panel_v1_logout(static_cast<zlm_panel_v1*>(z));
        session_ending_ = true;
        client_.expect_hangup();
        log_app.info("logout requested");
    }
#endif
}

void lx::panel::panel_app::after_tick() {
    if (!panel_enabled_)
        return;
    const unsigned table_changes = toplevels_.table().drain_changes();
    if (table_changes != table_none)
        for (auto& o : outputs_)
            if (o.strip_created)
                o.strip.table_changed(table_changes);
    // The workspace view's done (the strips redraw what differs), then the strips.
    if (workspaces_pending_ || (workspaces_.bound() && workspaces_.view().take_changed())) {
        workspaces_pending_ = false;
        for (auto& o : outputs_)
            if (o.strip_created)
                o.strip.workspaces_changed();
    }
    for (auto& o : outputs_)
        if (o.strip_created) {
            o.strip.after_dispatch();
            if (o.strip.first_frame_committed())
                any_strip_drawn_ = true;
        }
    calendar_.after_dispatch();
    // The history menu's levels (a hover's redraw, a deferred close's drain), and the
    // history invokes whose token never completed within its bound (§3.4: they go on
    // without one, as the shell's own expired tokens do).
    menu_.after_dispatch();
    tooltip_.after_dispatch();
    expire_invokes();
    // The tray (§5.1): read again what the items signalled since the last iteration
    // (one GetAll each), then redraw the strips when the items changed. An item that
    // went takes its menu and tooltip along, as the shell's did.
    tray_.after_dispatch();
    if (tray_.rev() != tray_rev_seen_) {
        tray_rev_seen_ = tray_.rev();
        for (auto& o : outputs_)
            if (o.strip_created)
                o.strip.tray_changed();
        if (menu_key_ && !tray_.find(menu_key_))
            menu_.close();
        if (tooltip_key_ && !tray_.find(tooltip_key_))
            close_tooltip();
    }
    // N1 as amended: the bus opens once a strip's first frame is on screen (it never
    // delays the panel); the link discovers the shell on it.
    if (any_strip_drawn_ && !bus_open_) {
        bus_open_ = true;
        open_session_bus();
    }
    // A closed strip (its output went, or the compositor closed it): the process exits
    // and is restarted (the systemd unit's Restart=on-failure; the zone hold keeps the
    // strip's space).
    for (auto& o : outputs_)
        if (o.strip_created && o.strip.closed()) {
            log_app.warn("the strip on output {} closed; exiting", connector_of(o.slot));
            loop_.quit(1);
        }
}

void lx::panel::panel_app::open_session_bus() {
    if (!bus_.open()) {
        log_app.info("no user bus; the launcher link stays closed");
        return;
    }
    // The fd exists now: arm it in the loop's epoll set (see bus_tick_'s note) — the
    // link's signals (Changed, PropertiesChanged, LaunchFailed) wake the loop from here.
    if (bus_tick_)
        loop_.add_source(bus_tick_);
    shell_link_sink sink{};
    sink.launcher_open = [](bool open, void* user) {
        auto& a = *static_cast<panel_app*>(user);
        for (auto& o : a.outputs_)
            if (o.strip_created)
                o.strip.set_apps(true, open);
        a.tick_pending_ = true;
    };
    sink.launch_failed = [](const char* text, void* user) {
        auto& a = *static_cast<panel_app*>(user);
        a.show_notice_all(text);
        a.tick_pending_ = true;
    };
    // The bell's state (§5.2): the strips redraw the indicator; and while the shell did
    // not serve org.freedesktop.Notifications the panel showed the configuration notice
    // itself (as today) — it drops it when the server appears, the shell posting the
    // report as a notification from then on.
    sink.bell_changed = [](void* user) {
        auto& a = *static_cast<panel_app*>(user);
        if (a.link_.bell().owned && !a.notice_.empty()) {
            a.notice_.clear();
            a.show_notice_all(nullptr);
        }
        for (auto& o : a.outputs_)
            if (o.strip_created)
                o.strip.bell_changed();
        a.tick_pending_ = true;
    };
    sink.user = this;
    if (link_.attach(bus_.bus(), sink))
        log_app.info("launcher link on {}", link_.shell_name());
    // The tray (§5.1): the watcher and host names are this process's in every session
    // (the shell's copy died with the strip). Same connection, same fd — the bus_source's
    // wake serves it; the items'
    // GetAlls answer on it and after_tick's after_dispatch() reads them.
    if (!tray_.attach(bus_))
        log_app.warn("the tray service did not start (another watcher keeps the names)");
}

bool lx::panel::panel_app::task_listed(unsigned slot, void* user) {
    auto& rec = *static_cast<output_record*>(user);
    const toplevel_table& t = rec.app->toplevels_.table();
    const toplevel_record* r = t.record(slot);
    if (!r || r->seq == 0)
        return false;
    // M13: only this output's windows (the outputs the window is on, as the wlr
    // output_enter events named them).
    if (!(r->outputs & (1u << rec.slot)))
        return false;
    // A modal dialog over a listed window is not listed itself (the layout's rule; the
    // compositor redirects the parent's activation to the dialog). Without parent facts
    // at v3 the dialog waits until it loses the flag.
    if (r->zlm_flags & tl_modal)
        return false;
    // W.7: the current workspaces' windows (sticky — a null workspace — and windows whose
    // workspace is not known list everywhere; minimized list dimmed).
    if (r->workspace && !(r->zlm_flags & tl_sticky) &&
        !rec.app->workspaces_.view().is_active(r->workspace))
        return false;
    return true;
}

unsigned lx::panel::panel_app::task_flags(unsigned slot, void* user) {
    auto& rec = *static_cast<output_record*>(user);
    const toplevel_record* r = rec.app->toplevels_.table().record(slot);
    if (!r)
        return 0;
    unsigned f = 0;
    if (r->zlm_flags & tl_demands_attention)
        f |= cell_attention;
    if (r->zlm_flags & tl_not_responding)
        f |= cell_not_responding;
    if (r->wlr_flags & wlr_minimized)
        f |= cell_minimized;
    return f;
}

unsigned lx::panel::panel_app::focused_slot(void* user) {
    auto& rec = *static_cast<output_record*>(user);
    const toplevel_table& t = rec.app->toplevels_.table();
    unsigned order[k_max_toplevels];
    const unsigned n = t.ordered(order, k_max_toplevels);
    for (unsigned i = 0; i < n; ++i) {
        const toplevel_record* r = t.record(order[i]);
        if (r && (r->wlr_flags & wlr_activated))
            return order[i];
    }
    return ~0u;
}

const std::uint32_t* lx::panel::panel_app::task_icon(unsigned slot, int px, void* user) {
    auto& rec = *static_cast<output_record*>(user);
    const toplevel_record* r = rec.app->toplevels_.table().record(slot);
    if (!r)
        return nullptr;
    // 1. The name the window gave (zlm_panel_v1.icon), in the icon theme. 2. The app id as
    // an icon name. The desktop entry's Icon= fallback is lx.shell:app_catalog's, which
    // the panel process does not link (ADR-014 §1.3: neither module imports the other).
    if (r->icon_name[0])
        if (const std::uint32_t* p = rec.app->icons_.lookup(r->icon_name, px))
            return p;
    if (r->app_id[0])
        if (const std::uint32_t* p = rec.app->icons_.lookup(r->app_id, px))
            return p;
    return nullptr;
}

void lx::panel::panel_app::fill_workspaces(panel_ws_input& out, void* user) {
    auto& rec = *static_cast<output_record*>(user);
    panel_app& a = *rec.app;
    if (!a.workspaces_.bound() || !a.workspaces_.synced())
        return;
    // The output's group's workspaces, in coordinate order (the strip's indicator is its
    // output's, as the in-shell one was — W.7; a bar shows its own output).
    void* output =
        a.client_.output_at(rec.slot) ? a.client_.output_at(rec.slot)->native() : nullptr;
    if (!output)
        return;
    int ws[lx::shell::k_max_shell_workspaces];
    const unsigned n = a.workspaces_.view().of_output(output, ws, std::size(ws));
    for (unsigned i = 0; i < n && out.count < k_max_ws_cells; ++i) {
        const lx::shell::shell_workspace* w = a.workspaces_.view().get(ws[i]);
        if (!w)
            continue;
        panel_ws_item& item = out.items[out.count++];
        *std::format_to_n(item.name, sizeof(item.name) - 1, "{}", w->name).out = '\0';
        unsigned flags = 0;
        if (w->state & lx::shell::shell_ws_active)
            flags |= ws_cell_active;
        // Occupied: a window of this strip's list is on it (a sticky window is on every).
        const toplevel_table& t = a.toplevels_.table();
        unsigned slots[k_max_toplevels];
        const unsigned wn = t.ordered(slots, k_max_toplevels);
        for (unsigned k = 0; k < wn; ++k) {
            const toplevel_record* r = t.record(slots[k]);
            if (!r || !(r->outputs & (1u << rec.slot)))
                continue;
            if (r->workspace == w->proxy || (!r->workspace && (r->zlm_flags & tl_sticky)))
                flags |= ws_cell_occupied;
        }
        if (w->state & lx::shell::shell_ws_urgent)
            flags |= ws_cell_urgent;
        item.flags = flags;
        item.rev = w->rev;
        item.id = ws[i];
    }
}

void lx::panel::panel_app::scroll_workspaces(int dir, void* user) {
    auto& rec = *static_cast<output_record*>(user);
    panel_app& a = *rec.app;
    if (!a.workspaces_.bound())
        return;
    // The next (or previous) workspace of this output's group, wrapping.
    void* output =
        a.client_.output_at(rec.slot) ? a.client_.output_at(rec.slot)->native() : nullptr;
    if (!output)
        return;
    int ws[lx::shell::k_max_shell_workspaces];
    const unsigned n = a.workspaces_.view().of_output(output, ws, std::size(ws));
    if (n == 0)
        return;
    int current = -1;
    for (unsigned i = 0; i < n; ++i)
        if (const lx::shell::shell_workspace* w = a.workspaces_.view().get(ws[i]);
            w && (w->state & lx::shell::shell_ws_active))
            current = static_cast<int>(i);
    const int next = current < 0 ? 0 : (current + dir + static_cast<int>(n)) % static_cast<int>(n);
    a.workspaces_.activate(ws[next]);
}

void lx::panel::panel_app::fill_clock(panel_clock& out, void* user) {
    auto& rec = *static_cast<output_record*>(user);
    const clock_text text = format_clock(time(nullptr), rec.app->clock_settings_);
    *std::format_to_n(out.text, sizeof(out.text) - 1, "{}", text.panel).out = '\0';
    out.rev = rec.app->clock_rev_;
    // The width is the strip's (its scale): left 0, the strip measures.
}

void lx::panel::panel_app::clock_popup(const lx::rect2i& cell, unsigned serial, void* user) {
    auto& rec = *static_cast<output_record*>(user);
    rec.app->open_calendar(rec, cell, serial);
}

void lx::panel::panel_app::pointer_entered(void* user) {
    auto& rec = *static_cast<output_record*>(user);
    panel_app& a = *rec.app;
    if (a.pointer_output_ == rec.slot)
        return;
    a.pointer_output_ = rec.slot;
    // §5.3: the launcher opens on the output the pointer was last on, when no window is
    // focused. Fire-and-forget; a dead shell reports through the next ToggleLauncher.
    a.get_link().set_pointer_output(a.connector_of(rec.slot));
}

void lx::panel::panel_app::request_tick(void* user) {
    static_cast<output_record*>(user)->app->poke_tick();
}

void lx::panel::panel_app::open_calendar(output_record& o, const lx::rect2i& cell,
                                         unsigned serial) {
    // One popup at a time (open_history's own discipline, mirrored): a click on the
    // clock drops the history menu first — its keyboard flip uncounts through
    // menu_closed — so two on_demand surfaces of this client never stand open together
    // with an undefined focus between them.
    close_history_menu();
    if (calendar_.is_open()) {
        calendar_.close(); // a second press toggles it, as the shell's clock did
        return;
    }
    // The keyboard flip (§3.4): the strip counts its popups and commits the role.
    calendar_.set_keyboard_flip(
        [](bool on, void* user) { static_cast<output_record*>(user)->strip.key_popup(on); }, &o);
    // The anchor: the clock's cell, the popup slides below it (right inset as the shell's).
    lx::rect2i anchor{cell.x, cell.y + cell.height, cell.width, 1};
    if (!calendar_.open(o.strip.popup_parent(), anchor, serial, clock_settings_, time(nullptr),
                        &panel_app::on_calendar_settings, this))
        log_app.warn("the calendar popup did not open");
}

void lx::panel::panel_app::on_calendar_settings(unsigned serial, void* user) {
    auto& a = *static_cast<panel_app*>(user);
    if (!a.link_.launch_settings(serial))
        log_app.warn("the settings did not launch (no shell link)");
}

// ── the bell (§5.2): the indicator's facts, its click, its history menu ──────

void lx::panel::panel_app::fill_bell(panel_bell& out, void* user) {
    auto& rec = *static_cast<output_record*>(user);
    const lx::shell::shell_notify_state& b = rec.app->link_.bell();
    // The indicator shows while the shell serves org.freedesktop.Notifications (§5.2):
    // until then the strip's notice row carries the configuration report, as before.
    out.shown = b.owned;
    out.dnd = b.dnd;
    out.unread = b.unread;
}

void lx::panel::panel_app::bell_clicked(const lx::rect2i& cell, unsigned serial, unsigned button,
                                        void* user) {
    auto& rec = *static_cast<output_record*>(user);
    rec.app->on_bell_click(rec, cell, serial, button);
}

void lx::panel::panel_app::on_bell_click(output_record& o, const lx::rect2i& cell, unsigned serial,
                                         unsigned button) {
    // A middle click toggles do-not-disturb (KDE's gesture, ADR-011 N4): the link's
    // SetDnd, the shell persists it as its own and answers with a Changed. The toggle's
    // basis is the effective dnd — the wire's (the manual bit is the shell's alone).
    if (button == k_bell_dnd_button) {
        if (!link_.set_dnd(!link_.bell().dnd))
            log_app.warn("the bell's do-not-disturb did not toggle (no shell link)");
        return;
    }
    // Any other click: the history menu, a second one closing it (as the shell's did).
    if (menu_.is_open()) {
        menu_.close();
        return;
    }
    open_history(o, cell, serial);
}

void lx::panel::panel_app::open_history(output_record& o, const lx::rect2i& cell, unsigned serial) {
    calendar_.close();
    // A tray menu fetch left in flight would answer under this menu (the shell's
    // open_history spent the pending key first, shell_desktop's did the same).
    menu_pending_key_ = 0;
    if (!menu_strip_ || menu_strip_ != &o)
        menu_strip_ = nullptr;
    if (!o.strip.popup_parent().valid())
        return;
    // The rows from the link's last GetState: the fixed-capacity table the §3.5 cap
    // bounds (24 rows), the actions it reserves, and the menu entries themselves — a
    // click-time build, never a steady frame's.
    lx::shell::shell_notify_entry rows[lx::shell::k_notify_history_max];
    const unsigned n = link_.bell_history(rows, std::size(rows));
    std::vector<lx::shell::menu_entry> items =
        build_history_menu(link_.bell(), rows, n, history_actions_);
    // The keyboard flip (§3.4, ADR-011 N6): the menu takes keys while open — the strip
    // counts it and commits on_demand; menu_closed uncounts it.
    o.strip.key_popup(true);
    log_app.info("history menu: {} rows", n);
    if (!menu_.open(
            o.strip.popup_parent(), cell, std::move(items), serial,
            [](int id, void* user) { static_cast<panel_app*>(user)->menu_activate(id, user); },
            [](void* user) { static_cast<panel_app*>(user)->menu_closed(user); }, nullptr, this,
            "history")) {
        o.strip.key_popup(false);
        log_app.warn("the history menu did not open");
        return;
    }
    menu_strip_ = &o;
}

void lx::panel::panel_app::close_history_menu() {
    if (menu_.is_open())
        menu_.close();
}

void lx::panel::panel_app::menu_activate(int id, void* user) {
    auto& a = *static_cast<panel_app*>(user);
    const unsigned serial = a.menu_strip_ ? a.menu_strip_->strip.press_serial() : 0;
    // The tray's menu (§5.1): the ids are the dbusmenu's, a click is Event(id, "clicked").
    if (a.menu_key_) {
        a.tray_.menu_event(a.menu_key_, id, "clicked");
        return;
    }
    if (id == k_menu_id_dnd) {
        // The menu's first entry: the same toggle the middle click runs (the basis is
        // the effective dnd — the wire's).
        if (!a.link_.set_dnd(!a.link_.bell().dnd))
            log_app.warn("the bell's do-not-disturb did not toggle (no shell link)");
        return;
    }
    if (id == k_menu_id_clear) {
        a.link_.clear_history();
        return;
    }
    const history_menu_action* act = a.history_actions_.get(id);
    if (!act)
        return;
    if (!act->open) {
        a.link_.forget(act->note_id);
        return;
    }
    a.request_history_invoke(act->note_id, "default", serial);
}

void lx::panel::panel_app::menu_closed(void* user) {
    auto& a = *static_cast<panel_app*>(user);
    // The tray's menu: dbusmenu's "closed", and the service stops following its layout.
    if (a.menu_key_) {
        a.tray_.menu_event(a.menu_key_, 0, "closed");
        a.tray_.set_menu_shown(0);
        a.menu_key_ = 0;
    }
    if (a.menu_strip_) {
        // The keyboard is back: the strip's count drops and the role commits none.
        a.menu_strip_->strip.key_popup(false);
        a.menu_strip_ = nullptr;
    }
}

bool lx::panel::panel_app::invokes_pending() const {
    const long long now = now_realtime_ns();
    for (const pending_invoke& t : invokes_)
        if (t.token && t.deadline_ns <= now)
            return true; // only expired ones: a waiting token costs no wake
    return false;
}

void lx::panel::panel_app::request_history_invoke(unsigned note_id, const char* key,
                                                  unsigned serial) {
    // The panel mints the token (§3.4/§5.2: an activation token comes from the process
    // that received the click) on its own connection, bound for the click's serial —
    // the compositor then finds it grantable and the opened window may take focus.
    void* activation = client_.native_global(lx::wayland::global_kind::activation);
    lx::wayland::seat* seat = client_.default_seat();
    if (!activation || !seat) {
        // No activation: at once, without a token (the shell sends no ActivationToken).
        link_.invoke(note_id, key, "");
        return;
    }
    pending_invoke* slot = nullptr;
    for (pending_invoke& t : invokes_)
        if (!t.token) {
            slot = &t;
            break;
        }
    if (!slot) {
        // Four in flight is beyond any click path: go on without a token (§3.5's
        // overflow discipline — reject, and the action still runs).
        log_app.warn("no pending-invoke slot; invoking without an activation token");
        link_.invoke(note_id, key, "");
        return;
    }
    auto* tok = xdg_activation_v1_get_activation_token(static_cast<xdg_activation_v1*>(activation));
    xdg_activation_token_v1_add_listener(tok, &k_invoke_token_listener, this);
    if (serial)
        xdg_activation_token_v1_set_serial(tok, serial, static_cast<wl_seat*>(seat->native()));
    xdg_activation_token_v1_commit(tok);
    *slot = {};
    slot->token = tok;
    slot->deadline_ns = now_realtime_ns() + k_invoke_token_timeout_ns;
    slot->note_id = note_id;
    *std::format_to_n(slot->key, sizeof(slot->key) - 1, "{}", key ? key : "").out = '\0';
}

void lx::panel::panel_app::events::invoke_token_done(void* data, xdg_activation_token_v1* tok,
                                                     const char* s) {
    auto& a = *static_cast<panel_app*>(data);
    // The slot whose proxy the done names (the shell's token_done matches the same way).
    for (pending_invoke& t : a.invokes_)
        if (t.token == tok) {
            if (t.tray_key)
                a.finish_tray_activate(t, s);
            else
                a.finish_history_invoke(t, s);
            return;
        }
    xdg_activation_token_v1_destroy(tok);
}

void lx::panel::panel_app::finish_history_invoke(pending_invoke& t, const char* token) {
    if (t.token) {
        xdg_activation_token_v1_destroy(static_cast<xdg_activation_token_v1*>(t.token));
        t.token = nullptr;
    }
    link_.invoke(t.note_id, t.key, token ? token : "");
    t.deadline_ns = 0;
    t.note_id = 0;
    t.key[0] = '\0';
}

void lx::panel::panel_app::expire_invokes() {
    const long long now = now_realtime_ns();
    for (pending_invoke& t : invokes_)
        if (t.token && t.deadline_ns <= now) {
            if (log_app.enabled(lx::trace::level::debug))
                log_app.debug("pending action: no activation token within 100 ms: going on "
                              "without one");
            if (t.tray_key)
                finish_tray_activate(t, nullptr);
            else
                finish_history_invoke(t, nullptr);
        }
}

// ── the tray (§5.1): the watcher and host, the strip's cells, menus, tooltips ──

void lx::panel::panel_app::fill_tray(panel_tray_input& out, void* user) {
    // The strip's sources' `user` is the strip's output record; the app hangs off it
    // (fill_bell's shape).
    auto& rec = *static_cast<output_record*>(user);
    panel_app& a = *rec.app;
    out.count = 0;
    for (unsigned i = 0; i < a.tray_.count() && out.count < k_max_tray_cells; ++i)
        if (const tray_item* it = a.tray_.item(i); it && !it->hidden())
            out.items[out.count++] = {it->key, it->rev};
}

const std::uint32_t* lx::panel::panel_app::tray_icon_src(unsigned key, int px, void* user) {
    auto& rec = *static_cast<output_record*>(user);
    return rec.app->tray_icon(key, px);
}

char lx::panel::panel_app::tray_letter_src(unsigned key, void* user) {
    auto& rec = *static_cast<output_record*>(user);
    const tray_item* it = rec.app->tray_.find(key);
    const std::string& s = it ? (!it->title.empty() ? it->title : it->id) : std::string{};
    return s.empty() ? '?' : s[0];
}

const std::uint32_t* lx::panel::panel_app::tray_icon(unsigned key, int px) {
    const tray_item* it = tray_.find(key);
    if (!it)
        return nullptr;
    for (auto& c : tray_icons_)
        if (c.key == key && c.rev == it->rev && c.px == px)
            return c.pixels.empty() ? nullptr : c.pixels.data();
    tray_icon_entry* entry = nullptr;
    for (auto& c : tray_icons_)
        if (c.key == key)
            entry = &c;
    if (!entry) {
        // Entries of items that went are reused first.
        for (auto& c : tray_icons_)
            if (!tray_.find(c.key))
                entry = &c;
        if (!entry) {
            tray_icons_.push_back({});
            entry = &tray_icons_.back();
        }
    }
    entry->key = key;
    entry->rev = it->rev;
    entry->px = px;
    entry->pixels.clear();
    const bool attention = it->status == "NeedsAttention";
    const std::string& name =
        attention && !it->attention_icon_name.empty() ? it->attention_icon_name : it->icon_name;
    const std::vector<sni_pixmap>& pixmaps =
        attention && !it->attention.empty() ? it->attention : it->icon;
    const std::uint32_t* base = nullptr;
    if (!name.empty()) {
        // A file:// URI decodes to its path first (the spec allows one for IconName);
        // then IconThemePath (an application's own icons) before the theme.
        std::string named = name;
        if (named.starts_with("file://"))
            named = tray_uri_path(named);
        const std::string file = tray_theme_path_file(it->theme_path, named, px);
        base = icons_.lookup(file.empty() ? named.c_str() : file.c_str(), px);
    }
    if (base) {
        entry->pixels.assign(base, base + static_cast<std::ptrdiff_t>(px) * px);
    } else if (const sni_pixmap* p = choose_pixmap(pixmaps, px)) {
        pixmap_to_icon(*p, px, entry->pixels);
    } else {
        return nullptr;
    }
    // The overlay, composited over (premultiplied source-over), as the shell's.
    std::vector<std::uint32_t> overlay;
    if (!it->overlay_icon_name.empty()) {
        if (const std::uint32_t* o = icons_.lookup(it->overlay_icon_name.c_str(), px))
            overlay.assign(o, o + static_cast<std::ptrdiff_t>(px) * px);
    } else if (const sni_pixmap* p = choose_pixmap(it->overlay, px)) {
        pixmap_to_icon(*p, px, overlay);
    }
    for (std::size_t i = 0; i < overlay.size() && i < entry->pixels.size(); ++i) {
        const std::uint32_t s = overlay[i], d = entry->pixels[i];
        const unsigned ia = 255u - (s >> 24);
        std::uint32_t out = 0;
        for (unsigned sh = 0; sh < 32; sh += 8) {
            const unsigned v = ((s >> sh) & 0xFFu) + (((d >> sh) & 0xFFu) * ia + 127u) / 255u;
            out |= (v > 255u ? 255u : v) << sh;
        }
        entry->pixels[i] = out;
    }
    return entry->pixels.data();
}

void lx::panel::panel_app::tray_clicked(const lx::rect2i& cell, unsigned serial, unsigned button,
                                        unsigned key, void* user) {
    auto& rec = *static_cast<output_record*>(user);
    rec.app->on_tray_click(rec, cell, serial, button, key);
}

void lx::panel::panel_app::on_tray_click(output_record& o, const lx::rect2i& cell, unsigned serial,
                                         unsigned button, unsigned key) {
    const tray_item* it = tray_.find(key);
    if (!it)
        return;
    close_tooltip();
    // Screen coordinates for Activate / ContextMenu: the cell's centre in the output's
    // logical space (the strip's cells are its local ones).
    const lx::wayland::output* out = client_.output_at(o.slot);
    const int lx = out ? out->info().logical.x : 0;
    const int ly = out ? out->info().logical.y : 0;
    const int x = lx + cell.x + cell.width / 2;
    const int y = ly + cell.y + cell.height;
    // Right, or left on a menu-only item, asks for the dbusmenu (the AboutToShow and
    // LayoutUpdated follow rides the same fetch).
    const bool menu =
        (button == k_tray_right || (button == k_tray_left && it->item_is_menu)) && it->has_menu();
    if (menu) {
        // One popup at a time (open_calendar's own discipline, mirrored): the clock's
        // calendar and the history menu go first — the keyboard flips uncount through
        // their close handlers.
        calendar_.close();
        close_history_menu();
        menu_pending_key_ = key;
        menu_pending_strip_ = &o;
        menu_pending_cell_ = cell;
        menu_pending_serial_ = serial;
        if (!tray_.fetch_menu(
                key,
                [](unsigned key, std::vector<lx::shell::menu_entry> items, void* user) {
                    static_cast<panel_app*>(user)->open_tray_menu(key, std::move(items));
                },
                this))
            menu_pending_key_ = 0;
        return;
    }
    if (button == k_tray_right) {
        tray_.context_menu(key, x, y);
        return;
    }
    if (button != k_tray_left && button != k_tray_middle)
        return;
    // A token first (ProvideXdgActivationToken), so the application may raise its window
    // — the click's serial binds it, the item's id names it.
    request_tray_activate(key, x, y, serial, button == k_tray_middle, it->id.c_str());
}

void lx::panel::panel_app::tray_hovered(unsigned key, const lx::rect2i& cell, void* user) {
    auto& rec = *static_cast<output_record*>(user);
    panel_app& a = *rec.app;
    // A hover transition ends the shown tooltip at once (the shell closed it on every
    // tray_hover): key 0 means the pointer left the tray — nothing else unmaps it.
    a.close_tooltip();
    a.tooltip_key_ = key;
    a.tooltip_strip_ = key ? &rec : nullptr;
    a.tooltip_cell_ = cell;
    // The 500 ms timer, unless a menu is open (the shell's rule) — or nothing hovers.
    a.arm_tooltip(key && !a.menu_.is_open() ? k_tooltip_delay_ns : 0);
}

void lx::panel::panel_app::tray_scrolled(unsigned key, int delta, void* user) {
    static_cast<output_record*>(user)->app->tray_.scroll(key, -delta * 120, false);
}

void lx::panel::panel_app::open_tray_menu(unsigned key, std::vector<lx::shell::menu_entry> items) {
    if (menu_.is_open() && menu_key_ == key) {
        // The layout changed while shown (LayoutUpdated).
        menu_.replace_items(std::move(items));
        return;
    }
    if (menu_pending_key_ != key)
        return; // asked for something else since
    output_record& o = *menu_pending_strip_;
    const unsigned serial = menu_pending_serial_;
    const lx::rect2i cell = menu_pending_cell_;
    menu_pending_key_ = 0;
    // Never open over another menu: the shell refused a history (or launcher) menu here,
    // and menu_.open's close-over-open would run the replaced menu's on_closed after
    // menu_key_ was already swapped — half-wiring the new menu (menu_activate would take
    // the history path, the "closed" event never sent for this key).
    if (calendar_.is_open() || menu_.is_open() || items.empty() || !tray_.find(key))
        return;
    if (!o.strip_created) // the strip went while the GetLayout was in flight
        return;
    if (!o.strip.popup_parent().valid())
        return;
    // The keyboard flip (§3.4, ADR-011 N6): the menu takes keys while open — the strip
    // counts it and commits on_demand; menu_closed uncounts it.
    o.strip.key_popup(true);
    menu_strip_ = &o;
    menu_key_ = key;
    log_app.info("tray menu: {} rows", items.size());
    if (!menu_.open(
            o.strip.popup_parent(), cell, std::move(items), serial,
            [](int id, void* user) { static_cast<panel_app*>(user)->menu_activate(id, user); },
            [](void* user) { static_cast<panel_app*>(user)->menu_closed(user); },
            [](int id, void* user) {
                auto& a = *static_cast<panel_app*>(user);
                a.tray_.menu_about_to_show(a.menu_key_, id);
                a.tray_.menu_event(a.menu_key_, id, "opened");
            },
            this, "tray")) {
        o.strip.key_popup(false);
        menu_strip_ = nullptr;
        menu_key_ = 0;
        log_app.warn("the tray menu did not open");
        return;
    }
    tray_.set_menu_shown(key);
    tray_.menu_event(key, 0, "opened");
}

void lx::panel::panel_app::request_tray_activate(unsigned key, int x, int y, unsigned serial,
                                                 bool secondary, const char* app_id) {
    void* activation = client_.native_global(lx::wayland::global_kind::activation);
    lx::wayland::seat* seat = client_.default_seat();
    if (!activation || !seat) {
        // No activation: at once, without a token (the item's ProvideXdgActivationToken
        // is simply absent).
        tray_.activate(key, x, y, nullptr, secondary);
        return;
    }
    pending_invoke* slot = nullptr;
    for (pending_invoke& t : invokes_)
        if (!t.token) {
            slot = &t;
            break;
        }
    if (!slot) {
        // Four in flight is beyond any click path: go on without a token (§3.5's
        // overflow discipline — reject, and the action still runs).
        log_app.warn("no pending-invoke slot; activating without an activation token");
        tray_.activate(key, x, y, nullptr, secondary);
        return;
    }
    auto* tok = xdg_activation_v1_get_activation_token(static_cast<xdg_activation_v1*>(activation));
    xdg_activation_token_v1_add_listener(tok, &k_invoke_token_listener, this);
    if (serial)
        xdg_activation_token_v1_set_serial(tok, serial, static_cast<wl_seat*>(seat->native()));
    if (app_id && app_id[0])
        xdg_activation_token_v1_set_app_id(tok, app_id);
    xdg_activation_token_v1_commit(tok);
    *slot = {};
    slot->token = tok;
    slot->deadline_ns = now_realtime_ns() + k_invoke_token_timeout_ns;
    slot->tray_key = key;
    slot->x = x;
    slot->y = y;
    slot->secondary = secondary;
}

void lx::panel::panel_app::finish_tray_activate(pending_invoke& t, const char* token) {
    if (t.token) {
        xdg_activation_token_v1_destroy(static_cast<xdg_activation_token_v1*>(t.token));
        t.token = nullptr;
    }
    tray_.activate(t.tray_key, t.x, t.y, token ? token : "", t.secondary);
    t.deadline_ns = 0;
    t.tray_key = 0;
    t.x = 0;
    t.y = 0;
    t.secondary = false;
}

void lx::panel::panel_app::show_tooltip() {
    const tray_item* it = tray_.find(tooltip_key_);
    output_record* o = tooltip_strip_;
    if (!it || !o || !o->strip_created || !o->strip.popup_parent().valid() || menu_.is_open())
        return;
    const std::string& title = !it->tooltip_title.empty() ? it->tooltip_title
                               : !it->title.empty()       ? it->title
                                                          : it->id;
    if (tooltip_.open(o->strip.popup_parent(), tooltip_cell_, title, it->tooltip_text)) {
        if (log_app.enabled(lx::trace::level::debug))
            log_app.debug("tray: tooltip \"{}\"", title);
    }
}

void lx::panel::panel_app::arm_tooltip(long long delay_ns) {
    if (tooltip_fd_ < 0)
        return;
    itimerspec its{};
    if (delay_ns > 0) {
        its.it_value.tv_sec = static_cast<long>(delay_ns / 1'000'000'000ll);
        its.it_value.tv_nsec = static_cast<long>(delay_ns % 1'000'000'000ll);
    }
    // A refused call is the helper's to log; nothing follows an arm here.
    (void)arm_fd_timer(tooltip_fd_, its, "tooltip");
}

void lx::panel::panel_app::close_tooltip() {
    tooltip_key_ = 0;
    tooltip_strip_ = nullptr;
    tooltip_.close();
    arm_tooltip(0);
}

void lx::panel::panel_app::on_action(strip_action action, int arg, void* user) {
    auto& rec = *static_cast<output_record*>(user);
    panel_app& a = *rec.app;
    switch (action) {
    case strip_action::apps:
        // The launcher is the shell's (§5.3); without the link there is nothing to ask.
        if (!a.get_link().toggle_launcher())
            log_app.warn("the launcher did not toggle (no shell link)");
        break;
    case strip_action::task: {
        if (arg < 0)
            break;
        // Activate: the wlr path raises, unminimizes and switches workspace (§2.1's first
        // property). Raise, then activate: the compositor's activate raises too; the panel
        // says both so its intent stays explicit.
        lx::wayland::seat* seat = a.client_.default_seat();
        a.toplevels_.activate(static_cast<unsigned>(arg), seat ? seat->native() : nullptr);
        break;
    }
    case strip_action::workspace:
        a.workspaces_.activate(arg);
        break;
    case strip_action::workspace_scroll:
        scroll_workspaces(arg, user);
        break;
    case strip_action::logout:
        a.request_logout();
        break;
    }
}

lx::result<void> lx::panel::panel_app::connect_to_display(const char* socket_name) {
    // The globals this client binds itself: the toplevels' pair and the ext-workspace
    // manager (the display's own kinds were bound by connect). The handler set before
    // the connect hears its globals as they are announced — connect's two roundtrips
    // dispatch them; registered afterwards, the toplevel globals' on_global never runs
    // and neither bind ever happens (lx.shell.cppm sets its handler before the connect
    // for the same reason).
    client_.set_global_handler(this);
    return client_.connect({.name = socket_name});
}

void lx::panel::panel_app::on_clock_tick() {
    ++clock_rev_;
    calendar_.update_time(time(nullptr));
    for (auto& o : outputs_)
        if (o.strip_created)
            o.strip.clock_changed();
    tick_pending_ = true;
}

void lx::panel::panel_app::arm_clock_timer() {
    if (clock_fd_ < 0)
        return;
    const long long now = now_realtime_ns();
    const long long boundary = clock_next_boundary(now, clock_settings_.show_seconds);
    const long long delta = boundary > now ? boundary - now : 0;
    itimerspec its{};
    its.it_value.tv_sec = static_cast<long>(delta / 1'000'000'000ll);
    its.it_value.tv_nsec = static_cast<long>(delta % 1'000'000'000ll);
    its.it_interval.tv_sec = clock_settings_.show_seconds ? 1 : 60;
    (void)arm_fd_timer(clock_fd_, its, "clock");
}

int lx::panel::panel_app::run(panel_config config) {
    // This loop runs on the process's one UI thread: the main thread, marked as such as in
    // lx.app and the shell (lx.wayland.client asserts the dispatching affinity at its
    // entry points).
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    // The strips' faces from the last run's fontconfig answers: the first paint does not
    // wait for fontconfig to start.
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
    clock_fd_ = timerfd_create(CLOCK_REALTIME, TFD_CLOEXEC | TFD_NONBLOCK);
    if (clock_fd_ < 0) {
        const int saved = errno;
        ::close(sfd);
        log_app.error("cannot create the realtime clock timerfd: errno={}", saved);
        return 1;
    }
    arm_clock_timer();
    // The tray tooltip's delay (armed on hover, disarmed on leave/click/open menus).
    tooltip_fd_ = timerfd_create(CLOCK_REALTIME, TFD_CLOEXEC | TFD_NONBLOCK);
    if (tooltip_fd_ < 0) {
        const int saved = errno;
        ::close(sfd);
        log_app.error("cannot create the tooltip timerfd: errno={}", saved);
        return 1;
    }
    calendar_.init(ui_host_);
    // One connect path, shared with the startup wire pin: connect_to_display registers
    // the global handler before the connect (the ordering's why lives on the member).
    if (auto connected = connect_to_display(config.display); !connected) {
        ::close(sfd);
        log_app.error(connected.get_error());
        return fail("cannot connect to the Wayland display");
    }
    // [panel] enable = false already arrived in the bind's config push: skip starting
    // the GPU/UI host and creating any strip; drain the already-queued clean exit (0).
    if (!panel_enabled_) {
        const int code = loop_.run();
        ::close(sfd);
        teardown();
        return code;
    }
    // The UI host context on the same connection: the strip is an lx.ui tree on a layer
    // surface (ADR-010 Phase 5 P5-6). The theme loads at start and reloads when it changes.
    lx::ui::host::context_options ho{};
    ho.watch_theme = 1;
    ho.async_icons = true;
    if (auto started = ui_host_.start(client_, loop_, ho); !started) {
        ::close(sfd);
        log_app.error(started.get_error());
        return fail("lx.ui.host context failed to start");
    }
    // The history menu's levels are lx.ui trees on the same context, popup_role surfaces
    // of the strips' layer roles (§3.4), as the calendar is. Icons: the panel's theme.
    menu_.init(
        {.ui = &ui_host_},
        [](const char* name, int px, void* user) {
            return static_cast<panel_app*>(user)->icons_.lookup(name ? name : "", px);
        },
        this);
    // The tray tooltip (§5.1) joins the same context — without the init its open is a
    // silent no (g_.ui null), the shell's start_desktop_services shape.
    tooltip_.init({.ui = &ui_host_});
    // The loop: the connection, the strips' tick (before the frame sources the strips
    // create), the signals, the clock's wall boundary, the user bus.
    lx::wayland::display_source wayland{client_, loop_, lx::runtime::task{[this] {
                                            if (session_ending_) {
                                                log_app.info("the session is over");
                                                loop_.quit(0);
                                                return;
                                            }
                                            log_app.warn("the Wayland connection is gone; exiting");
                                            loop_.quit(1);
                                        }}};
    wayland.attach();
    tick_source tick{*this};
    loop_.add_source(&tick);
    lx::runtime::fd_source signals{sfd, [this, sfd] {
                                       signalfd_siginfo si{};
                                       while (::read(sfd, &si, sizeof(si)) ==
                                              static_cast<ssize_t>(sizeof(si)))
                                           log_app.info("signal {}: exiting", si.ssi_signo);
                                       loop_.quit(0);
                                   }};
    loop_.add_source(&signals);
    clock_source clock_tick{*this, clock_fd_};
    loop_.add_source(&clock_tick);
    tooltip_source tooltip_tick{*this, tooltip_fd_};
    loop_.add_source(&tooltip_tick);
    bus_source bus_tick{*this, bus_};
    // Not added here: the bus opens after the first strip drew (N1 as amended), and the
    // loop arms poll_fd() once at add_source — open_session_bus adds the source when the
    // fd exists.
    bus_tick_ = &bus_tick;
    // The strips for the outputs that were already up: their first wl_output.done landed
    // inside connect's roundtrips, when on_output_added still had no surface host to
    // create on (create_strip skipped them). Idempotent per output; a later output takes
    // the on_output_added path as before. Registered last of all — each create_strip adds
    // its surface's frame source to the loop, and the loop dispatches sources in
    // registration order (the display's dispatch first, then the tick, then the frames).
    for (unsigned slot = 0; slot < client_.output_capacity(); ++slot)
        if (client_.output_at(slot))
            create_strip(slot);
    // Run until a signal, the session's end, a disabled config, or a closed strip ends it.
    const int code = loop_.run();
    if (bus_open_ && bus_tick_) {
        loop_.remove_source(bus_tick_);
        bus_tick_ = nullptr;
    }
    loop_.remove_source(&tooltip_tick);
    loop_.remove_source(&clock_tick);
    loop_.remove_source(&signals);
    loop_.remove_source(&tick);
    ::close(sfd);
    teardown();
    return code;
}
