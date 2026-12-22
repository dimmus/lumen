// The once-per-control click anomaly (task t1), over the real wire against lumen-video's
// OWN controls tree (lumen.video.ui — the same describer the player runs): a compositor on
// a virtual output injects pointer input to a client whose window holds the player's five
// controls; the play/pause and fullscreen buttons flip their labels on every activation
// ("Pause" ↔ "Play", "Fullscreen" ↔ "Exit fullscreen"), so the tree re-describes and the
// relabeled control re-lays-out after each click.
//
// The seat's measured defect (evidence/2026-12-22-t1-click-once-anomaly, reproducing
// attempt-5): the activation itself resizes the control — the play button hugs its label,
// and "Pause" measures wider than "Play" — so the resting pointer ends up outside the
// shrunken control, and every further press at the same position resolves to nothing. The
// wire, the router and the engine are innocent (the router's t1-diag lines resolve
// correctly; the headless repro passed because it clicked the old centre, which survives
// the shrink). The fix pins each relabeling toggle inside a fixed-width cell, so bounds
// cannot move under a resting pointer.
//
// The tests here are the discriminator pair the fix has to satisfy:
//   • centre clicks on the play button (the regression guard — they pass with or without
//     the fix, because the centre survives the shrink);
//   • EDGE clicks: a point inside the wide label's span but outside the narrow one, held
//     across three press/release pairs with no motion in between (the seat's exact
//     injector sequence). Pre-fix the third click falls outside the shrunken control and
//     fails; post-fix the cell holds the bounds and every click activates. The play button
//     shrinks from its right edge (first in the row, left edge pinned); the fullscreen
//     button shrinks from its left edge (last in the row, right edge pinned by the
//     growing seek bar) — so the fullscreen sequence clicks near its LEFT edge and covers
//     the grow-then-shrink round trip.
//
// Structure follows tests/test_ui_host.cpp: the compositor runs in this process (lx
// compositor on a private socket, one virtual 1280×800 output, CPU present, ticked at
// 60 Hz); the client runs in a child process — this binary with `--client <fd>` — driving
// lx.ui.host directly, asking the parent over a socketpair for what only the compositor
// can do (pointer motion and buttons, the toplevel's record). The bridge (the player's
// engine leg) counts the actions that reached it — what the seat smoke reads from
// lumen-video's own log lines.
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

import std;
import lx.foundation;
import lx.gfx;
import lx.runtime;
import lx.scheduler;
import lx.input;
import lx.compositor;
import lx.text;
import lx.ui;
import lx.ui.host;
import lx.wayland.client;
import lumen.video.ui;

namespace {

namespace host = lx::ui::host;
using namespace lumen::video;

const char* const k_socket = "lumen-test-ui-click";
const char* const k_app = "org.lumen.test.click";

[[nodiscard]] double now_ms() {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

[[nodiscard]] lx::ui::ui_node* find_key(lx::ui::ui_node* n, lx::ui::element_key key) {
    if (!n)
        return nullptr;
    if (n->key() == key)
        return n;
    for (unsigned i = 0; i < n->child_count(); ++i)
        if (lx::ui::ui_node* hit = find_key(n->child_at(i), key))
            return hit;
    return nullptr;
}

// ════════════════════════════════════════════════════════════════════════════════════
// The parent: the compositor and the command server
// ════════════════════════════════════════════════════════════════════════════════════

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
    if (cmd == "record") {
        // `record APP_ID`: "ok <mapped> x y w h" of the newest mapped toplevel with it.
        std::string app;
        in >> app;
        lx::compositor::toplevel_record const* found = nullptr;
        g_comp->toplevels().for_each([&](const lx::compositor::toplevel_record& r) {
            if (r.app_id && app == r.app_id && r.mapped && (!found || r.id.id() > found->id.id()))
                found = &r;
        });
        reply = found ? std::format("ok 1 {} {} {} {}", found->geometry.x, found->geometry.y,
                                    found->geometry.width, found->geometry.height)
                      : "ok 0 0 0 0 0";
    } else if (cmd == "move") {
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

/// Runs the child `--client <fd>` to its end: ticks the compositor at 60 Hz, serves its
/// commands. Its exit status is its failure count.
int run_child() {
    int sv[2] = {-1, -1};
    if (::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0) {
        std::printf("  FAIL  socketpair\n");
        return 1;
    }
    std::fflush(stdout);
    const pid_t child = ::fork();
    if (child == 0) {
        ::close(sv[0]);
        const int fd = ::dup(sv[1]); // without CLOEXEC: the exec'd child keeps it
        char self[] = "/proc/self/exe";
        char flag[] = "--client";
        std::string f = std::to_string(fd);
        char* argv[] = {self, flag, f.data(), nullptr};
        ::execv(self, argv);
        ::_exit(127);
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

// ════════════════════════════════════════════════════════════════════════════════════
// The child: lumen-video's controls, driven the way the seat drives them
// ════════════════════════════════════════════════════════════════════════════════════

int g_failed = 0;
int g_ran = 0;

void check(const char* name, bool ok, const std::string& detail) {
    ++g_ran;
    std::printf("  %s  %s — %s\n", ok ? "PASS" : "FAIL", name, detail.c_str());
    std::fflush(stdout);
    if (!ok)
        ++g_failed;
}

/// The child's event loop (set in client_main before the first run_until).
lx::runtime::event_loop*& g_loop_ptr() {
    static lx::runtime::event_loop* loop = nullptr;
    return loop;
}

/// Runs the loop until `done()` holds or `timeout_ms` passes (a 1 ms poll: test plumbing).
template <typename F>
bool run_until(F done, int timeout_ms) {
    if (done())
        return true;
    lx::runtime::event_loop& loop = *g_loop_ptr();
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

/// Runs the loop for `ms` with nothing but one quit timer (what an idle client does).
void run_for(int ms) {
    lx::runtime::event_loop& loop = *g_loop_ptr();
    lx::runtime::timer_source quit{0, lx::runtime::task{[&loop] { loop.quit(0); }}, false};
    quit.schedule_at(loop.now() + static_cast<long long>(ms) * 1'000'000);
    loop.add_source(&quit);
    (void)loop.run();
    loop.remove_source(&quit);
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

[[nodiscard]] lx::rect2i query_rect(parent_link& p, const std::string& cmd,
                                    bool* mapped = nullptr) {
    const std::string r = p.call(cmd);
    lx::rect2i out{};
    if (r.rfind("ok ", 0) != 0)
        return out;
    std::istringstream in{r.substr(3)};
    if (cmd.rfind("record", 0) == 0) {
        int m = 0;
        in >> m;
        if (mapped)
            *mapped = m != 0;
    }
    in >> out.x >> out.y >> out.width >> out.height;
    return out;
}

/// One click, the injector's shape: the pointer moves only when the position CHANGES — a
/// repeat at the same coordinates is the bare press pair, no motion event, exactly the
/// seat's measured sequence (the injector emits no motion where the mouse does not move).
void click(parent_link& p, double x, double y) {
    static double at_x = -1.0, at_y = -1.0;
    if (x != at_x || y != at_y) {
        (void)p.call(std::format("move {} {}", x, y));
        at_x = x;
        at_y = y;
    }
    (void)p.call("button 1");
    (void)p.call("button 0");
}

// ── the engine leg: what the player's bridge saw (the seat smoke's log lines) ──

struct fired_sink {
    unsigned plays = 0;
    unsigned fullscreens = 0;
} g_fired;

void on_user_bridge(void*, const player_action& a) {
    if (a.kind == action_kind::toggle_play)
        ++g_fired.plays;
    else if (a.kind == action_kind::toggle_fullscreen)
        ++g_fired.fullscreens;
}

struct toplevel_surface {
    host::surface surface{};
    host::toplevel_role role{};
};

int client_main(int fd) {
    parent_link parent{fd};
    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    lx::text::face_cache::shared().persist_matches();

    lx::runtime::event_loop loop{};
    g_loop_ptr() = &loop;
    lx::wayland::display d{};
    if (auto c = d.connect({.name = k_socket}); !c) {
        check("connect", false, lx::format_error(c.get_error()));
        return g_failed;
    }
    lx::wayland::display_source source{d, loop, lx::runtime::task{[&] { loop.quit(1); }}};
    source.attach();
    host::context ctx{};
    host::context_options co{};
    co.backend = lx::gfx::client_tier::cpu;
    co.theme = "one-dark";
    co.watch_theme = 0;
    co.async_icons = false;
    if (auto s = ctx.start(d, loop, co); !s) {
        check("context starts", false, lx::format_error(s.get_error()));
        return g_failed;
    }
    set_bridge(player_bridge{&on_user_bridge, nullptr});

    toplevel_surface t{};
    host::surface_options so{};
    so.describe = &describe_player;
    so.size = {960, 540};
    so.frame_records = false;
    bool made = t.surface.create(ctx, so).ok();
    lx::wayland::toplevel_options to{};
    to.title = k_app;
    to.app_id = k_app;
    to.server_side_decorations = false;
    made = made && t.role.create(t.surface, to).ok() && t.surface.show().ok();
    const bool presented =
        made && run_until([&] { return t.surface.timeline().first_presented_ns != 0; }, 5000);
    check("window maps and presents", presented, made ? "presented" : "open failed");
    if (!presented)
        return g_failed + 1;
    run_for(400); // the first layouts settle (text metrics included)

    // The player's reducer, and the mirror's first state: the file loaded, mpv plays —
    // exactly the state the seat's click landed on ("Pause" wide, 47 px on the seat).
    auto* host_node = player_reducer(t.surface.root());
    check("the player's reducer is in the tree", host_node != nullptr, "player_reducer");
    if (!host_node)
        return g_failed + 1;
    host_node->dispatch(player_action{action_kind::set_duration, 0, 120.0});
    host_node->dispatch(player_action{action_kind::set_playing, 1});
    run_for(200);
    check("the mirror state reached the controls", host_node->state().playing, "playing");

    auto* play = find_key(t.surface.root().tree(), k_play);
    auto* fs = find_key(t.surface.root().tree(), k_fullscreen);
    check("the play and fullscreen buttons are in the tree", play != nullptr && fs != nullptr,
          play ? "found" : "missing");
    if (!play || !fs)
        return g_failed + 1;
    const lx::rect2i pb0 = play->bounds();
    const lx::rect2i fb0 = fs->bounds();
    const lx::rect2i wd = query_rect(parent, std::string{"record "} + k_app);
    std::printf("  [diag] window %dx%d+%d+%d play %dx%d+%d+%d fullscreen %dx%d+%d+%d\n", wd.width,
                wd.height, wd.x, wd.y, pb0.width, pb0.height, pb0.x, pb0.y, fb0.width, fb0.height,
                fb0.x, fb0.y);
    check("both toggle buttons have laid-out bounds", pb0.width > 0 && fb0.width > 0,
          std::format("play {}×{} fullscreen {}×{}", pb0.width, pb0.height, fb0.width, fb0.height));

    const lx::rect2i w = query_rect(parent, std::string{"record "} + k_app);
    const auto at = [&](const lx::rect2i b, double dx, double dy) {
        return std::pair<double, double>{w.x + b.x + dx, w.y + b.y + dy};
    };

    // ── A. the regression guard: centre clicks pass with or without the fix ──
    {
        auto [cx, cy] = at(pb0, pb0.width / 2.0, pb0.height / 2.0);
        click(parent, cx, cy);
        run_for(150); // the re-describe the activation asked for lands
        click(parent, cx, cy);
        const bool both = run_until([&] { return g_fired.plays >= 2; }, 2000);
        check("centre clicks: the second click on the same spot still activates",
              both && g_fired.plays == 2, std::format("plays {}", g_fired.plays));
    }

    // ── B. the play discriminator: an edge click held across the shrink ──
    {
        // "Pause" is the wider label; the shrink takes the right edge (the row's first
        // item, its left edge pinned at the padding). The point is 2 px inside the wide
        // span — outside the narrow one pre-fix, inside the fixed cell always.
        host_node->dispatch(player_action{action_kind::set_playing, 1});
        run_for(150);
        auto* node = find_key(t.surface.root().tree(), k_play);
        const lx::rect2i b0 = node->bounds();
        auto [ex, ey] = at(b0, b0.width - 2.0, b0.height / 2.0);
        click(parent, ex, ey);
        run_for(150);
        click(parent, ex, ey);
        run_for(150);
        click(parent, ex, ey);
        const bool all = run_until([&] { return g_fired.plays >= 5; }, 2000);
        auto* after = find_key(t.surface.root().tree(), k_play);
        const lx::rect2i b3 = after->bounds();
        check("edge clicks: three same-position press pairs (no motion in between) all "
              "activate on the play button",
              all && g_fired.plays == 5, std::format("plays {}", g_fired.plays));
        check("the play button's bounds survive its own activation (the fixed cell)",
              b3.x == b0.x && b3.width == b0.width,
              std::format("before {}×{}+{} after {}×{}+{}", b0.width, b0.height, b0.x, b3.width,
                          b3.height, b3.x));
    }

    // ── C. the fullscreen discriminator: the wide label's left edge, then the shrink ──
    {
        // "Exit fullscreen" is the wider label and the fullscreen button sits at the row's
        // right end, so its width moves its LEFT edge (the seek bar gives way). The clicks
        // start from the WIDE state, 2 px inside its left edge — a point the narrow
        // "Fullscreen" span does not reach, so pre-fix the second and third presses land
        // outside the shrunken control; post-fix the fixed cell keeps the span.
        host_node->dispatch(player_action{action_kind::set_fullscreen, 1});
        run_for(150);
        auto* node = find_key(t.surface.root().tree(), k_fullscreen);
        const lx::rect2i b0 = node->bounds();
        auto [ex, ey] = at(b0, 2.0, b0.height / 2.0);
        click(parent, ex, ey);
        run_for(150);
        click(parent, ex, ey);
        run_for(150);
        click(parent, ex, ey);
        const bool all = run_until([&] { return g_fired.fullscreens >= 3; }, 2000);
        auto* after = find_key(t.surface.root().tree(), k_fullscreen);
        const lx::rect2i b3 = after->bounds();
        check("edge clicks: grow then shrink, three same-position press pairs all activate "
              "on the fullscreen button",
              all && g_fired.fullscreens == 3, std::format("fullscreens {}", g_fired.fullscreens));
        check("the fullscreen button's bounds survive its own activation (the fixed cell)",
              b3.x == b0.x && b3.width == b0.width,
              std::format("before {}×{}+{} after {}×{}+{}", b0.width, b0.height, b0.x, b3.width,
                          b3.height, b3.x));
    }

    set_bridge(player_bridge{});
    t.role.destroy();
    t.surface.destroy();
    ctx.stop();
    source.detach();
    d.disconnect();
    std::printf("  %d checks, %d failed\n", g_ran, g_failed);
    return g_failed;
}

} // namespace

int main(int argc, char** argv) {
    double scale = 1.0;
    if (argc >= 3 && std::strcmp(argv[1], "--client") == 0)
        return client_main(std::atoi(argv[2]));
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--scale") == 0 && i + 1 < argc)
            scale = std::atof(argv[++i]);
    }

    lx::runtime::set_current_affinity(lx::runtime::affinity::ui);
    lx::compositor::config cfg{};
    cfg.socket_name = k_socket;
    cfg.target_fps = 60.0;
    cfg.present = lx::compositor::present_backend::cpu;
    // The virtual output spec is a MODE (device px): scaled with the output scale, so the
    // logical workspace — and the 960×540 window on it — is the same at both scales.
    static char outputs[32]{};
    *std::format_to_n(outputs, sizeof(outputs) - 1, "{}x{}",
                      static_cast<int>(1280 * std::max(scale, 1.0)),
                      static_cast<int>(800 * std::max(scale, 1.0)))
         .out = '\0';
    cfg.virtual_outputs = outputs;
    cfg.output_scale = scale;
    cfg.ping_timeout_ms = 0;
    lx::compositor::compositor comp{cfg};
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

    const int failed = run_child();

    pump_on.store(false, std::memory_order_release);
    pump_thread.join();
    std::printf("%g scale: %d failed\n", scale, failed);
    return failed == 0 ? 0 : 1;
}
