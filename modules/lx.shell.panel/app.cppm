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
    friend struct globals;
    friend struct invoke_seam;
    friend struct tick_source;
    friend struct clock_source;
    friend struct bus_source;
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
    struct pending_invoke {
        void* token = nullptr; // xdg_activation_token_v1*
        long long deadline_ns = 0;
        unsigned note_id = 0;
        char key[32]{};
    };
    static constexpr unsigned k_max_pending_invokes = 4;
    /// The shell's own token bound (lx.shell.cppm's k_token_timeout_ns).
    static constexpr long long k_invoke_token_timeout_ns = 100'000'000LL;
    void request_history_invoke(unsigned note_id, const char* key, unsigned serial);
    /// The token arrived (or its deadline passed): Invoke with it ("" none — the shell
    /// then sends no ActivationToken, only ActionInvoked).
    void finish_history_invoke(pending_invoke& t, const char* token);
    [[nodiscard]] bool invokes_pending() const;
    void expire_invokes();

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
    calendar_popup calendar_{};
    lx::shell::menu_popup menu_{};
    /// The strip whose layer role hosts the open history menu (null: none open).
    output_record* menu_strip_ = nullptr;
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
    /// The clock text revision (bumped at each boundary and live reload).
    unsigned clock_rev_ = 0;
    /// The registry names of the two globals the toplevels bind (0: not seen yet).
    std::uint32_t zlm_name_ = 0;
    std::uint32_t zlm_version_ = 0;
    std::uint32_t wlr_name_ = 0;
    std::uint32_t wlr_version_ = 0;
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
    /// True when any strip/table/workspace/calendar/menu/invoke work awaits after_tick().
    [[nodiscard]] bool needs_tick() {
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

/// The config-read seam (tests/test_panel_shell_link.cpp): read_config_fd lives in this
/// file's anonymous namespace, so the pin drives it through this struct — the
/// production reader, not a copy.
struct config_reader final {
    /// read_config_fd's verdict: 0, or the failing errno.
    [[nodiscard]] static int read(int fd, std::string& out, std::size_t size);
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
    [[nodiscard]] static bool gate_pending(panel_app& app) {
        return app.invokes_pending();
    }
    /// The app's own link (the Invoke a branch produced is read on the wire).
    static lx::panel::shell_link& link(panel_app& app) { return app.link_; }
};

/// The strips' tick source: after the display's dispatch (registration order: the loop
/// dispatches sources in order), before the surface frame sources added later — the
/// relayout and repaint requests of one iteration land, then the frames draw them.
struct tick_source final : public lx::runtime::event_source {
    explicit tick_source(panel_app& a) : app{a} {}
    bool prepare(lx::runtime::clock_time& timeout) override {
        const bool due = app.needs_tick();
        timeout = due ? 0 : -1;
        return due;
    }
    bool check() override { return app.needs_tick(); }
    bool dispatch() override {
        app.tick_pending_ = false;
        app.after_tick();
        return true;
    }
    panel_app& app;
};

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

/// The user bus (its fd is one more entry of the poll set; an idle desktop leaves it
/// asleep). The shell link's signals run inside `process()`.
struct bus_source final : public lx::runtime::event_source {
    explicit bus_source(panel_app& a, lx::shell::user_bus& b) : app{a}, bus{b} {}
    bool prepare(lx::runtime::clock_time& timeout) override {
        if (!bus.is_open()) {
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
        return ready_ || (bus.is_open() && bus.timeout_ms() == 0);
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

} // namespace lx::panel

// ── the process proper ───────────────────────────────────────────────────────

namespace {

/// Reads `size` bytes of `fd` (the compositor's sealed memfd) into `out`. 0 on success,
/// the failing errno (EIO on hitting EOF short) otherwise — the warn names it. The read
/// is by offset (::pread, as lx.shell's bridge.cppm reads the same kind of fd): the
/// compositor's build_config_report writes the memfd with a ::write loop, which leaves
/// the open file description's offset at EOF, and the received fd shares that
/// description — an offset-ful ::read would start there and return 0 bytes (the seat
/// probe's synthetic EIO=5 on every non-empty config). A closed fd would fail with
/// EBADF=9 instead.
[[nodiscard]] int read_config_fd(int fd, std::string& out, std::size_t size) {
    out.clear();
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

constexpr lx::trace::category log_wire{"panel.wire"};

/// wl_pointer's middle button — the bell's do-not-disturb gesture (the strip's codes).
constexpr unsigned k_bell_dnd_button = 0x112;

/// The history invoke's activation token (§3.4): one listener, the panel's tokens only.
const xdg_activation_token_v1_listener k_invoke_token_listener = {
    lx::panel::panel_app::events::invoke_token_done,
};

} // namespace

int lx::panel::config_reader::read(int fd, std::string& out, std::size_t size) {
    return read_config_fd(fd, out, size);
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
    ui_host_.stop();
    if (clock_fd_ >= 0) {
        ::close(clock_fd_);
        clock_fd_ = -1;
    }
    client_.disconnect();
}

const char* lx::panel::panel_app::connector_of(unsigned output_slot) const {
    const lx::wayland::output* o = client_.output_at(output_slot);
    return o && o->info().name[0] ? o->info().name : "";
}

void lx::panel::panel_app::create_strip(unsigned output_slot) {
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
    src.clock_popup = &panel_app::clock_popup;
    src.bell_click = &panel_app::bell_clicked;
    src.pointer_entered = &panel_app::pointer_entered;
    src.request_tick = &panel_app::request_tick;
    if (auto made =
            o.strip.create(ui_host_, items_, want_, src, &panel_app::on_action, &o, output_slot);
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
    // [panel]: the item keys, live (§4.2). The capture indicator and the notice are not
    // user items. The bell landed with phase 3 (its [panel].bell key was always in the
    // schema); the tray's item comes with its own move (§5.1) and stays off until then.
    strip_items want{};
    want.apps = c.panel.apps;
    want.workspaces = c.panel.workspaces;
    want.tasks = c.panel.tasks;
    want.clock = c.panel.clock;
    want.logout = c.panel.logout;
    want.tray = false;
    want.bell = c.panel.bell;
    want_ = want;
    for (auto& o : outputs_)
        if (o.strip_created)
            o.strip.set_items(want);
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
    expire_invokes();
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
                        nullptr, this))
        log_app.warn("the calendar popup did not open");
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
                log_app.debug("history invoke: no activation token within 100 ms: going on "
                              "without one");
            finish_history_invoke(t, nullptr);
        }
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
    timerfd_settime(clock_fd_, 0, &its, nullptr);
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
    calendar_.init(ui_host_);
    // One connect path, shared with the startup wire pin: connect_to_display registers
    // the global handler before the connect (the ordering's why lives on the member).
    if (auto connected = connect_to_display(config.display); !connected) {
        ::close(sfd);
        log_app.error(connected.get_error());
        return fail("cannot connect to the Wayland display");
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
    // Run until a signal, the session's end, or a closed strip ends it.
    const int code = loop_.run();
    ::close(sfd);
    teardown();
    return code;
}
