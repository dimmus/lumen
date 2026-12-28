// ADR-014 phase 2, M2: the standalone lumen-panel strip never repaints on hover —
// strip_cell_node::on_interaction_changed (modules/lx.shell.panel/items.cppm:628) never runs
// on pointer-MOTION transitions — while clicks work and the in-shell strip redraws 240/240
// under the identical protocol. The live wire (evidence/2026-12-04-panel-p2-m-gates/
// optin-r1/panel-wire-10.readable — grep counts 239/240 motion→frame pairs) is clean: the
// enter produced its commit, wl_buffer releases flowed — and after the first motion not one
// commit or new wl_surface.frame request appears. The wire cannot say whether run_frame's
// early return (modules/lx.ui.host/surface_impl.cc:656) ran either: a flush without a hover
// change is wire-silent. So this repro drives the whole chain in-process — the test_ui_host
// pattern (the compositor in this process on a private socket, the client in a forked child
// that closes every inherited descriptor but stdio and its command socketpair, the parent
// injecting pointer motion) — and counts every link:
//
//   L1  input_router::on_pointer reached        stats().motions (input.cppm:49)
//   L2  the frame loop ran the pending motion   stats().hit_tests (flush → pointer_move,
//       (frame_source → frame_due → run_frame)  input.cppm:467-475; frame_due at surface_impl.cc:625)
//   L4  set_hovered reached the cell node       the cell's on_interaction_changed count +
//                                               root().pointer().hovered() (interact.cppm:498)
//   L5  cell_notify → pointer_motion → dirty    the notify mirror's counters (items.cppm:1242)
//   L6  the engine repainted (damage → frame)   stats().frames (draw committed, surface_impl.cc:833)
//   L7  the commit landed                       stats().commits
//
// At a stalled link the phase probes the surface's state (frame_due, wl frame_pending,
// motion_pending, wants_frame) and NAMES the break: the loop dispatch pass, the frame
// callback throttle, a starved swapchain (waiting_release_), a failed draw (broken_), the
// engine's hover resolve, or the commit layer. Two counterfactuals follow on the same
// surface: the identical alternation with the test harness's 1 ms poll timer (test_ui_host's
// run_until shape — forcing frequent check-all passes), and a direct surface::run_frame()
// kick (the panel itself calls it from after_dispatch, items.cppm:2169-2171). Forcing the
// suspected link and seeing the hover commit appear (or not) pins the layer.
//
// The strip is the panel's cell design mirrored, not the panel module: the cell node is
// items.cppm:605-642 (a control_node carrying notify/event callbacks, on_interaction_changed
// forwards to notify) verbatim plus counters, the notify → pointer_motion state machine is
// items.cppm:1242-1252 and items.cpp:556-567 (the task-cell half; hover moved to the
// engine), the tick/repaint mirror is items.cppm:1939-1959 and :2117-2202, and the
// surface/role setup is items.cppm:1575-1586
// (layer top, anchored top/left/right, 32 px, exclusive zone 32, namespace suffixed). The
// engine chain under test — input_router, frame_source, ui_root, pointer_state,
// control_node — is production code unmodified. The two task cells sit at fixed boxes
// (40..140 and 200..300 of a 1280×32 strip, mirroring the live session's hover endpoints
// 240/464 in surface-local coordinates); the parent injects alternating motions between
// their centers. The labels the real cells draw are not on this chain and are omitted.
// The tier is cpu (the in-process compositor is CPU-present; the chain under test is
// tier-independent — the swapchain starvation probe works on the cpu swapchain too).
//
// A second, MANUAL mode — `test_panel_hover_repro --vulkan` — runs the identical scenario
// with the client tier forced to vulkan (the production panel's tier). It is not a ctest:
// the in-process compositor does not advertise wp_linux_drm_syncobj_manager_v1 (the
// production compositor does — the live wire carries syncobj release points), so the
// mode refines the diagnosis (does the chain hold on vulkan buffers without explicit
// sync?) rather than reproducing the live state exactly. Its rows print PROBE and never
// gate: the probe's verdict is read from its output.
#include "render_node.hpp"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

import std;
import lx.foundation;
import lx.gfx;
import lx.runtime;
import lx.scheduler;
import lx.input;
import lx.layout;
import lx.compositor;
import lx.ui;
import lx.ui.host;
import lx.wayland.client;

namespace {

namespace host = lx::ui::host;

const char* const k_socket = "lumen-test-panel-hover";

[[nodiscard]] double now_ms() {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

/// The forked client keeps only stdio and its command socketpair: every other inherited
/// descriptor (the compositor's listen socket, its pipes) closes in the CHILD's table only
/// — the parent's descriptions stay open through the parent's own fds.
void sanitize_client_fds(int keep) {
    DIR* const d = ::opendir("/proc/self/fd");
    if (!d)
        return;
    int extras[512];
    unsigned n = 0;
    while (const dirent* e = ::readdir(d)) {
        const int fd = ::atoi(e->d_name);
        if (fd > 2 && fd != keep && n < std::size(extras))
            extras[n++] = fd;
    }
    ::closedir(d);
    for (unsigned i = 0; i < n; ++i)
        (void)::close(extras[i]);
}

// ═════════════════════════════════════════════════════════════════════════════════════
// The parent: the compositor and the command server (the test_ui_host pattern)
// ═══════════════════ forks/exec notes: none — plain fork ═════════════════════════════

lx::compositor::compositor* g_comp = nullptr;
std::mutex* g_lock = nullptr;
unsigned long long g_frame = 0;

void tick() {
    std::lock_guard<std::mutex> hold(*g_lock);
    lx::scheduler::frame_tick t{};
    t.timestamp_ns = static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                std::chrono::steady_clock::now().time_since_epoch())
                                                .count());
    t.delta_seconds = 1.0 / 60.0;
    t.frame_index = static_cast<unsigned>(++g_frame);
    g_comp->tick_ui(t);
    g_comp->wayland().flush();
    (void)g_comp->render_and_wait();
    g_comp->run_posted_ui_tasks();
    g_comp->wayland().flush();
}

/// One command from the child, under the compositor lock; the reply.
std::string serve(const std::string& line) {
    std::istringstream in{line};
    std::string cmd;
    in >> cmd;
    std::lock_guard<std::mutex> hold(*g_lock);
    std::string reply = "ok";
    if (cmd == "move") {
        double x = 0, y = 0;
        in >> x >> y;
        lx::input::pointer_motion_event m{};
        m.x = x;
        m.y = y;
        g_comp->inject_pointer_motion(m);
    } else if (cmd == "button") {
        int p = 0;
        in >> p;
        lx::input::pointer_button_event b{};
        b.which = lx::input::button::left;
        b.evdev_code = 0x110;
        b.pressed = p != 0;
        g_comp->inject_pointer_button(b);
    } else {
        reply = "fail unknown command";
    }
    g_comp->wayland().flush();
    return reply;
}

int client_main(int fd, lx::gfx::client_tier want); // the fork child's body, defined below

/// Runs the client child to its end: ticks the compositor at 60 Hz, serves its commands.
int run_child(lx::gfx::client_tier want) {
    int sv[2] = {-1, -1};
    if (::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0) {
        std::printf("  FAIL  socketpair\n");
        return 1;
    }
    std::fflush(stdout);
    // fork-without-exec (the security hook blocks execv here): only the calling thread
    // survives, so a pump thread holding an allocator lock at this instant could leave
    // the child deadlocked on its first allocation — a theoretical flake inherent to the
    // exec-less shape. Mitigated here: stdio flushed before the fork, the child closes
    // every descriptor but stdio + its command socket, and it never touches the parent's
    // dispatch_lock. Revisit if a hang ever appears under load.
    const pid_t child = ::fork();
    if (child == 0) {
        ::close(sv[0]);
        sanitize_client_fds(sv[1]);
        const int code = client_main(sv[1], want);
        ::_exit(code);
    }
    ::close(sv[1]);
    int status = -1;
    double last_tick = 0.0;
    const double t0 = now_ms();
    char buf[512];
    for (;;) {
        const pid_t r = ::waitpid(child, &status, WNOHANG);
        if (r == child)
            break;
        if (now_ms() - t0 > 60'000.0) {
            std::printf("  FAIL  child timed out\n");
            ::kill(child, SIGKILL);
            (void)::waitpid(child, &status, 0);
            break;
        }
        pollfd pf{sv[0], POLLIN, 0};
        if (::poll(&pf, 1, 2) > 0 && (pf.revents & POLLIN)) {
            const ssize_t n = ::recv(sv[0], buf, sizeof(buf) - 1, 0);
            if (n > 0) {
                buf[n] = '\0';
                const std::string reply = serve(buf);
                (void)::send(sv[0], reply.data(), reply.size(), MSG_NOSIGNAL);
            }
        }
        if (now_ms() - last_tick >= 16.6) {
            last_tick = now_ms();
            tick();
        }
    }
    ::close(sv[0]);
    if (!WIFEXITED(status)) {
        std::printf("  FAIL  child died (status %#x)\n", status);
        return 1;
    }
    return WEXITSTATUS(status);
}

// ═════════════════════════════════════════════════════════════════════════════════════
// The child: the panel's cell design on an lx.ui.host surface, every link counted
// ═════════════════════════════════════════════════════════════════════════════════════

int g_failed = 0;
int g_ran = 0;
/// The --vulkan mode: rows report, they do not gate (see the header comment).
bool g_probe = false;
int g_probe_failed = 0;

void check(const char* name, bool ok, const std::string& detail) {
    ++g_ran;
    if (g_probe) {
        std::printf("  %s  %s — %s\n", ok ? "PROBE-OK" : "PROBE-DIVERGES", name, detail.c_str());
        std::fflush(stdout);
        if (!ok)
            ++g_probe_failed;
        return;
    }
    std::printf("  %s  %s — %s\n", ok ? "PASS" : "FAIL", name, detail.c_str());
    std::fflush(stdout);
    if (!ok)
        ++g_failed;
}

void skip(const char* name, const std::string& why) {
    ++g_ran;
    std::printf("  SKIP  %s — %s\n", name, why.c_str());
    std::fflush(stdout);
}

struct parent_link {
    int fd = -1;
    std::string call(const std::string& line) {
        (void)::send(fd, line.data(), line.size(), MSG_NOSIGNAL);
        char buf[512];
        const ssize_t n = ::recv(fd, buf, sizeof(buf) - 1, 0);
        if (n <= 0)
            return "fail";
        buf[n] = '\0';
        return buf;
    }
};

// ── the loop ──

lx::runtime::event_loop* g_loop = nullptr;

/// The test harness's shape (test_ui_host's run_until): a 1 ms poll timer keeps the loop
/// waking, so every source is re-checked ~1000×/s. Used for setup waits and the first
/// counterfactual — never for the phases under test.
template <typename F>
bool run_poll_until(F done, int timeout_ms) {
    if (done())
        return true;
    lx::runtime::event_loop& loop = *g_loop;
    bool met = false;
    lx::runtime::timer_source poll{1'000'000, lx::runtime::task{[&] {
                                       if (done()) {
                                           met = true;
                                           loop.quit(0);
                                       }
                                   }}};
    lx::runtime::timer_source limit{0, lx::runtime::task{[&] { loop.quit(0); }}, false};
    limit.schedule_at(loop.now() + static_cast<long long>(timeout_ms) * 1'000'000);
    loop.add_source(&poll);
    loop.add_source(&limit);
    (void)loop.run();
    loop.remove_source(&limit);
    loop.remove_source(&poll);
    return met || done();
}

/// The panel's shape: the loop runs with nothing but a far quit timer — it wakes only on
/// its real sources (the socket, the deadline timer, the surface frame sources). This is
/// the window under test: after the wake that dispatched the motion, the loop's check-all
/// pass (lx.runtime.cppm:492-496) is what must find the frame source due.
void run_pure_for(int ms) {
    lx::runtime::event_loop& loop = *g_loop;
    lx::runtime::timer_source quit{0, lx::runtime::task{[&loop] { loop.quit(0); }}, false};
    quit.schedule_at(loop.now() + static_cast<long long>(ms) * 1'000'000);
    loop.add_source(&quit);
    (void)loop.run();
    loop.remove_source(&quit);
}

/// The poll window with the run_frame kick: after `kick_after_ms` the poll task forces
/// `surface.run_frame()` once (the panel's own call from after_dispatch, items.cppm:2171)
/// if the frame still looks due and no commit landed — the strongest counterfactual.
template <typename F>
bool run_poll_until_kick(F done, int timeout_ms, int kick_after_ms, host::surface* kick_surface,
                         bool* kicked) {
    lx::runtime::event_loop& loop = *g_loop;
    const double t0 = now_ms();
    lx::runtime::timer_source poll{1'000'000, lx::runtime::task{[&] {
                                       if (done()) {
                                           loop.quit(0);
                                           return;
                                       }
                                       if (kick_surface && !*kicked &&
                                           now_ms() - t0 >= static_cast<double>(kick_after_ms)) {
                                           *kicked = true;
                                           if (kick_surface->frame_due())
                                               kick_surface->run_frame();
                                       }
                                   }}};
    lx::runtime::timer_source limit{0, lx::runtime::task{[&] { loop.quit(0); }}, false};
    limit.schedule_at(loop.now() + static_cast<long long>(timeout_ms) * 1'000'000);
    loop.add_source(&poll);
    loop.add_source(&limit);
    (void)loop.run();
    loop.remove_source(&limit);
    loop.remove_source(&poll);
    return done();
}

// ── the strip mirror: the panel's cell node and state machine, counted ──
//
// Cell boxes of the 1280×32 strip (the live session's hover endpoints were 240 and 464
// surface-local; these boxes put two cells at like-separated centers 90 and 250).

struct cell_box_def {
    int x, y, w, h;
    double center_x, center_y;
    unsigned key;
};

constexpr cell_box_def k_cells[2]{{40, 4, 100, 24, 90.0, 16.0, 0xA100u},
                                  {200, 4, 100, 24, 250.0, 16.0, 0xA200u}};

[[nodiscard]] int cell_hit(double x, double y) {
    for (unsigned i = 0; i < 2; ++i)
        if (x >= static_cast<double>(k_cells[i].x) &&
            x < static_cast<double>(k_cells[i].x + k_cells[i].w) &&
            y >= static_cast<double>(k_cells[i].y) &&
            y < static_cast<double>(k_cells[i].y + k_cells[i].h))
            return static_cast<int>(i);
    return -1;
}

/// What each link produced, per cell and in total (the deltas between snapshots are the
/// evidence).
struct cell_probe {
    lx::ui::ui_node* node = nullptr;  ///< the live node (set at apply; reconcile reuses it)
    std::uint64_t interactions = 0;   ///< on_interaction_changed calls (L4)
    std::uint64_t hover_gains = 0;    ///< of those, with the hovered flag set
    std::uint64_t hover_losses = 0;   ///< of those, with it cleared
    std::uint64_t pointer_events = 0; ///< on_pointer calls (presses; not exercised here)
};

cell_probe g_cells[2];

/// The strip mirror's state machine (the items.cpp:485-567 half that concerns task cells).
struct strip_probe {
    int hovered = -1;                 ///< the strip's hovered_ (items.cpp:564-565)
    bool dirty = false;               ///< the strip's dirty_ (items.cppm:419)
    std::uint64_t notify_calls = 0;   ///< cell_notify reached (L5)
    std::uint64_t notify_guarded = 0; ///< the items.cppm:1244-1245 guard returned early
    std::uint64_t motion_calls = 0;   ///< the state machine's pointer_motion entered
    std::uint64_t leave_calls = 0;    ///< pointer_leave entered
    std::uint64_t repaints = 0;       ///< request_repaint calls (L5's output)
    std::uint64_t tick_runs = 0;      ///< after_dispatch did work
    std::uint64_t tick_frames = 0;    ///< frames run_frame ran from the tick (items.cppm:2171)
};

strip_probe g_strip_probe{};
host::surface* g_strip_surface = nullptr;
host::context* g_strip_ui = nullptr;

/// items.cppm:1242-1252 verbatim, counted. The guard is the (d) candidate: `!p.ui_ ||
/// !p.surface_.valid()` returning early would mute every notify.
void cell_notify_mirror(void*) {
    if (!g_strip_ui || !g_strip_surface || !g_strip_surface->valid()) {
        ++g_strip_probe.notify_guarded;
        return;
    }
    ++g_strip_probe.notify_calls;
    if (g_strip_surface->input().pointer_inside()) {
        const lx::point2i at = g_strip_surface->root().pointer().position();
        // pointer_motion (items.cpp:556-567, the task-cell half): the hit change is what
        // the real state machine makes dirty_.
        ++g_strip_probe.motion_calls;
        g_strip_probe.hovered = cell_hit(static_cast<double>(at.x), static_cast<double>(at.y));
    } else {
        ++g_strip_probe.leave_calls;
        g_strip_probe.hovered = -1;
    }
}

/// items.cppm:605-642 (the cell node) with counters. `control_node::on_interaction_changed`
/// first, then the notify — the real order (items.cppm:628-632).
struct probe_cell_props {
    lx::ui::control_props control{};
    unsigned tag = 0;
};

class probe_cell_node final : public lx::ui::control_node {
public:
    [[nodiscard]] static lx::ui::element_type_id static_type() {
        static const lx::ui::element_type_id id = lx::ui::next_element_type_id();
        return id;
    }
    [[nodiscard]] lx::ui::element_type_id type() const override { return static_type(); }
    [[nodiscard]] const char* type_name() const override { return "panel_cell_probe"; }

    bool apply(const probe_cell_props& p) {
        tag_ = p.tag;
        if (tag_ < 2)
            g_cells[tag_].node = this;
        return lx::ui::control_node::apply(p.control);
    }

    void on_interaction_changed() override {
        if (tag_ < 2) {
            auto& c = g_cells[tag_];
            ++c.interactions;
            // set_hovered flags the new node before its call and clears the old before
            // its call (interact.cppm:501-516), so the flag classifies gain vs loss.
            if (has_flag(lx::ui::node_flag::hovered))
                ++c.hover_gains;
            else
                ++c.hover_losses;
        }
        control_node::on_interaction_changed();
        cell_notify_mirror(this);
    }

    bool on_pointer(const lx::ui::pointer_event& e) override {
        if (tag_ < 2)
            ++g_cells[tag_].pointer_events;
        (void)e;
        return true;
    }

private:
    unsigned tag_ = 0;
};

/// The strip's describer (items.cppm:1961-2101 shape): the background root, the group, the
/// two cells. The cells carry strip_button's paint (items.cppm:703-721) on the mirror node.
[[nodiscard]] lx::ui::child strip_describe(lx::ui::build_context&) {
    using namespace lx::ui;
    if (!g_strip_ui)
        return nullptr;
    lx::ui::child cells[2];
    for (unsigned i = 0; i < 2; ++i) {
        const cell_box_def& d = k_cells[i];
        lx::ui::control_props c{};
        c.layout = lx::ui::style{}
                       .absolute()
                       .top(lx::layout::px(static_cast<float>(d.y)))
                       .left(lx::layout::px(static_cast<float>(d.x)))
                       .w(lx::layout::px(static_cast<float>(d.w)))
                       .h(lx::layout::px(static_cast<float>(d.h)));
        c.paint.rest = {lx::ui::paint(lx::ui::tok::none), lx::ui::k_transparent};
        c.paint.hover = {lx::ui::paint(lx::ui::tok::element_hover), lx::ui::k_transparent};
        c.paint.active = {lx::ui::paint(lx::ui::tok::element_active), lx::ui::k_transparent};
        for (lx::ui::radius& r : c.paint.corners)
            r = lx::ui::radius::sm;
        c.interactive = true;
        probe_cell_props p{};
        p.control = c;
        p.tag = i;
        cells[i] = lx::ui::describe<probe_cell_node, probe_cell_props>(p, d.key);
    }
    const lx::ui::child group_kids[2] = {cells[0], cells[1]};
    const lx::ui::child group =
        lx::ui::div(lx::ui::style{}.w(lx::layout::percent(100.f)).h(lx::layout::percent(100.f)),
                    {group_kids, 2u});
    const lx::ui::child root_kids[1] = {group};
    return lx::ui::div(lx::ui::style{}.size_full().bg(lx::ui::tok::panel_background),
                       {root_kids, 1u});
}

// ── the counters and the phase runner ──

/// One snapshot of every link (all reads are public surface API).
struct link_snapshot {
    std::uint64_t motions = 0;
    std::uint64_t hit_tests = 0;
    std::uint64_t frames = 0;
    std::uint64_t commits = 0;
    std::uint64_t frame_requests = 0;
    std::uint64_t frame_callbacks = 0;
    std::uint64_t no_image = 0;
    std::uint64_t failures = 0;
    std::uint64_t empty_ticks = 0;
    std::uint64_t interactions = 0;
    std::uint64_t notify_calls = 0;
    std::uint64_t repaints = 0;
    int strip_hover = -1;
    int engine_hover = -1; ///< the hovered node's cell, -1 none
    lx::point2i pointer{};
    // the stall probe (state at snapshot time):
    bool frame_due = false;
    bool frame_pending = false;
    bool motion_pending = false;
    bool wants_frame = false;
    bool pointer_inside = false;
};

[[nodiscard]] link_snapshot snapshot(host::surface& s) {
    link_snapshot o{};
    const host::input_stats st = s.input().stats();
    o.motions = st.motions;
    o.hit_tests = st.hit_tests;
    const host::surface_stats ss = s.stats();
    o.frames = ss.frames;
    o.commits = ss.commits;
    o.frame_requests = ss.frame_requests;
    o.frame_callbacks = ss.frame_callbacks;
    o.no_image = ss.no_image;
    o.failures = ss.failures;
    o.empty_ticks = ss.empty_ticks;
    for (const cell_probe& c : g_cells)
        o.interactions += c.interactions;
    o.notify_calls = g_strip_probe.notify_calls;
    o.repaints = g_strip_probe.repaints;
    o.strip_hover = g_strip_probe.hovered;
    const lx::ui::ui_node* h = s.root().pointer().hovered();
    o.engine_hover = h && h == g_cells[0].node ? 0 : h == g_cells[1].node ? 1 : -1;
    o.pointer = s.root().pointer().position();
    o.frame_due = s.frame_due();
    o.frame_pending = s.wl().frame_pending();
    o.motion_pending = s.input().motion_pending();
    o.wants_frame = s.root().wants_frame();
    o.pointer_inside = s.input().pointer_inside();
    return o;
}

[[nodiscard]] std::string deltas(const link_snapshot& a, const link_snapshot& b) {
    return std::format(
        "Δmotions={} Δhit={} Δinter={} strip_hover {}→{} engine_hover {}→{} Δnotify={} "
        "Δframes={} Δcommits={} Δreq={} Δcb={}",
        b.motions - a.motions, b.hit_tests - a.hit_tests, b.interactions - a.interactions,
        a.strip_hover, b.strip_hover, a.engine_hover, b.engine_hover,
        b.notify_calls - a.notify_calls, b.frames - a.frames, b.commits - a.commits,
        b.frame_requests - a.frame_requests, b.frame_callbacks - a.frame_callbacks);
}

/// The first broken link, from the deltas and the stall probe — named the way the task
/// names the chain (router → node hover → on_interaction_changed → cell_notify → commit).
/// Null when the whole chain ran.
[[nodiscard]] const char* break_of(const link_snapshot& pre, const link_snapshot& post,
                                   std::string& why) {
    if (post.motions == pre.motions) {
        why = "the motion frame never reached the surface's router";
        return "L1 input_router::on_pointer (surface router)";
    }
    if (post.hit_tests == pre.hit_tests) {
        if (post.frame_due) {
            why = "frame_due() true at the stall yet hit_tests frozen: the frame source was "
                  "never dispatched (or never re-checked) after the motion's socket wake";
            return "L2 host frame loop (surface::frame_due → frame_source dispatch)";
        }
        if (post.frame_pending) {
            why = "a wl_surface.frame callback was still outstanding for the whole window: "
                  "frame_due() false at surface_impl.cc:644-645, the motion held in "
                  "motion_pending until a done that never came";
            return "L2b host frame throttle (wl frame callback outstanding)";
        }
        if (post.no_image > pre.no_image) {
            why = "the frame ran but every swapchain image was with the compositor: "
                  "waiting_release_ set (surface_impl.cc:699-703) blocks frame_due()";
            return "L2c host swapchain release (waiting_release_ starved)";
        }
        if (post.failures > pre.failures) {
            why = "a draw failed (broken_ set): frame_due() false at surface_impl.cc:626";
            return "L2d host draw failure (broken_)";
        }
        why = std::format("frame_due() false with motion_pending={} at the stall",
                          post.motion_pending);
        return "L2 host frame loop (frame_due false, cause unnamed)";
    }
    if (post.interactions == pre.interactions) {
        why = std::format("pointer_move ran (hit {}) but no cell saw on_interaction_changed "
                          "and the engine hover stayed {} — the resolve found nothing new",
                          post.hit_tests - pre.hit_tests, post.engine_hover);
        return "L4 engine node hover (pointer_state::set_hovered resolve)";
    }
    if (post.frames == pre.frames) {
        if (post.strip_hover != pre.strip_hover || post.notify_calls > pre.notify_calls) {
            why = "the cell notify ran and the strip went dirty, but no frame drew: the "
                  "damage never became a frame (wants_frame or the frame loop again)";
        } else {
            why = "on_interaction_changed fired but no frame drew";
        }
        return "L6 engine damage → frame (wants_frame → draw)";
    }
    if (post.commits == pre.commits) {
        why = "frames drew but the commit never landed";
        return "L7 host commit";
    }
    return nullptr;
}

// ── the strip's tick mirror (panel_app's tick_source shape; items.cppm:2117-2202) ──

bool g_tick_pending = false;

struct tick_source_probe final : lx::runtime::event_source {
    bool prepare(lx::runtime::clock_time& timeout) override {
        timeout = g_tick_pending ? 0 : -1;
        return g_tick_pending;
    }
    bool check() override { return g_tick_pending; }
    bool dispatch() override {
        g_tick_pending = false;
        // after_dispatch's work when dirty (items.cppm:2154-2159): relayout (the mirror has
        // no layout to redo), then request_repaint (items.cppm:1939-1959).
        if (g_strip_probe.dirty) {
            ++g_strip_probe.tick_runs;
            g_strip_probe.dirty = false;
            ++g_strip_probe.repaints;
            if (g_strip_surface && g_strip_surface->valid()) {
                g_strip_surface->root().set_describer(&strip_describe);
                g_strip_surface->root().add_repaint({0, 0, 1280, 32});
            }
        }
        // The strip draws from the tick too when the frame is due (items.cppm:2169-2171).
        if (g_strip_surface && g_strip_surface->valid() && g_strip_surface->frame_due()) {
            ++g_strip_probe.tick_frames;
            g_strip_surface->run_frame();
        }
        return true;
    }
};

int client_main(int fd, const lx::gfx::client_tier want) {
    ::unsetenv("LUMEN_UI_BACKEND");
    parent_link parent{fd};
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);

    lx::runtime::event_loop loop{};
    g_loop = &loop;
    lx::wayland::display d{};
    if (auto c = d.connect({.name = k_socket}); !c) {
        check("connect", false, lx::format_error(c.get_error()));
        return g_failed;
    }
    lx::wayland::display_source source{d, loop, lx::runtime::task{[&] { loop.quit(1); }}};
    source.attach();
    host::context ctx{};
    host::context_options co{};
    co.backend = want;
    co.theme = "one-dark";
    co.watch_theme = 0;
    co.async_icons = false;
    // The headless compositor names no main device; pin the test's node (as test_ui_host).
    if (const int node = lumen_test::open_render_node(); node >= 0) {
        struct stat st{};
        if (::fstat(node, &st) == 0)
            co.device_override = static_cast<std::uint64_t>(st.st_rdev);
        ::close(node);
    }
    if (auto s = ctx.start(d, loop, co); !s) {
        if (g_probe)
            skip("vulkan context starts", lx::format_error(s.get_error()));
        else
            check("context starts", false, lx::format_error(s.get_error()));
        return g_failed;
    }
    g_strip_ui = &ctx;

    // The tick source registers BEFORE the surface (panel_app::run's order: the tick
    // dispatches before the frame sources in one pass).
    tick_source_probe tick{};
    loop.add_source(&tick);

    // The strip mirror: the panel's surface/role setup (items.cppm:1575-1586).
    host::surface strip{};
    host::layer_role strip_role{};
    host::surface_options so{};
    so.describe = &strip_describe;
    so.size = {0, 32};
    so.opaque = true;
    so.frame_records = false;
    host::layer_role_options lo{};
    lo.layer.level = lx::wayland::layer::top;
    lo.layer.name_space = "lumen-panel-hover";
    lo.size = {0, 32};
    lo.anchor = lx::wayland::anchor_top | lx::wayland::anchor_left | lx::wayland::anchor_right;
    lo.exclusive_zone = 32;
    bool made =
        strip.create(ctx, so).ok() && strip_role.create(strip, lo).ok() && strip.show().ok();
    g_strip_surface = &strip;
    made = made && run_poll_until([&] { return strip.timeline().first_presented_ns != 0; }, 5000);
    check("setup: the strip mapped and presented (layer top, 1280×32, zone 32)",
          made && strip.logical_size().width == 1280 && strip.logical_size().height == 32,
          std::format("made {} size {}×{} tier {}", made, strip.logical_size().width,
                      strip.logical_size().height, lx::gfx::client_tier_name(strip.tier())));
    if (!made || d.failed())
        return g_failed;

    // The cells' nodes exist after the first tick's describe.
    run_poll_until([&] { return g_cells[0].node && g_cells[1].node; }, 2000);
    check("setup: both cell nodes built and registered",
          g_cells[0].node && g_cells[1].node && g_cells[0].node != g_cells[1].node,
          std::format("A {} B {}", static_cast<const void*>(g_cells[0].node),
                      static_cast<const void*>(g_cells[1].node)));

    // One motion phase: pre-snapshot, inject, the panel-faithful pure window, post.
    const auto motion_phase = [&](const char* name, double x, double y, int want_cell) {
        const link_snapshot pre = snapshot(strip);
        (void)parent.call(std::format("move {} {}", x, y));
        run_pure_for(600);
        const link_snapshot post = snapshot(strip);
        std::string why;
        const char* broken = break_of(pre, post, why);
        const bool chain =
            broken == nullptr && post.strip_hover == want_cell && post.engine_hover == want_cell;
        std::string detail = deltas(pre, post) + " [" + (broken ? why : "chain complete") + "]";
        if (!chain && !broken && want_cell >= 0)
            detail += std::format(" [hover landed on {} not {}]", post.engine_hover, want_cell);
        check(name, chain, detail);
        return chain;
    };

    // Phase 0: park off the strip (the session's pointer approaches from the desktop).
    {
        (void)parent.call("move 5 400");
        run_pure_for(400);
        const link_snapshot post = snapshot(strip);
        check("setup: pointer parked off the strip", !post.pointer_inside,
              std::format("inside {} strip_hover {} engine_hover {}", post.pointer_inside,
                          post.strip_hover, post.engine_hover));
    }

    // The enter, then the alternating motions — the production sequence (the enter
    // produced its commit; the first motion after it produced nothing, panel-wire-10.log
    // :248-:265). Each phase is the panel-faithful pure window.
    const bool enter_ok = motion_phase("enter: move onto cell B — the chain runs to a commit",
                                       k_cells[1].center_x, k_cells[1].center_y, 1);
    bool any_motion_broke = false;
    any_motion_broke |= !motion_phase("motion B→A: hover moves to cell A, a commit lands",
                                      k_cells[0].center_x, k_cells[0].center_y, 0);
    any_motion_broke |= !motion_phase("motion A→B: hover moves to cell B, a commit lands",
                                      k_cells[1].center_x, k_cells[1].center_y, 1);
    any_motion_broke |=
        !motion_phase("motion B→A (2)", k_cells[0].center_x, k_cells[0].center_y, 0);
    any_motion_broke |=
        !motion_phase("motion A→B (2)", k_cells[1].center_x, k_cells[1].center_y, 1);
    any_motion_broke |=
        !motion_phase("motion B→A (3)", k_cells[0].center_x, k_cells[0].center_y, 0);

    if (!any_motion_broke) {
        // The chain works headlessly under the panel's loop shape. That is itself the
        // finding the task names: the break is not in the shared engine chain — the live
        // difference is compositor/environment side. The counterfactual rows still run to
        // prove the forcing layers are inert here.
        check("no headless repro: the full hover chain ran on every pure motion window", enter_ok,
              "the break the live wire shows is not in the router→frame→hover→"
              "notify→commit chain this repro drives");
    }

    // ── counterfactual 1: the same alternation with the harness poll timer (forcing the
    // loop's check-all pass to run ~1000×/s — the test_ui_host shape that has always
    // worked). If the pure windows stalled and these commit, the break is the dispatch
    // pass; if they stall identically, the poller is not the difference.
    {
        const link_snapshot pre = snapshot(strip);
        (void)parent.call(std::format("move {} {}", k_cells[1].center_x, k_cells[1].center_y));
        const bool met = run_poll_until(
            [&] {
                return strip.stats().commits > pre.commits &&
                       strip.input().stats().motions > pre.motions;
            },
            800);
        const link_snapshot post = snapshot(strip);
        std::string why;
        const char* broken = break_of(pre, post, why);
        check("counterfactual poll: the same motion under the harness's 1 ms poll timer",
              met && broken == nullptr,
              deltas(pre, post) + " [" + (broken ? why : "committed") + "]");
    }

    // ── counterfactual 2: the run_frame kick — force the frame the loop owes (the panel's
    // own after_dispatch call, items.cppm:2171). If the commit appears here and nowhere
    // else, everything after run_frame works and the break is strictly upstream.
    {
        const link_snapshot pre = snapshot(strip);
        (void)parent.call(std::format("move {} {}", k_cells[0].center_x, k_cells[0].center_y));
        bool kicked = false;
        (void)run_poll_until_kick(
            [&] {
                const link_snapshot now = snapshot(strip);
                return now.commits > pre.commits && now.strip_hover == 0;
            },
            1200, 300, &strip, &kicked);
        const link_snapshot post = snapshot(strip);
        std::string why;
        const char* broken = break_of(pre, post, why);
        check("counterfactual kick: a direct surface::run_frame() when the frame stays due",
              post.commits > pre.commits && post.strip_hover == 0,
              deltas(pre, post) +
                  std::format(" kicked={} [{}]", kicked, broken ? why : "committed"));
    }

    // Idle: the mirror must not spin the loop (the panel's contract: an idle strip asks
    // for nothing).
    {
        const link_snapshot pre = snapshot(strip);
        run_pure_for(400);
        const link_snapshot post = snapshot(strip);
        check("idle: the settled strip commits nothing and holds no frame due",
              post.commits == pre.commits && post.frames == pre.frames && !post.frame_due,
              deltas(pre, post));
    }

    strip_role.destroy();
    strip.destroy();
    g_strip_surface = nullptr;
    g_strip_ui = nullptr;
    ctx.stop();
    source.detach();
    d.disconnect();
    if (g_probe)
        std::printf("  %d checks, %d divergences\n", g_ran, g_probe_failed);
    else
        std::printf("  %d checks, %d failed\n", g_ran, g_failed);
    std::fflush(stdout); // the child exits via _exit, which skips stdio's flush
    return g_failed;
}

} // namespace

int main(int argc, char** argv) {
    const bool probe_vulkan = argc > 1 && std::strcmp(argv[1], "--vulkan") == 0;
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    lx::compositor::config cfg{};
    cfg.socket_name = k_socket;
    cfg.target_fps = 60.0;
    cfg.present = lx::compositor::present_backend::cpu;
    cfg.virtual_outputs = "1280x800";
    cfg.ping_timeout_ms = 0;
    lx::compositor::compositor comp{cfg};
    // No Vulkan driver in the compositor: its CPU path holds the bookkeeping import (as
    // test_ui_host). The child keeps the cpu tier (the chain is tier-independent).
    ::setenv("VK_LOADER_DRIVERS_DISABLE", "*", 1);
    auto started = comp.start();
    ::unsetenv("VK_LOADER_DRIVERS_DISABLE");
    if (!started) {
        std::fprintf(stderr, "compositor start failed\n");
        return 1;
    }
    std::atomic<bool> pump_on{true};
    std::mutex dispatch_lock;
    g_comp = &comp;
    g_lock = &dispatch_lock;
    std::thread pump_thread([&] {
        lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
        const int loop_fd = comp.wayland().event_fd();
        while (pump_on.load(std::memory_order_acquire)) {
            {
                std::lock_guard<std::mutex> hold(dispatch_lock);
                (void)comp.wayland().dispatch(0);
                comp.wayland().flush();
            }
            pollfd pf{loop_fd, POLLIN, 0};
            (void)poll(&pf, 1, 2);
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    tick();

    const lx::gfx::client_tier want =
        probe_vulkan ? lx::gfx::client_tier::vulkan : lx::gfx::client_tier::cpu;
    if (probe_vulkan)
        g_probe = true;
    std::printf("%s:\n",
                probe_vulkan ? "tier vulkan (the manual probe; rows never gate)" : "tier cpu");
    const int failed = run_child(want);

    pump_on.store(false, std::memory_order_release);
    pump_thread.join();
    if (probe_vulkan)
        std::printf("vulkan probe: totals in the child's summary above (never gates)\n");
    else
        std::printf("%d failed\n", failed);
    return failed == 0 ? 0 : 1;
}
