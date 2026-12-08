// ADR-014 phase 2, M2 (t2-panel-buildui-hover-repro): the hover repro driving the panel's
// REAL build path — the sibling of test_panel_hover_repro, which attaches mirrored cells at
// fixed boxes and by construction never runs the panel module (its own comments at :32-42).
// This one builds the strip the way lumen-panel builds it: panel_strip::create (items.cpp:
// 727-780, the production surface/role setup) over the production describer strip_describe
// (items.cpp:460-463) → panel_strip::build_ui (items.cpp:988-1096) → the item reducers →
// strip_button's real strip_cell_node/strip_group_node, fed by a toplevel_table + sources
// fixture shaped like the unit tests' strip_fixture (test_panel_item.cpp:167-231), under
// the panel's own loop shape (the tick source that alone runs after_dispatch, poked by the
// strip's request_tick sink — app.cppm:479, items.cpp:970-976) — on the in-process test
// compositor. The instrument is this file alone; the product defect it exposed (the
// strip_group wrappers splitting the root's flex row) is fixed separately in the panel
// module. The strip's surface is reached through the context's own table
// (context.cppm:157-164: surface_at, pointer_focus) — the child hosts exactly one
// surface, the strip's.
//
// The scenario is the live one, at the live-calibrated geometry (evidence/
// 2026-12-05-m2m3-regate/optin-r3/panel-wire-10.log:219-264 `layout idx=…`): the strip is
// 1280×32, the Apps button shown (closed), the indicator two cells ("1*" "2"), two task
// entries at max width — which lands entry 0 at x=130 w=220 and entry 1 at x=354 w=220,
// cell band y=4 h=24 (layout.cppm:433-530: pad 4 + apps 64 + gap 4 + ws 26+2+26 + gap 4 =
// start 130; two entries share the fill at k_entry_max_width 220 each). The parent parks
// the pointer off the strip, enters at cell 1's center (464,16), alternates motions across
// both centers (240/464, 16) — the production sequence whose hover-driven commits are
// 0/240 live — and presses at cell 0's center. The press is the second discriminator:
// pointer_state::button re-resolves the hover and delivers nothing when it resolves
// nothing (interact.cppm:557-564) — exactly the live wire's missing `click idx=` line.
//
// Counted chain (the mirrored repro's links, via their observables in the real pipeline —
// the strip's nodes are the panel module's private types, so per-cell counters become
// their causal effects):
//
//   L1  input_router::on_pointer            stats().motions
//   L2  the frame loop ran the motion       stats().hit_tests (input.cpp:289-297)
//   L4  the engine's hover resolve          root().pointer().hovered() — identity checked
//                                           against the painted task-cell nodes, entry-indexed
//   L4b the strip's state machine agreed    panel_hit over the committed geometry at the
//                                           pointer — what the click semantics consume
//                                           (t1 damage-scoping: the strip no longer
//                                           relayouts on a hover, so the layout's
//                                           cell_hover flag is stale by design and the
//                                           engine's resolve IS the hover painter)
//   L5  the strip woke for nothing          the tick source's dispatch count must NOT move
//                                           on an engine-painted hover (t1 re-scope: the
//                                           strip's builds read none of the task cells'
//                                           hover state; a poke here means the scoping
//                                           regressed). The clock's hover and press still
//                                           poke — its build renders from them.
//   L6  the engine repainted                stats().frames
//   L7  the commit landed                   stats().commits
//
// Decisive new links, dumped at the resolve moment (the state the engine's resolve ran
// against, settled after the pure window):
//
//   D1  the painted cells: a full walk of the built tree printing type, address, bounds and
//       the visible/interactive/disabled/hovered/pressed flags of every node (type_name(),
//       bounds(), has_flag — all public lx.ui API), so the hit walk's material is on the
//       record, not inferred;
//   D2  what the hit walk itself answers at the center: lx::ui::hit_interactive and
//       lx::ui::hit_node (the engine's own resolve, interact.cppm:451-496);
//   D3  the cursor outcome: lx::ui::resolve_cursor over the hovered node (node.cppm:1707)
//       with its wire shape — arrow/default(1) when nothing interactive is hovered,
//       pointer(4) on a live cell (control.cppm:588-593) — the live session's discriminator;
//   D4  the click: the strip's action sink (the `click idx=` line's successor; the action
//       only fires when the press resolved a cell and the release matched, items.cpp:702-719).
//
// A break is named: L1/L2/L4/L4b/L5/L6/L7, and at L4 the analyst's three sub-variants are
// separated by D1+D2 — (a) TREE-IDENTITY: the hover landed on a node that is not one of the
// painted panel_cell instances (or on an instance the current tree no longer holds);
// (b) DISABLED-FLAG: a painted cell sits at the point carrying disabled (or without
// interactive) and the hit walk rejects it (interact.cppm:474); (c) BOUNDS: the painted
// cell's bounds do not contain the resolve point the committed layout names. Either
// outcome is the deliverable: every row green = outcome B, the tree-divergence suspect is
// falsified hermetically and the weight moves to live-only factors (compositor pointer
// routing into the layer surface, input region, scale handling); a red row naming a layer
// = outcome A, the follow-up fix target. The rows are honest PASS/FAIL either way. One
// row is a deliberate near-constant — the isolation diagnostic resolves hit_interactive at
// each cell's PAINTED center: when it answers the cell while the motion rows fail at the
// solver's centers, the engine walk is sound and the divergence is strictly
// painted-vs-solver geometry, the exact follow-up fix target.
//
// The tier is cpu (as the mirrored repro; the chain under test is tier-independent).
// `test_panel_buildui_hover_repro --vulkan` runs the identical scenario with the client
// tier forced to vulkan — the production panel's tier. It is not a ctest: rows print PROBE
// and never gate (the in-process compositor holds no wp_linux_drm_syncobj_manager_v1).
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
import lx.shell.panel;

namespace {

namespace host = lx::ui::host;

const char* const k_socket = "lumen-test-panel-buildui";

[[nodiscard]] double now_ms() {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

/// The forked client keeps only stdio and its command socketpair (the recorded fork
/// hazards: never execv; flush stdio before _exit — the summary must reach pipe captures).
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
    // survives; the child closes every descriptor but stdio + its command socket and never
    // touches the parent's dispatch lock. stdio is flushed before the fork.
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
        if (now_ms() - t0 > 90'000.0) {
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
// The child: the panel's real build path, every link counted, the resolve dumped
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

// ── the strip's environment (declared before the loop helpers that touch them) ──

lx::panel::panel_strip* g_strip = nullptr;
/// The strip's surface, via the context's own table (the child hosts exactly one surface).
host::surface* g_surface = nullptr;

/// The tick sink's poke (the strip's request_tick is a plain function pointer, so the flag
/// lives here). During the phases only the strip's state machine pokes it.
bool g_tick_pending = false;
std::uint64_t g_tick_runs = 0;

/// The click counter: the action sink the live `click idx=` debug line stands for
/// (items.cpp:714-719 — the action fires on a press+release resolved to the same cell).
std::uint64_t g_actions = 0;
int g_last_action = -1;
int g_last_action_arg = -1;

void on_strip_action(lx::panel::strip_action action, int arg, void* /*user*/) {
    ++g_actions;
    g_last_action = static_cast<int>(action);
    g_last_action_arg = arg;
}

// ── the loop ──

lx::runtime::event_loop* g_loop = nullptr;

/// Setup waits only: the harness's 1 ms poll timer, poking the tick each pass (the
/// production process pokes its tick from its dispatch drains during startup too —
/// app.cppm:492, :604, :666). Never used for the phases under test.
template <typename F>
bool run_setup_until(F done, int timeout_ms) {
    if (done())
        return true;
    lx::runtime::event_loop& loop = *g_loop;
    bool met = false;
    lx::runtime::timer_source poll{1'000'000, lx::runtime::task{[&] {
                                       g_tick_pending = true;
                                       if (done()) {
                                           met = true;
                                           loop.quit(0);
                                       }
                                   }}};
    lx::runtime::timer_source limit{0, lx::runtime::task{[] { g_loop->quit(0); }}, false};
    limit.schedule_at(loop.now() + static_cast<long long>(timeout_ms) * 1'000'000);
    loop.add_source(&poll);
    loop.add_source(&limit);
    (void)loop.run();
    loop.remove_source(&limit);
    loop.remove_source(&poll);
    return met || done();
}

/// The panel-faithful window: the loop runs with nothing but a far quit timer — it wakes
/// only on its real sources (the socket, the surface's frame source, the tick source when
/// poked). This is the window the live hover lands in (ADR-014 M2: a hover produces no
/// other loop wakeup than the poke).
void run_pure_for(int ms) {
    lx::runtime::event_loop& loop = *g_loop;
    lx::runtime::timer_source quit{0, lx::runtime::task{[&loop] { loop.quit(0); }}, false};
    quit.schedule_at(loop.now() + static_cast<long long>(ms) * 1'000'000);
    loop.add_source(&quit);
    (void)loop.run();
    loop.remove_source(&quit);
}

/// The panel's tick source (app.cppm:279-295's shape): due only when poked; its dispatch is
/// the only after_dispatch runner (items.cpp:1098's contract).
struct panel_tick_source final : lx::runtime::event_source {
    bool prepare(lx::runtime::clock_time& timeout) override {
        timeout = g_tick_pending ? 0 : -1;
        return g_tick_pending;
    }
    bool check() override { return g_tick_pending; }
    bool dispatch() override {
        g_tick_pending = false;
        ++g_tick_runs;
        if (g_strip)
            g_strip->after_dispatch();
        return true;
    }
};

// ── the tree walk: D1, the painted cells and every node's resolve-relevant state ──

struct node_row {
    const lx::ui::ui_node* addr = nullptr;
    const char* type = "";
    lx::rect2i bounds{};
    bool vis = false;
    bool inter = false;
    bool dis = false;
    bool hov = false;
    bool prs = false;
    unsigned depth = 0;
};

void collect_rows(const lx::ui::ui_node& n, unsigned depth, std::vector<node_row>& out) {
    node_row r{};
    r.addr = &n;
    r.type = n.type_name();
    r.bounds = n.bounds();
    r.vis = n.visible();
    r.inter = n.has_flag(lx::ui::node_flag::interactive);
    r.dis = n.has_flag(lx::ui::node_flag::disabled);
    r.hov = n.has_flag(lx::ui::node_flag::hovered);
    r.prs = n.has_flag(lx::ui::node_flag::pressed);
    r.depth = depth;
    out.push_back(r);
    for (unsigned i = 0; i < n.child_count(); ++i)
        if (const lx::ui::ui_node* c = n.child_at(i))
            collect_rows(*c, depth + 1, out);
}

/// The painted panel_cell nodes, in tree order (the cells' paint identity, D1/(a)).
[[nodiscard]] std::vector<const node_row*> painted_cells_of(const std::vector<node_row>& rows) {
    std::vector<const node_row*> out;
    for (const node_row& r : rows)
        if (std::strcmp(r.type, "panel_cell") == 0)
            out.push_back(&r);
    return out;
}

/// The painted cells of the surface's current tree.
[[nodiscard]] std::vector<const node_row*> painted_cells_now(host::surface& s) {
    lx::ui::ui_node* tree = s.root().tree();
    std::vector<node_row> rows;
    if (tree)
        collect_rows(*tree, 0, rows);
    return painted_cells_of(rows);
}

/// The painted TASK cells matched to the committed entries: the tree holds a panel_cell
/// for every button (apps, the indicator's, the tasks', clock, logout — 7 on the default
/// set), so the candidates are the panel_cells carrying a committed entry's width, sorted
/// by x and paired with the entries in order. In the broken state this surfaces the
/// wrapper offset (painted x vs committed x); in a healthy tree the two coincide. A
/// heuristic, not an identity: a future layout that breaks the width-match or x-order
/// assumptions mis-pairs here — the RESOLVE-DUMP tree walk printed alongside is the
/// ground truth either way.
[[nodiscard]] std::vector<const node_row*> painted_task_cells(const std::vector<node_row>& rows,
                                                              const lx::panel::panel_layout& l) {
    std::vector<const node_row*> cand;
    for (const node_row& r : rows) {
        if (std::strcmp(r.type, "panel_cell") != 0)
            continue;
        for (unsigned i = 0; i < l.count && i < 8; ++i)
            if (r.bounds.width == l.cells[i].w) {
                cand.push_back(&r);
                break;
            }
    }
    std::sort(cand.begin(), cand.end(),
              [](const node_row* a, const node_row* b) { return a->bounds.x < b->bounds.x; });
    if (cand.size() > l.count)
        cand.resize(l.count);
    return cand;
}

[[nodiscard]] bool contains(const lx::rect2i& r, lx::point2i p) {
    return r.width > 0 && r.height > 0 && p.x >= r.x && p.x < r.x + r.width && p.y >= r.y &&
           p.y < r.y + r.height;
}

/// The wire shape the cursor style becomes (input.cpp:142-160 + types.cppm:390:
/// default_=1 … pointer=4) — the live probe's discriminator (set_shape(1) vs set_shape(4)).
[[nodiscard]] int cursor_wire_of(lx::ui::cursor_style c) {
    switch (c) {
    case lx::ui::cursor_style::pointer:
        return 4;
    case lx::ui::cursor_style::text:
        return 9;
    case lx::ui::cursor_style::crosshair:
        return 8;
    case lx::ui::cursor_style::not_allowed:
        return 15;
    default:
        return 1; // automatic and arrow resolve to the default arrow on the wire
    }
}

[[nodiscard]] const char* cursor_name(lx::ui::cursor_style c) {
    switch (c) {
    case lx::ui::cursor_style::automatic:
        return "automatic";
    case lx::ui::cursor_style::arrow:
        return "arrow";
    case lx::ui::cursor_style::pointer:
        return "pointer";
    case lx::ui::cursor_style::text:
        return "text";
    case lx::ui::cursor_style::move:
        return "move";
    case lx::ui::cursor_style::grab:
        return "grab";
    case lx::ui::cursor_style::grabbing:
        return "grabbing";
    case lx::ui::cursor_style::not_allowed:
        return "not_allowed";
    case lx::ui::cursor_style::ew_resize:
        return "ew_resize";
    case lx::ui::cursor_style::ns_resize:
        return "ns_resize";
    case lx::ui::cursor_style::crosshair:
        return "crosshair";
    }
    return "?";
}

/// D1+D2+D3: the full resolve dump — the painted tree, what the hit walk answers at `at`,
/// the engine's hovered node, the cursor outcome, and the strip's own state-machine view.
void dump_resolve(host::surface& s, lx::point2i at, const char* tag) {
    lx::ui::ui_node* tree = s.root().tree();
    std::vector<node_row> rows;
    if (tree)
        collect_rows(*tree, 0, rows);
    const std::vector<const node_row*> cells = painted_cells_of(rows);
    std::printf("RESOLVE-DUMP %s at=(%d,%d) tree_nodes=%zu painted_cells=%zu:\n", tag, at.x, at.y,
                rows.size(), cells.size());
    if (g_strip) {
        const lx::panel::panel_layout& l = g_strip->committed();
        std::printf(
            "  strip committed: entries=%u apps=%d..%d ws_count=%u clock=%d..%d logout=%d..%d\n",
            l.count, l.apps_x, l.apps_x + l.apps_w, l.ws_count, l.clock_x, l.clock_x + l.clock_w,
            l.logout_x, l.logout_x + l.logout_w);
        for (unsigned i = 0; i < l.count && i < 8; ++i)
            std::printf("  committed cell[%u] slot=%u x=%d w=%d y=%d h=%d hover=%d pressed=%d\n", i,
                        l.cells[i].index, l.cells[i].x, l.cells[i].w, l.cell_y, l.cell_h,
                        (l.cells[i].flags & lx::panel::cell_hover) != 0,
                        (l.cells[i].flags & lx::panel::cell_pressed) != 0);
    }
    for (const node_row& r : rows)
        std::printf("  node d=%u %s %p bounds=(%d,%d,%d,%d) vis=%d int=%d dis=%d hov=%d prs=%d\n",
                    r.depth, r.type, static_cast<const void*>(r.addr), r.bounds.x, r.bounds.y,
                    r.bounds.width, r.bounds.height, r.vis ? 1 : 0, r.inter ? 1 : 0, r.dis ? 1 : 0,
                    r.hov ? 1 : 0, r.prs ? 1 : 0);
    if (tree) {
        if (lx::ui::ui_node* h = lx::ui::hit_interactive(*tree, at)) {
            std::printf("  hit_interactive = %s %p bounds=(%d,%d,%d,%d) int=%d dis=%d\n",
                        h->type_name(), static_cast<const void*>(h), h->bounds().x, h->bounds().y,
                        h->bounds().width, h->bounds().height,
                        h->has_flag(lx::ui::node_flag::interactive) ? 1 : 0,
                        h->has_flag(lx::ui::node_flag::disabled) ? 1 : 0);
        } else {
            std::printf("  hit_interactive = none\n");
        }
        if (lx::ui::ui_node* d = lx::ui::hit_node(*tree, at)) {
            std::printf("  hit_node (deepest, any) = %s %p bounds=(%d,%d,%d,%d)\n", d->type_name(),
                        static_cast<const void*>(d), d->bounds().x, d->bounds().y,
                        d->bounds().width, d->bounds().height);
        } else {
            std::printf("  hit_node = none\n");
        }
    }
    const lx::ui::ui_node* hovered = s.root().pointer().hovered();
    if (hovered) {
        std::printf("  engine hovered = %s %p bounds=(%d,%d,%d,%d) int=%d dis=%d hov=%d\n",
                    hovered->type_name(), static_cast<const void*>(hovered), hovered->bounds().x,
                    hovered->bounds().y, hovered->bounds().width, hovered->bounds().height,
                    hovered->has_flag(lx::ui::node_flag::interactive) ? 1 : 0,
                    hovered->has_flag(lx::ui::node_flag::disabled) ? 1 : 0,
                    hovered->has_flag(lx::ui::node_flag::hovered) ? 1 : 0);
    } else {
        std::printf("  engine hovered = none\n");
    }
    const lx::ui::cursor_style cur = lx::ui::resolve_cursor(hovered);
    std::printf("  resolve_cursor = %s (wire %d) — pointer(4) names a live interactive cell, "
                "arrow(1) names none\n",
                cursor_name(cur), cursor_wire_of(cur));
    std::fflush(stdout);
}

// ── the counters and the phase runner ──

/// One snapshot of every link (all reads are public surface / strip API).
struct link_snapshot {
    std::uint64_t motions = 0;
    std::uint64_t hit_tests = 0;
    std::uint64_t frames = 0;
    std::uint64_t commits = 0;
    std::uint64_t tick_runs = 0; ///< the tick source's dispatches (L5)
    std::uint64_t actions = 0;   ///< the strip's action sink calls (D4)
    int strip_hover = -1;        ///< panel_hit over the committed geometry (L4b), -1 none
    int engine_hover = -1;       ///< hovered()'s painted cell index; -2: a non-cell node
    std::string hovered_type;    ///< what owns the hover ("" none)
    const void* hovered_addr = nullptr;
    bool hovered_in_tree = false; ///< the hovered instance is in the current tree (sub-(a))
    int cursor_wire = 1;          ///< D3: resolve_cursor's wire shape
    lx::point2i pointer{};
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
    o.tick_runs = g_tick_runs;
    o.actions = g_actions;
    o.pointer = s.root().pointer().position();
    o.pointer_inside = s.input().pointer_inside();
    lx::ui::ui_node* tree = s.root().tree();
    std::vector<node_row> rows;
    if (tree)
        collect_rows(*tree, 0, rows);
    if (g_strip) {
        // L4b, t1 strip damage-scoping: the strip no longer relayouts on a hover (the
        // engine paints the cells' states), so the committed layout's cell_hover flag is
        // stale by design between relayouts. The state machine's agreement is what its
        // click semantics consume: panel_hit over the committed geometry at the pointer.
        o.strip_hover = lx::panel::panel_hit(g_strip->committed(), static_cast<double>(o.pointer.x),
                                             static_cast<double>(o.pointer.y));
    }
    // L4's identity is entry-indexed: the hovered node must be the painted TASK cell of
    // the entry the row names (first entry → task cell 0, second → 1). Indexing over ALL
    // painted panel_cells would be unsatisfiable — the apps/indicator/clock/logout cells
    // precede the tasks in tree order (indices 3/4 here) — and it masked exactly this
    // divergence while the geometry was broken.
    const lx::panel::panel_layout layout =
        g_strip ? g_strip->committed() : lx::panel::panel_layout{};
    const std::vector<const node_row*> tasks = painted_task_cells(rows, layout);
    const lx::ui::ui_node* hovered = s.root().pointer().hovered();
    if (hovered) {
        o.hovered_type = hovered->type_name();
        o.hovered_addr = hovered;
        o.cursor_wire = cursor_wire_of(lx::ui::resolve_cursor(hovered));
        for (std::size_t i = 0; i < tasks.size(); ++i)
            if (tasks[i]->addr == hovered)
                o.engine_hover = static_cast<int>(i);
        if (o.engine_hover == -1)
            o.engine_hover = -2; // hovered, but not one of the painted task cells
        for (const node_row& r : rows)
            if (r.addr == hovered)
                o.hovered_in_tree = true;
    }
    return o;
}

[[nodiscard]] std::string deltas(const link_snapshot& a, const link_snapshot& b) {
    return std::format(
        "Δmotions={} Δhit={} Δtick={} Δframes={} Δcommits={} Δactions={} strip_hover {}→{} "
        "engine_hover {}→{} hovered {}{} cursor_wire {}→{}",
        b.motions - a.motions, b.hit_tests - a.hit_tests, b.tick_runs - a.tick_runs,
        b.frames - a.frames, b.commits - a.commits, b.actions - a.actions, a.strip_hover,
        b.strip_hover, a.engine_hover, b.engine_hover,
        b.hovered_type.empty() ? std::string("none") : b.hovered_type,
        b.hovered_addr && !b.hovered_in_tree ? std::string(" !intree") : std::string(""),
        a.cursor_wire, b.cursor_wire);
}

/// At L4: which of the analyst's three sub-variants the resolve moment's own data names
/// (D1/D2 re-run here against the current tree).
[[nodiscard]] std::string hover_sub_variant(host::surface& s, lx::point2i at) {
    lx::ui::ui_node* tree = s.root().tree();
    std::vector<node_row> rows;
    if (tree)
        collect_rows(*tree, 0, rows);
    const std::vector<const node_row*> cells = painted_cells_of(rows);
    if (cells.empty())
        return "SUB-VARIANT (a) TREE-IDENTITY: the tree holds no panel_cell at all — the "
               "describe built none while the committed layout names entries";
    for (const node_row& r : rows) {
        if (std::strcmp(r.type, "panel_cell") != 0 || !contains(r.bounds, at))
            continue;
        if (r.dis || !r.inter)
            return std::format(
                "SUB-VARIANT (b) DISABLED-FLAG: the painted panel_cell at the point "
                "bounds=({},{},{},{}) carries int={} dis={} — the hit walk rejects it "
                "(interact.cppm:474 interactive && !disabled)",
                r.bounds.x, r.bounds.y, r.bounds.width, r.bounds.height, r.inter ? 1 : 0,
                r.dis ? 1 : 0);
        return "SUB-VARIANT (unranked): an interactive enabled painted cell sits at the "
               "point yet hit_interactive resolved nothing — the walk never reached it "
               "(visibility or a viewport/clip above it)";
    }
    const lx::panel::panel_layout l = g_strip ? g_strip->committed() : lx::panel::panel_layout{};
    const std::vector<const node_row*> tasks = painted_task_cells(rows, l);
    if (tasks.empty() || !tasks[0])
        return "SUB-VARIANT (a) TREE-IDENTITY: no painted panel_cell matches the committed "
               "entries by width at all — the describe built a different cell set than the "
               "solver laid out";
    return std::format(
        "SUB-VARIANT (c) BOUNDS: no painted cell's bounds contain ({},{}); the painted task "
        "cells sit at x={}/{} while the solver's committed boxes (the strip's state machine "
        "and the probe's calibration) put them at x={}/{} — a painted-vs-solver offset of "
        "{}. That is the measured fact; name the mechanism from the RESOLVE-DUMP above, not "
        "from habit (in the 2026-12-05 M2 instance it was the tasks strip_group wrapper's "
        "flex origin — in-flow 100%-width group wrappers split the root's flex row and "
        "re-anchored the cells' absolute insets — since fixed by anchoring the groups at "
        "the surface origin)",
        at.x, at.y, tasks[0]->bounds.x, tasks.size() > 1 && tasks[1] ? tasks[1]->bounds.x : -1,
        l.count > 0 ? l.cells[0].x : -1, l.count > 1 ? l.cells[1].x : -1,
        tasks[0]->bounds.x - (l.count > 0 ? l.cells[0].x : 0));
}

/// The first broken link, named the way the task names the chain; at L4 the sub-variant.
/// Null when the whole chain ran.
[[nodiscard]] const char* break_of(host::surface& s, const link_snapshot& pre,
                                   const link_snapshot& post, lx::point2i at, int want_cell,
                                   std::string& why) {
    if (post.motions == pre.motions) {
        why = "the motion never reached the surface's router";
        return "L1 input_router::on_pointer (surface router)";
    }
    if (post.hit_tests == pre.hit_tests) {
        why = "the motion arrived but the frame loop never ran it (hit_tests frozen)";
        return "L2 host frame loop (frame_due → frame source dispatch)";
    }
    if (post.engine_hover != want_cell) {
        if (post.engine_hover == -1) {
            why = hover_sub_variant(s, at);
            return "L4 engine node hover (nothing resolved)";
        }
        if (post.engine_hover == -2) {
            why = std::format(
                "the hover resolved to a {} ({}){} — not one of the painted panel_cell "
                "instances",
                post.hovered_type, static_cast<const void*>(post.hovered_addr),
                post.hovered_in_tree
                    ? std::string("")
                    : std::string(" which is not even in the current tree (a describe-time "
                                  "rebuild left the resolve walking a stale node)"));
            return "L4 SUB-VARIANT (a) TREE-IDENTITY";
        }
        why = std::format("the hover resolved to painted cell {} not {}", post.engine_hover,
                          want_cell);
        return "L4 engine node hover (wrong cell resolved)";
    }
    if (post.strip_hover != want_cell) {
        why = std::format("the engine resolved cell {} but the strip's state machine (panel_hit "
                          "over its committed geometry) holds {} — the solver's boxes and the "
                          "engine's bounds disagree",
                          want_cell, post.strip_hover);
        return "L4b strip state machine (panel_hit vs engine resolve)";
    }
    if (post.tick_runs != pre.tick_runs) {
        // t1 strip damage-scoping: an engine-painted hover wakes nothing — the strip's
        // builds read none of the task cells' hover state, so its tick stays silent and
        // the engine's own damage produces the frame. A poke here means the strip
        // re-scoped sites regressed.
        why = "the hover poked the strip's tick — engine-painted cells wake nothing (t1)";
        return "L5 strip tick (re-scoped: engine-painted hovers wake nothing)";
    }
    if (post.frames == pre.frames) {
        why = "the tick ran and the strip went dirty, but the engine drew no frame";
        return "L6 engine damage → frame (wants_frame → draw)";
    }
    if (post.commits == pre.commits) {
        why = "frames drew but the commit never landed";
        return "L7 host commit";
    }
    return nullptr;
}

/// One motion phase: pre-snapshot, inject, the panel-faithful pure window, post, classify,
/// dump. The row asserts the whole chain: the engine's hover on `want_cell`, the strip's
/// state machine agreeing, the cursor naming a live cell, and a commit landing.
bool motion_phase(host::surface& s, parent_link& parent, const char* name, double x, double y,
                  int want_cell, bool always_dump) {
    const link_snapshot pre = snapshot(s);
    (void)parent.call(std::format("move {} {}", x, y));
    run_pure_for(600);
    const link_snapshot post = snapshot(s);
    const lx::point2i at{static_cast<int>(x), static_cast<int>(y)};
    std::string why;
    const char* broken = break_of(s, pre, post, at, want_cell, why);
    bool chain = broken == nullptr;
    if (chain && post.cursor_wire != 4) {
        chain = false;
        why = std::format(
            "the chain ran but resolve_cursor names wire {} not 4 — control.cppm:588 did "
            "not see the hovered cell as an interactive enabled control",
            post.cursor_wire);
        broken = "D3 cursor resolve";
    }
    std::string detail = deltas(pre, post) + " [" + (broken ? why : "chain complete") + "]";
    if (!chain)
        dump_resolve(s, at, name);
    check(name, chain, detail);
    return chain;
}

// ── the child body ──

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

    // The window table: the live session's two windows, the done barrier closed (the
    // state build_ui draws from — items.cpp:989-991's barrier).
    lx::panel::toplevel_table table{};
    void* a = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x8008));
    void* b = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x8010));
    (void)table.wlr_add(a);
    (void)table.wlr_add(b);
    table.wlr_title(a, "Terminal");
    table.wlr_title(b, "Browser");
    table.wlr_state(a, lx::panel::wlr_activated);
    table.wlr_done(a);
    table.wlr_done(b);
    table.zlm_created(a, 1);
    table.zlm_created(b, 2);
    table.zlm_done();
    (void)table.drain_changes();

    lx::panel::item_registry reg{};

    // The strip's sources, the unit fixtures' shape at the live calibration: both windows
    // listed, two indicator cells ("1*" "2"), a clock the strip sizes itself, focus on
    // window a, and the tick sink.
    lx::panel::panel_strip::sources src{};
    src.toplevels = &table;
    src.task_listed = [](unsigned, void*) { return true; };
    src.task_flags = [](unsigned, void*) { return 0u; };
    src.fill_workspaces = [](lx::panel::panel_ws_input& out, void*) {
        out.count = 2;
        *std::format_to_n(out.items[0].name, sizeof(out.items[0].name) - 1, "1").out = '\0';
        *std::format_to_n(out.items[1].name, sizeof(out.items[1].name) - 1, "2").out = '\0';
        out.items[0].flags = lx::panel::ws_cell_active;
        out.items[0].id = 0;
        out.items[1].id = 1;
    };
    src.fill_clock = [](lx::panel::panel_clock& out, void*) {
        *std::format_to_n(out.text, sizeof(out.text) - 1, "10:30").out = '\0';
        out.rev = 1; // width 0: relayout sizes it (items.cpp:910-911, the production path)
    };
    src.focused_slot = [](void* u) {
        auto& t = *static_cast<lx::panel::toplevel_table*>(u);
        return t.slot_of(reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x8008)));
    };
    src.request_tick = [](void*) { g_tick_pending = true; };
    src.user = &table;

    // The panel's tick source (registers before the strip; its dispatch guards on
    // g_strip — after_dispatch runs from the tick alone, app.cppm:710).
    panel_tick_source tick{};
    loop.add_source(&tick);

    // The real strip: the production create path (surface + layer role + show, describer
    // strip_describe), the default item set, the action sink, the compositor's output.
    lx::panel::panel_strip strip{};
    g_strip = &strip;
    bool made =
        strip.create(ctx, reg, lx::panel::strip_items{}, src, &on_strip_action, nullptr).ok();
    // The launcher link's fact at the live probe: shown, closed.
    strip.set_apps(true, false);
    made = made && run_setup_until(
                       [&] {
                           return strip.first_frame_committed() &&
                                  strip.committed().width == 1280 && strip.committed().count == 2;
                       },
                       8000);
    g_surface = ctx.surface_at(0);
    const char* surface_ok = g_surface ? "the context hosts the strip's surface" : "no surface";
    check("setup: the real strip mapped and drew (create → strip_describe → build_ui)",
          made && strip.first_frame_committed() && g_surface,
          std::format("configured {} entries {} width {} {}", strip.first_frame_committed(),
                      strip.committed().count, strip.committed().width, surface_ok));
    if (!made || d.failed() || !g_surface)
        return g_failed;
    host::surface& s = *g_surface;

    // The live-calibrated geometry: entries 130/354 w=220, band y=4 h=24, the centers the
    // live probe hovered (240/464, 16). A mismatch here is a calibration failure of this
    // fixture (the layout's inputs), not a finding — abort rather than mis-report.
    {
        const lx::panel::panel_layout& l = strip.committed();
        const bool geo = l.count == 2 && l.cells[0].x == 130 && l.cells[0].w == 220 &&
                         l.cells[1].x == 354 && l.cells[1].w == 220 && l.cell_y == 4 &&
                         l.cell_h == 24;
        check("setup: the committed layout is the live calibration (130/354 w=220, y=4 h=24)", geo,
              std::format("cells {}..{} {}..{} band y={} h={} (live: x=130/354 w=220, centers "
                          "240/464 at y=16)",
                          l.cells[0].x, l.cells[0].x + l.cells[0].w, l.cells[1].x,
                          l.cells[1].x + l.cells[1].w, l.cell_y, l.cell_h));
        if (!geo)
            return g_failed;
    }

    // D1 baseline: the painted task cells in the built tree — interactive, enabled, at the
    // committed boxes. This is the material every resolve below walks.
    {
        dump_resolve(s, {240, 16}, "baseline (painted cells)");
        lx::ui::ui_node* tree = s.root().tree();
        std::vector<node_row> rows;
        if (tree)
            collect_rows(*tree, 0, rows);
        const lx::panel::panel_layout& l = strip.committed();
        const std::vector<const node_row*> tasks = painted_task_cells(rows, l);
        bool geo = tasks.size() == 2 && tasks[0] && tasks[1];
        for (unsigned i = 0; geo && i < 2 && i < tasks.size(); ++i) {
            const node_row& c = *tasks[i];
            geo = c.inter && !c.dis && c.vis && c.bounds.x == l.cells[i].x &&
                  c.bounds.width == l.cells[i].w && c.bounds.y == l.cell_y &&
                  c.bounds.height == l.cell_h;
        }
        check("setup: the painted task cells are two interactive enabled panel_cell nodes at "
              "the committed boxes",
              geo,
              std::format("all_cells={} task0 bounds=({},{},{},{}) int={} dis={} task1 "
                          "bounds=({},{},{},{}) — committed ({},{},{},{})/({},{},{},{})",
                          painted_cells_of(rows).size(), tasks.empty() ? -1 : tasks[0]->bounds.x,
                          tasks.empty() ? -1 : tasks[0]->bounds.y,
                          tasks.empty() ? -1 : tasks[0]->bounds.width,
                          tasks.empty() ? -1 : tasks[0]->bounds.height,
                          tasks.empty()     ? -1
                          : tasks[0]->inter ? 1
                                            : 0,
                          tasks.empty()   ? -1
                          : tasks[0]->dis ? 1
                                          : 0,
                          tasks.size() < 2 || !tasks[1] ? -1 : tasks[1]->bounds.x,
                          tasks.size() < 2 || !tasks[1] ? -1 : tasks[1]->bounds.y,
                          tasks.size() < 2 || !tasks[1] ? -1 : tasks[1]->bounds.width,
                          tasks.size() < 2 || !tasks[1] ? -1 : tasks[1]->bounds.height,
                          l.cells[0].x, l.cell_y, l.cells[0].w, l.cell_h, l.cells[1].x, l.cell_y,
                          l.cells[1].w, l.cell_h));
    }

    // The isolation diagnostic: the engine's resolve at each cell's PAINTED center. When
    // it answers the cell, the resolve machinery (hit_interactive, flags, control cursor)
    // is sound and the divergence is strictly painted-vs-solver geometry — the wrapper
    // split — not the engine walk. Green in the broken state and in a fixed one alike.
    {
        lx::ui::ui_node* tree = s.root().tree();
        std::vector<node_row> rows;
        if (tree)
            collect_rows(*tree, 0, rows);
        const lx::panel::panel_layout& l = strip.committed();
        const std::vector<const node_row*> tasks = painted_task_cells(rows, l);
        bool engine_ok = tree && tasks.size() == 2 && tasks[0] && tasks[1];
        std::string det;
        for (unsigned i = 0; i < tasks.size() && i < 2; ++i) {
            if (!tasks[i])
                continue;
            const lx::point2i c{tasks[i]->bounds.x + tasks[i]->bounds.width / 2,
                                tasks[i]->bounds.y + tasks[i]->bounds.height / 2};
            const lx::ui::ui_node* h = tree ? lx::ui::hit_interactive(*tree, c) : nullptr;
            const bool hit = h && std::strcmp(h->type_name(), "panel_cell") == 0;
            engine_ok = engine_ok && hit;
            det += std::format("hit@painted{}({},{}):{}", i, c.x, c.y, hit ? "cell" : "none");
            const lx::point2i sc{l.cells[i].x + l.cells[i].w / 2, l.cell_y + l.cell_h / 2};
            const lx::ui::ui_node* sh = tree ? lx::ui::hit_interactive(*tree, sc) : nullptr;
            det +=
                std::format(" hit@solver({},{}):{}; ", sc.x, sc.y, sh ? sh->type_name() : "none");
        }
        check("diagnostic: the engine resolves each cell at its PAINTED center — the resolve "
              "machinery is sound; what diverges is painted vs solver geometry",
              engine_ok, det);
    }

    // Phase 0: park off the strip (the session's pointer approaches from the desktop).
    {
        (void)parent.call("move 5 400");
        run_pure_for(400);
        const link_snapshot post = snapshot(s);
        check("setup: pointer parked off the strip", !post.pointer_inside,
              std::format("inside {} strip_hover {} engine_hover {}", post.pointer_inside,
                          post.strip_hover, post.engine_hover));
    }

    // The enter, then the alternating motions — the production sequence (the enter
    // produced its commit live; every motion after produced none, 0/240 ×3 rounds).
    bool chain_ok = true;
    chain_ok &=
        motion_phase(s, parent, "enter: move onto cell B (464,16) — the chain runs to a commit",
                     464.0, 16.0, 1, true);
    chain_ok &= motion_phase(s, parent, "motion B→A (240,16): hover moves, a commit lands", 240.0,
                             16.0, 0, false);
    chain_ok &= motion_phase(s, parent, "motion A→B (464,16): hover moves, a commit lands", 464.0,
                             16.0, 1, false);
    chain_ok &= motion_phase(s, parent, "motion B→A (2)", 240.0, 16.0, 0, false);
    chain_ok &= motion_phase(s, parent, "motion A→B (2)", 464.0, 16.0, 1, false);
    chain_ok &= motion_phase(s, parent, "motion B→A (3)", 240.0, 16.0, 0, false);

    // The press at cell A's center — the second discriminator: pointer_state::button
    // re-resolves and delivers nothing when the resolve is empty (interact.cppm:557-564),
    // which is the live wire's missing `click idx=` line. Dumped at the down (the pressed
    // flags on the record), counted at the up (D4).
    {
        const link_snapshot pre = snapshot(s);
        (void)parent.call("button 1");
        run_pure_for(300);
        const link_snapshot down = snapshot(s);
        dump_resolve(s, {240, 16}, "press down (resolve at button)");
        (void)parent.call("button 0");
        run_pure_for(600);
        const link_snapshot post = snapshot(s);
        std::string why = "clicked";
        bool ok = true;
        if (down.engine_hover != 0) {
            ok = false;
            why =
                down.engine_hover == -1
                    ? hover_sub_variant(s, {240, 16})
                    : std::format("the press resolved to painted cell {} not 0", down.engine_hover);
        } else if (post.actions != pre.actions + 1 ||
                   g_last_action != static_cast<int>(lx::panel::strip_action::task) ||
                   g_last_action_arg != 0) {
            ok = false;
            why = std::format("the cell took the press but the strip's action sink saw "
                              "action={} arg={} (want task({}) on slot 0)",
                              g_last_action, g_last_action_arg,
                              static_cast<int>(lx::panel::strip_action::task));
        } else if (post.commits == pre.commits) {
            ok = false;
            why = "the action fired but no commit landed (L6/L7)";
        }
        check("press+release at cell A (240,16): the cell takes it, the strip's task action "
              "fires, commits land",
              ok,
              deltas(pre, post) +
                  std::format(" action={} arg={} [{}]", g_last_action, g_last_action_arg, why));
    }

    // Idle: the settled strip must not spin (the panel's contract: an idle strip asks for
    // nothing).
    {
        const link_snapshot pre = snapshot(s);
        run_pure_for(400);
        const link_snapshot post = snapshot(s);
        check("idle: the settled strip commits nothing and holds no frame due",
              post.commits == pre.commits && post.frames == pre.frames,
              deltas(pre, post) + std::format(" frame_due {}", s.frame_due() ? 1 : 0));
    }

    if (chain_ok)
        std::printf("  OUTCOME B — the real build path holds the hover chain hermetically: the "
                    "tree-divergence suspect (identity/disabled/bounds) is falsified; the live "
                    "break moves to compositor-side factors (pointer routing into the layer "
                    "surface, input region, scale handling)\n");
    else
        std::printf("  OUTCOME A — hermetic divergence: the failing rows above name the "
                    "layer (tree identity / disabled flag / bounds) — the follow-up fix "
                    "target\n");
    std::fflush(stdout);

    g_strip = nullptr;
    g_surface = nullptr;
    strip.destroy();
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
    // test_ui_host). The child keeps the asked tier (the chain is tier-independent).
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

    const lx::gfx::client_tier tier =
        probe_vulkan ? lx::gfx::client_tier::vulkan : lx::gfx::client_tier::cpu;
    if (probe_vulkan)
        g_probe = true;
    std::printf("%s:\n",
                probe_vulkan ? "tier vulkan (the manual probe; rows never gate)" : "tier cpu");
    const int failed = run_child(tier);

    pump_on.store(false, std::memory_order_release);
    pump_thread.join();
    if (probe_vulkan)
        std::printf("vulkan probe: totals in the child's summary above (never gates)\n");
    else
        std::printf("%d failed\n", failed);
    return failed == 0 ? 0 : 1;
}
