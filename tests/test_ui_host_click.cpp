// Supplementary wire regression tests over lumen-video's real controls tree and host
// router: repeated clicks at unchanged coordinates while the toggle glyphs change, and
// the player-only keyboard/fullscreen/autohide integration. The compositor here is a
// protocol fixture on a virtual output, not real-seat verification.
#include <linux/input-event-codes.h>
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
    if (cmd == "record" || cmd == "fullscreen") {
        // `record APP_ID` queries the newest mapped window; `fullscreen APP_ID ON`
        // changes it from the WM side, without a request by the client.
        std::string app;
        in >> app;
        lx::compositor::toplevel_record const* found = nullptr;
        g_comp->toplevels().for_each([&](const lx::compositor::toplevel_record& r) {
            if (r.app_id && app == r.app_id && r.mapped && (!found || r.id.id() > found->id.id()))
                found = &r;
        });
        if (cmd == "fullscreen") {
            int on = 0;
            in >> on;
            if (found)
                g_comp->windows().set_fullscreen(found->id, on != 0, -1, "test");
            else
                reply = "fail no window";
        } else {
            reply = found ? std::format("ok 1 {} {} {} {}", found->geometry.x, found->geometry.y,
                                        found->geometry.width, found->geometry.height)
                          : "ok 0 0 0 0 0";
        }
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
    } else if (cmd == "key") {
        lx::input::key_event k{};
        int p = 0;
        in >> k.evdev_keycode >> p;
        k.pressed = p != 0;
        g_comp->inject_key(k);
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
    controls_input* controls = nullptr;
} g_fired;

void on_user_bridge(void*, const player_action& a) {
    if (a.kind == action_kind::toggle_play)
        ++g_fired.plays;
    else if (a.kind == action_kind::toggle_fullscreen) {
        ++g_fired.fullscreens;
        if (g_fired.controls)
            (void)g_fired.controls->request_fullscreen();
    }
}

struct toplevel_surface {
    host::surface surface{};
    host::toplevel_role role{};
};

void check_fullscreen_input(parent_link& parent, lx::wayland::display& d, host::context& ctx,
                            toplevel_surface& t) {
    auto& loop = *g_loop_ptr();
    auto& root = t.surface.root();
    auto& toplevel = t.role.toplevel();
    auto* reducer = player_reducer(root);
    auto* bar = find_key(root.tree(), k_toolbar);
    auto* seek = find_key(root.tree(), k_seek);
    auto* seat = d.default_seat();
    if (!reducer || !bar || !seek || !seat) {
        check("fullscreen input fixture", false, "missing player controls or fixture seat");
        return;
    }
    reducer->dispatch(player_action{action_kind::set_fullscreen, 0});
    reducer->dispatch(player_action{action_kind::set_playing, 0});
    controls_input controls{d, ctx, toplevel, root, loop};
    g_fired.controls = &controls;
    lx::wayland::seat_handler& adapter = controls;
    const auto key = [&](unsigned code, bool down) {
        (void)parent.call(std::format("key {} {}", code, down ? 1 : 0));
    };
    const auto move = [&](double x, double y) {
        (void)parent.call(std::format("move {} {}", x, y));
    };
    const auto is_fullscreen = [&] {
        return (toplevel.last_configure().states & lx::wayland::state_fullscreen) != 0;
    };
    const auto actions = g_fired.fullscreens;
    const auto before_pair = toplevel.configure_count();
    dispatch_user(reducer, player_action{action_kind::toggle_fullscreen});
    dispatch_user(reducer, player_action{action_kind::toggle_fullscreen});
    const bool stayed_confirmed = !reducer->state().fullscreen;
    const bool configured_pair =
        run_until([&] { return toplevel.configure_count() != before_pair; }, 2500);
    run_for(150); // settle both replies before the next real key sequence
    check("a second toggle reverses the pending request without optimistic UI state",
          stayed_confirmed && configured_pair && !is_fullscreen() && !reducer->state().fullscreen &&
              g_fired.fullscreens == actions + 2,
          "two requests before any Wayland dispatch");
    const auto after_pair = g_fired.fullscreens;
    key(KEY_LEFTSHIFT, true);
    key(KEY_F, true);
    key(KEY_F, false);
    key(KEY_LEFTSHIFT, false);
    run_for(150);
    check("modified F does not request fullscreen", g_fired.fullscreens == after_pair, "Shift+F");
    key(KEY_F, true);
    const bool entered =
        run_until([&] { return is_fullscreen() && reducer->state().fullscreen; }, 2500);
    run_for(850); // longer than the keyboard repeat delay
    key(KEY_F, false);
    check("focused F requests fullscreen once and reflects the received configure",
          entered && g_fired.fullscreens == after_pair + 1,
          std::format("{} requests", g_fired.fullscreens - after_pair));

    if (entered) {
        check("F does not pin the toolbar through a pointer-focused button",
              run_until([&] { return !bar->visible(); }, 3000), "idle after shortcut");
        const auto w = query_rect(parent, std::string{"record "} + k_app);
        const auto b = lx::ui::surface_bounds(*seek);
        const auto plays = g_fired.plays;
        move(w.x + b.x + b.width / 2, w.y + b.y + b.height / 2);
        run_for(2200);
        check("toolbar hover inhibits autohide", bar->visible(), "pointer over seek");
        (void)parent.call("button 1");
        move(w.x + w.width / 2, w.y + w.height / 2);
        run_for(2200);
        check("an active seek drag outside the toolbar inhibits autohide",
              bar->visible() && root.pointer().pressed() == seek, "seek held");
        move(w.x + b.x + b.width / 2, w.y + b.y + b.height / 2);
        run_for(150);
        // Some Wayland leave frames have no live target. Inject the exact decoded
        // frame that the player and the host need to handle, with a drag still pressed.
        const bool was_dragging = root.pointer().pressed() == seek;
        adapter.on_pointer(*seat, {.mask = lx::wayland::pointer_frame::has_leave});
        check("a targetless pointer leave clears the active drag and hover",
              was_dragging && !root.pointer().pressed() && !root.pointer().hovered(),
              "no release was delivered to the adapter");
        const bool hidden = run_until([&] { return !bar->visible(); }, 3000);
        const auto play = lx::ui::surface_bounds(*find_key(root.tree(), k_play));
        check("fullscreen toolbar hides while paused and no longer has a hit target",
              hidden && !reducer->state().playing && g_fired.plays == plays &&
                  !lx::ui::hit_interactive(*root.tree(), {play.x + 2, play.y + 2}),
              "no target in former play bounds");
        (void)parent.call("button 0");
        run_for(150);
        move(w.x + w.width / 2 + 8, w.y + w.height / 2);
        check("motion in the video reveals the hidden toolbar",
              run_until([&] { return bar->visible(); }, 1000), "pointer moved away from toolbar");
        move(w.x + b.x + b.width / 2, w.y + b.y + b.height / 2);
        (void)parent.call("button 1");
        (void)parent.call("button 0");
        const bool pointer_focused =
            run_until([&] { return root.focus().focused() == seek; }, 1000);
        move(w.x + w.width / 2, w.y + w.height / 2);
        key(KEY_RIGHT, true);
        key(KEY_RIGHT, false);
        run_for(2200);
        check("a slider navigation key pins its existing focus target",
              pointer_focused && bar->visible() && root.focus().focused() == seek &&
                  root.focus().focus_visible(),
              "Right arrow on a pointer-focused slider");

        adapter.on_keyboard_focus(*seat, &t.surface.wl(), 0, false);
        const bool hidden_unfocused = run_until([&] { return !bar->visible(); }, 3000);
        adapter.on_keyboard_focus(*seat, &t.surface.wl(), 0, true);
        run_for(2200);
        check("restoring keyboard-visible focus reveals and pins the hidden toolbar",
              hidden_unfocused && bar->visible() && root.focus().focused() == seek &&
                  root.focus().focus_visible(),
              "host saved focus restored to the same slider");
        (void)parent.call("button 1"); // blank video area: return to pointer modality
        (void)parent.call("button 0");
        const bool hidden_before_tab = run_until([&] { return !bar->visible(); }, 3000);
        key(KEY_TAB, true);
        key(KEY_TAB, false);
        const bool focused = run_until([&] { return root.focus().focus_visible(); }, 1000);
        run_for(2200);
        check("first Tab reveals and focuses the toolbar, and keyboard focus keeps it visible",
              hidden_before_tab && focused && bar->visible() && root.focus().focus_visible(),
              "host focus ring");

        auto* fullscreen_button = find_key(root.tree(), k_fullscreen);
        const bool fullscreen_focused = fullscreen_button && root.focus().focus(*fullscreen_button);
        const auto before_space = g_fired.plays;
        const bool was_playing = reducer->state().playing;
        key(KEY_RIGHT, true);
        const bool repeat_armed =
            run_until([&] { return t.surface.input().repeat_deadline_ns() != 0; }, 1000);
        key(KEY_SPACE, true);
        const bool toggled = run_until([&] { return g_fired.plays > before_space; }, 1000);
        const bool repeat_cancelled = t.surface.input().repeat_deadline_ns() == 0;
        key(KEY_RIGHT, false);
        adapter.on_key(*seat, {.key = KEY_SPACE,
                               .state = lx::wayland::key_state::repeated,
                               .keysym = ' ',
                               .modifiers = lx::wayland::mod_shift,
                               .repeats = true});
        key(KEY_SPACE, false);
        const bool released = static_cast<bool>(d.roundtrip());
        check("held Space toggles playback once even with the fullscreen button focused",
              fullscreen_focused && repeat_armed && repeat_cancelled && toggled && released &&
                  g_fired.plays == before_space + 1 && reducer->state().playing != was_playing &&
                  is_fullscreen() && g_fired.fullscreens == after_pair + 1,
              "cancels the previous key repeat and consumes Space repeats after a modifier change");
        key(KEY_SPACE, true);
        key(KEY_SPACE, false);
        check("a fresh Space press toggles playback back",
              static_cast<bool>(d.roundtrip()) && g_fired.plays == before_space + 2 &&
                  reducer->state().playing == was_playing,
              "second press after release");

        (void)parent.call(std::format("fullscreen {} 0", k_app));
        check("an external fullscreen exit restores windowed controls without a player request",
              run_until([&] { return !is_fullscreen() && !reducer->state().fullscreen; }, 2500) &&
                  bar->visible() && g_fired.fullscreens == after_pair + 1,
              "xdg configure from WM");
        (void)parent.call(std::format("fullscreen {} 1", k_app));
        check("an external fullscreen entry is also reflected without a player request",
              run_until([&] { return is_fullscreen() && reducer->state().fullscreen; }, 2500) &&
                  bar->visible() && g_fired.fullscreens == after_pair + 1,
              "xdg configure from WM");
    }
    g_fired.controls = nullptr;
}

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

    // The player's reducer, and the mirror's first state: the file loaded, mpv plays.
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

    // ── B. three clicks just inside the play toggle's right edge ──
    {
        // A glyph flip must not move the target under a stationary pointer.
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

    // ── C. three clicks just inside the fullscreen toggle's left edge ──
    {
        // Mirror the confirmation between requests without resizing the fixture. This
        // isolates the effect of the glyph change on bounds from the effect of fullscreen
        // window geometry, covered over the wire below.
        auto* node = find_key(t.surface.root().tree(), k_fullscreen);
        const lx::rect2i b0 = node->bounds();
        auto [ex, ey] = at(b0, 2.0, b0.height / 2.0);
        bool all = true;
        for (unsigned i = 1; i <= 3; ++i) {
            click(parent, ex, ey);
            all &= run_until([&] { return g_fired.fullscreens == i; }, 1000);
            host_node->dispatch(
                player_action{action_kind::set_fullscreen, static_cast<int>(i % 2)});
            run_for(150);
            const auto b = node->bounds();
            all &= b.x == b0.x && b.y == b0.y && b.width == b0.width && b.height == b0.height;
        }
        check("fullscreen glyph flips: unchanged bounds and three same-position edge clicks",
              all && g_fired.fullscreens == 3, std::format("fullscreens {}", g_fired.fullscreens));
    }

    check_fullscreen_input(parent, d, ctx, t);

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
